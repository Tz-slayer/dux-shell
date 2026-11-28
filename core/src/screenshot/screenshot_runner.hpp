#pragma once

#include <iostream>
#include <string>
#include <vector>

namespace dms::screenshot {

/// Executes `dms screenshot ...` subcommands and prints output/metadata to `out` or `err`.
int runScreenshotCommand(
    const std::vector<std::string>& args,
    std::ostream& out = std::cout,
    std::ostream& err = std::cerr);

}  // namespace dms::screenshot
