#include "install/installer.hpp"

#include <QCoreApplication>

#include <iostream>
#include <string>
#include <unistd.h>
#include <vector>

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(std::max(0, argc - 1)));
    for (int i = 1; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }

    dms::install::InstallOptions opts;
    int parseExit = 0;
    if (!dms::install::parseInstallArgs(args, opts, parseExit, std::cout, std::cerr)) {
        return parseExit;
    }
    return dms::install::runInstaller(std::move(opts), std::cin, std::cout, std::cerr, ::geteuid());
}
