#pragma once

#include <iosfwd>
#include <string>
#include <vector>

namespace dms::cli {

int runAutostartCommand(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

}  // namespace dms::cli
