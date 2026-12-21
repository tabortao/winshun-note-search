// content.h — Win顺's own file-content search ("搜索范围 › 文件内容").
//
// Win顺 ships a command line, bin\ws.exe. `ws grep --json -n N -- <词>` runs
// the same content search as the 内容 tab, so whatever local folders the user
// put in Win顺 设置 › 搜索范围 › 文件内容 are searched (text files, Office
// documents, PDFs — all handled by Win顺's index). Nothing is re-indexed and
// there is no folder list to configure here.
#pragma once

#include <string>

#include "common.h"

namespace fc {

struct Probe {
    bool ok = false;
    long long ms = 0;
    std::string detail;
    std::string error;
};

struct Test {
    Probe api; // ws status --json
};

Test test(const winshun::Json& settings);

ns::Outcome search(const winshun::Json& settings, const std::string& keyword, int limit, int timeoutMs);

// The ws.exe that would be used (configured or auto-detected); empty if none.
std::string cliDisplay(const winshun::Json& settings);

} // namespace fc
