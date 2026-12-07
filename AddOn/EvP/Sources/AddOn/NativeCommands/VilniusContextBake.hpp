#pragma once
#include "NativeCommands/CommandBase.hpp"

namespace geomsrv {
bool VilniusElementExists (const std::string& key);
class VilniusContextBake : public WriteCommand {
  public:
    NativeCommandResult ExecuteNative (const GS::ObjectState& params, GS::ProcessControl&) const override;
};
} // namespace geomsrv
