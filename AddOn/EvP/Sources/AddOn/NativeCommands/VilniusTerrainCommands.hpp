#pragma once

#include "NativeCommands/CommandBase.hpp"
#include "NativeCommands/CommandRegistration.hpp"

namespace tapioca::vilnius {
struct Preview;
}

namespace geomsrv {
class PrepareVilniusTerrain : public MainThreadCommand {
  public:
    bool NeedsMainThread () const override
    {
        return false;
    }
    NativeCommandResult ExecuteNative (const GS::ObjectState& params, GS::ProcessControl&) const override;
};
NativeCommandRegistrations GetVilniusTerrainCommandRegistrations ();

// Keeps the one immutable preview used by the viewer and the study casters.
bool PrepareVilniusScene (tapioca::vilnius::Preview& preview);
} // namespace geomsrv
