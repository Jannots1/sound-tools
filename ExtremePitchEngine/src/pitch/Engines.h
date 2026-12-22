#pragma once
// Constructors of the concrete engines (used by the factory only).
#include <memory>
#include <string>
#include "pitch/IPitchEngine.h"

namespace epe {

std::unique_ptr<IPitchEngine> makeVarispeedEngine();
enum class Selection { Transient, Tonal, Texture };
std::unique_ptr<IPitchEngine> makeSelectionEngine(Selection strategy);

enum class SignalsmithPreset { Default, Dense };
std::unique_ptr<IPitchEngine> makeSignalsmithEngine(SignalsmithPreset preset);


} // namespace epe
