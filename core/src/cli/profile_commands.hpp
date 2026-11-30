#pragma once

#include <ostream>
#include <string>
#include <vector>

namespace dms::cli {

/// Runs `dms profile <list|export|import>` CLI subcommands.
int runProfileCli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);

}  // namespace dms::cli
