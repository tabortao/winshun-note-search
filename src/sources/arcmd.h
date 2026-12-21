// arcmd.h — ArcMD (https://github.com/Ciao1019/ArcMD) as one of the sources.
//
// ArcMD ships a command line in the same executable (ArcMD.exe / arcmd.cmd):
//   arcmd status -json
//   arcmd spaces -json
//   arcmd space="Name" search query="…" limit=N -json
//   arcmd space="Name" open file="…"
// Search output is the CLI's ranked-passage text inside the JSON envelope, so
// the passage headers and lines are parsed here.
#pragma once

#include <string>

#include "common.h"

namespace ac {

struct Probe {
    bool ok = false;
    long long ms = 0;
    std::string detail;
    std::string error;
};

struct Test {
    Probe api; // arcmd status -json
};

Test test(const winshun::Json& settings);

ns::Outcome search(const winshun::Json& settings, const std::string& keyword, int limit, int timeoutMs);

// Opens a document in ArcMD with `arcmd space="…" open file="…"`.
bool openNote(const winshun::Json& settings, const std::string& space, const std::string& path, std::string& why);

// The CLI that would be used (configured or auto-detected); empty when none.
std::string cliDisplay(const winshun::Json& settings);

} // namespace ac
