#pragma once
#include <string>
#include <vector>

namespace epe {

// Runs the command line; returns the process exit code.
int runCommandLine(const std::vector<std::string> &args);

} // namespace epe
