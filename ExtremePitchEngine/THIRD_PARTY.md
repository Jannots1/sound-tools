# Third-party code

Fetched by CMake at configure time, pinned to exact commits (see `CMakeLists.txt`). Nothing is copied into this repository.

| Library | Version | Licence | Used for |
|---|---|---|---|
| Signalsmith Stretch | 1.4.0 | MIT | pitch engines `ss-*` |
| Signalsmith Linear | 0.6.4 | MIT | FFT for Signalsmith Stretch |
| dr_wav (dr_libs) | 0.14.6 | public domain or MIT-0 | WAV input/output |

All of these allow closed-source use and redistribution. The MIT licence texts must accompany the executable; the
Windows package built by the GitHub workflow includes them.

Evaluated and not used in phase 1:

- **Rubber Band 4.0.0** (GPL-2.0-or-later or commercial): tested, then removed. It lost too much detail in listening
  tests, and the GPL would have applied to every copy of the executable.
- **libsndfile** (LGPL-2.1): dr_wav covers WAV without the LGPL linking obligations.
- **PFFFT** (BSD-like): no FFT is needed outside the pitch libraries yet; to be reconsidered for source analysis (phase 2).
- **JUCE**: not needed for a command-line tool.
