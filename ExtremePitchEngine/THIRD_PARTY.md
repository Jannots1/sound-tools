# Third-party code

Fetched by CMake at configure time, pinned to exact commits (see `CMakeLists.txt`). Nothing is copied into this repository.

| Library | Version | Licence | Used for |
|---|---|---|---|
| Rubber Band Library | 4.0.0 | **GPL-2.0-or-later** (commercial licence available) | pitch engines `rb-*` |
| Signalsmith Stretch | 1.4.0 | MIT | pitch engines `ss-*` |
| Signalsmith Linear | 0.6.4 | MIT | FFT for Signalsmith Stretch |
| dr_wav (dr_libs) | 0.14.6 | public domain or MIT-0 | WAV input/output |

**Consequence of the GPL.** An executable built with Rubber Band is covered by the GPL. Using it for sound design
puts no restriction on the audio it produces. Giving the executable to someone else means also giving them the
source code under the GPL. For a closed-source tool, buy the Rubber Band commercial licence, or build with
`-DEPE_WITH_RUBBERBAND=OFF`.

Evaluated and not used in phase 1:

- **libsndfile** (LGPL-2.1): dr_wav covers WAV without the LGPL linking obligations.
- **PFFFT** (BSD-like): no FFT is needed outside the pitch libraries yet; to be reconsidered for source analysis (phase 2).
- **JUCE**: not needed for a command-line tool.
