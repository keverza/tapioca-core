#pragma once

#include <cstdint>
#include <string>

namespace geomsrv::archviz {
// Optional, out-of-process dependency. Poll from the climate HUD; never wait
// for a distribution to boot on the viewer thread or launch it on add-on load.
class WindSolverAvailability {
  public:
    enum class State { Unchecked, Checking, Unavailable, Ready };
    WindSolverAvailability () = default;
    WindSolverAvailability (const WindSolverAvailability&) = delete;
    WindSolverAvailability& operator= (const WindSolverAvailability&) = delete;
    ~WindSolverAvailability ();
    void Check ();
    void Start (const std::wstring& executable, std::wstring command);
    State Status ();

  private:
    void* process = nullptr;
    uint64_t started = 0;
    State state = State::Unchecked;
};
} // namespace geomsrv::archviz
