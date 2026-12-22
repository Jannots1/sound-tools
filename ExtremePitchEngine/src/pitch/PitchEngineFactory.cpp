#include "pitch/Engines.h"

namespace epe {

std::vector<std::string> engineIds() {
    std::vector<std::string> ids{"varispeed", "sel-transient", "sel-tonal", "sel-texture"};
    ids.insert(ids.end(), {"ss-default", "ss-dense"});
    return ids;
}

std::unique_ptr<IPitchEngine> createEngine(const std::string &id) {
    if (id == "varispeed") return makeVarispeedEngine();
    if (id == "sel-transient") return makeSelectionEngine(Selection::Transient);
    if (id == "sel-tonal") return makeSelectionEngine(Selection::Tonal);
    if (id == "sel-texture") return makeSelectionEngine(Selection::Texture);
    if (id == "ss-default") return makeSignalsmithEngine(SignalsmithPreset::Default);
    if (id == "ss-dense") return makeSignalsmithEngine(SignalsmithPreset::Dense);
    return nullptr;
}

} // namespace epe
