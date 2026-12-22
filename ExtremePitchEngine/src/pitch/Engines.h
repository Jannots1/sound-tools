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

#ifdef EPE_WITH_RUBBERBAND
enum class RubberBandVariant { R3Standard, R3Short, R2Crisp };
std::unique_ptr<IPitchEngine> makeRubberBandEngine(RubberBandVariant variant);
#endif

} // namespace epe
