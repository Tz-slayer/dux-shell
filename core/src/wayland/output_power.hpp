#pragma once

#include <iosfwd>
#include <string>
#include <vector>

namespace dms::wayland {

int runOutputPowerCommand(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

}  // namespace dms::wayland
