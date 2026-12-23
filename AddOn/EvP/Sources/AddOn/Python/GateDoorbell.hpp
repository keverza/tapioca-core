#ifndef EVP_GATEDOORBELL_HPP
#define EVP_GATEDOORBELL_HPP

// How a worker thread tells the main thread that MainThreadGate has a job.
//
// ⚠️ NO ACAPI CALL LEAVES A WORKER THREAD, NOT EVEN THE ONE THAT POSTS. The gate
// used to call ACAPI_AddOnAddOnCommunication_CallFromEventLoop from the worker.
// Archicad records every API call in one call logger (ACAPI::Logger in
// APIAddOnBridge.dll), and that logger is not thread-safe: on 2026-12-23 an
// extraction worker posted while the main thread was handing the project-open event
// to the next add-on, both threads were inside the logger, and Archicad died on a
// null read while the project loaded.
//
// So a worker only posts a window message, which any thread may do. The window
// belongs to the main thread, and its procedure makes the API call there.
//
// Win32 only, no DevKit: the threads are testable offline
// (tests/cpp/test_gatedoorbell.cpp).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace evp {

class GateDoorbell {
  public:
    using Handler = void (*) ();

    GateDoorbell () = default;
    GateDoorbell (const GateDoorbell&) = delete;
    GateDoorbell& operator= (const GateDoorbell&) = delete;

    // Open and Close on the main thread; `handler` runs there, once per Ring.
    bool Open (Handler handler)
    {
        if (window_ != nullptr)
            return true;
        WNDCLASSEXW windowClass = {};
        windowClass.cbSize = sizeof (windowClass);
        windowClass.lpfnWndProc = &WindowProc;
        windowClass.hInstance = Module ();
        windowClass.lpszClassName = kClassName;
        if (::RegisterClassExW (&windowClass) == 0 && ::GetLastError () != ERROR_CLASS_ALREADY_EXISTS)
            return false;
        window_ = ::CreateWindowExW (0, kClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, Module (), nullptr);
        if (window_ == nullptr)
            return false;
        ::SetWindowLongPtrW (window_, GWLP_USERDATA, reinterpret_cast<LONG_PTR> (handler));
        return true;
    }

    // The procedure lives in this module, so the window must not outlive it.
    void Close ()
    {
        if (window_ == nullptr)
            return;
        ::DestroyWindow (window_);
        window_ = nullptr;
        ::UnregisterClassW (kClassName, Module ());
    }

    // Any thread. The caller serialises this against Open and Close (the gate holds
    // its queue lock); it never blocks. False: nothing will be rung.
    bool Ring () const
    {
        return window_ != nullptr && ::PostMessageW (window_, kRing, 0, 0) != FALSE;
    }

  private:
    static constexpr UINT kRing = WM_APP + 0x47;
    static constexpr const wchar_t* kClassName = L"TapiocaGateDoorbell";

    static HINSTANCE Module ()
    {
        HMODULE module = nullptr;
        ::GetModuleHandleExW (GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              reinterpret_cast<LPCWSTR> (&Module), &module);
        return module;
    }

    static LRESULT CALLBACK WindowProc (HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == kRing) {
            if (const auto handler = reinterpret_cast<Handler> (::GetWindowLongPtrW (window, GWLP_USERDATA)))
                handler ();
            return 0;
        }
        return ::DefWindowProcW (window, message, wParam, lParam);
    }

    HWND window_ = nullptr;
};

} // namespace evp

#endif
