// siyuan.h — SiYuan (思源笔记) as one of the three sources.
//
// Two read-only ways in, tried in this order:
//   1. the kernel's HTTP API, POST /api/search/fullTextSearchBlock;
//   2. the CLI that ships with SiYuan, `siyuan search <words> -w <workspace>
//      -f json`, which reads the workspace database directly and therefore
//      still works while SiYuan is closed.
//
// The kernel's answer is not always the whole truth. While building this the
// FTS index behind one of the ports answered zero rows for Chinese keywords the
// workspace clearly had (the same blocks came back through the CLI, and a later
// probe on another port answered fine). So when the API comes back with zero
// rows and the keyword contains CJK characters, the CLI gets one chance before
// the empty answer is believed — see the comment in search().
//
// Nothing here writes to the workspace, edits conf.json or starts SiYuan.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "common.h"

namespace sy {

// Where the kernel, the token, the workspace and the CLI were found.
struct Conn {
    std::string base; // http://127.0.0.1:8263 — empty when none answers
    bool explicitBase = false;
    std::string explicitAddress; // what the user typed, for the error message
    std::string token;
    bool explicitToken = false; // the token setting had a value (else conf.json)
    // conf.json's token was found but the address is not on this machine, so it
    // was not sent: the settings window says so instead of showing a silent 401.
    bool localTokenWithheld = false;
    std::string workspace;
    std::string cli;
    bool hasBase() const { return !base.empty(); }
    bool hasCli() const { return !cli.empty() && !workspace.empty(); }
};

// ---- discovery ----------------------------------------------------------------

// Ports recorded in ~/.config/siyuan/port.json, the live kernel's first.
std::vector<int> configPorts();
std::string workspacePath(const std::string& setting);
std::string tokenFromConf(const std::string& workspace);
std::string cliPath(const std::string& setting);

// May the token that was read from this machine's conf.json be sent to `base`?
// Only when the address is on this machine (127.0.0.0/8, ::1, localhost): the
// kernel address the user typed may point at another computer.
bool tokenAllowedFor(const std::string& base);

// Probe-and-cache: ports, token and paths rarely change between keystrokes.
Conn connection(const winshun::Json& settings, bool refresh = false);
void forget();

// ---- connection test (the settings window's 测试连接) -----------------------

struct Probe {
    bool ok = false;
    long long ms = 0;
    std::string detail; // what answered: kernel version, block count
    std::string error;  // why not, when !ok
};

struct Test {
    Conn conn; // the probed connection, for the window's "current" block
    Probe api; // POST /api/system/version through the kernel
    Probe cli; // siyuan.exe sql "SELECT COUNT(*) FROM blocks"
};

Test test(const winshun::Json& settings);

// ---- search -------------------------------------------------------------------

// Rows for `keyword`; `fail` is filled when nothing could be had at all.
ns::Outcome search(const winshun::Json& settings, const std::string& keyword, int limit, int timeoutMs);

} // namespace sy