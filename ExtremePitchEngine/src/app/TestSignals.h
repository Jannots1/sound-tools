#pragma once
#include <filesystem>
#include <vector>

namespace epe {

// Writes deterministic synthetic test signals (48 kHz, 32-bit float) into dir.
// Same output on every platform (own random generator). Returns the files written.
std::vector<std::filesystem::path> writeTestSignals(const std::filesystem::path &dir);

} // namespace epe
