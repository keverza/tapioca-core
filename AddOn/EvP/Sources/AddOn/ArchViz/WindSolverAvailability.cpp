#include "ArchViz/WindSolverAvailability.hpp"
#include <windows.h>

namespace geomsrv::archviz {
WindSolverAvailability::~WindSolverAvailability ()
{
    if (process)
        CloseHandle (process);
}

void WindSolverAvailability::Check ()
{
    if (process)
        return;
    state = State::Unavailable;
    wchar_t system[MAX_PATH] {};
    const auto size = GetSystemDirectoryW (system, MAX_PATH);
    if (!size || size >= MAX_PATH)
        return;
    Start (std::wstring (system) + L"\\wsl.exe",
           L"wsl.exe -d Ubuntu --exec /bin/sh -c \"export WM_PROJECT_DIR=/usr/share/openfoam; "
           L"test -r $WM_PROJECT_DIR/etc/controlDict && blockMesh -help >/dev/null && "
           L"snappyHexMesh -help >/dev/null && checkMesh -help >/dev/null && simpleFoam -help >/dev/null\"");
}

void WindSolverAvailability::Start (const std::wstring& executable, std::wstring command)
{
    if (process)
        return;
    state = State::Unavailable;
    STARTUPINFOW startup {};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION info {};
    if (!CreateProcessW (executable.c_str (), command.data (), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                         nullptr, &startup, &info))
        return;
    CloseHandle (info.hThread);
    process = info.hProcess;
    started = GetTickCount64 ();
    state = State::Checking;
}

WindSolverAvailability::State WindSolverAvailability::Status ()
{
    if (!process)
        return state;
    const DWORD wait = WaitForSingleObject (process, 0);
    if (wait == WAIT_TIMEOUT && GetTickCount64 () - started < 30000)
        return State::Checking;
    DWORD code = 1;
    state = wait == WAIT_OBJECT_0 && GetExitCodeProcess (process, &code) && !code ? State::Ready : State::Unavailable;
    if (wait == WAIT_TIMEOUT)
        TerminateProcess (process, 1);
    CloseHandle (process);
    process = nullptr;
    return state;
}
} // namespace geomsrv::archviz
