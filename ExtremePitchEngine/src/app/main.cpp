#include <string>
#include <vector>
#include "app/CommandLine.h"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
// Windows: read the command line as UTF-16 and convert to UTF-8, so non-ASCII paths work.
int main() {
    int argc = 0;
    LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(n > 0 ? n - 1 : 0, '\0');
        if (n > 1) WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, s.data(), n, nullptr, nullptr);
        args.push_back(std::move(s));
    }
    LocalFree(wargv);
    SetConsoleOutputCP(CP_UTF8);
    return epe::runCommandLine(args);
}
#else
int main(int argc, char **argv) {
    return epe::runCommandLine(std::vector<std::string>(argv, argv + argc));
}
#endif
