// common.h — the parts all three sources share.
//
// One result row (`Hit`) in one shape, one outcome per source, and the small
// text / file / process helpers the sources are built from. Nothing here knows
// about a particular note app.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

// Before winshun.h (which brings in <windows.h>): a later <winsock2.h> would
// collide with the old <winsock.h>, and windows.h keeps the first one it sees.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <optional>
#include <string>
#include <vector>

#include "winshun.h"

namespace ns {

// The six sources, in the order the merged list shows them.
constexpr const char* SIYUAN = "siyuan";
constexpr const char* OBSIDIAN = "obsidian";
constexpr const char* DINOX = "dinox";
constexpr const char* ARCMD = "arcmd";
constexpr const char* CONTENT = "content";
constexpr const char* MEMOS = "memos";

// What Enter / Ctrl+Enter / Shift+Enter do depends on the source, so a row
// carries the little it needs instead of a pointer to the source's internals.
struct Hit {
    std::string source;  // ns::SIYUAN / ns::OBSIDIAN / ns::DINOX / ns::ARCMD / ns::CONTENT / ns::MEMOS
    std::string id;      // block id, vault-relative path, note id
    std::string title;   // the matched text, highlights removed
    std::string subtitle; // 文档/仓库 · 笔记本/文件夹 · 更新时间
    std::string doc;     // the document / note the hit lives in
    std::string where;   // notebook / folder
    std::string text;    // what Ctrl+Enter copies
    std::string ref;     // what Shift+Enter copies
    std::string path;    // the file it lives in (dedupe, preview, error messages)
    std::string updated; // "2026-12-11 09:29", empty when unknown
    std::string sortKey; // "2026-12-11 09:29" — the same, but only when sortable
    std::string detail;  // body/summary for the content pane
    std::string extra;   // extra preview lines (matched line, backend, …)
    std::string backend; // "api" / "cli"
};

// Why a source did not answer, in the user's terms.
struct Failure {
    std::string title; // one line: what went wrong
    std::string next;  // what to do about it
    bool settings = true; // whether the settings window is the way out
};

// One source's answer. `enabled` = the user kept it on; `ok` = it really
// answered (an empty answer is ok, an unreachable app is not).
struct Outcome {
    std::string source;
    bool enabled = true;
    bool ok = false;
    std::vector<Hit> hits;
    Failure fail;
    std::string backend;
    long long ms = 0;
};

// ---- text ---------------------------------------------------------------------

std::string trim(const std::string& s);
// Newlines, tabs and runs of spaces turned into one space.
std::string compact(const std::string& s);
// SiYuan's inline HTML (and its entities) turned into one line of plain text.
std::string plain(const std::string& raw);
// A UTF-8 string cut to `limit` characters (never inside one).
std::string head(const std::string& s, std::size_t limit);
// 20261211092946 -> "2026-12-11 09:29"; anything else -> "".
std::string when(const std::string& stamp);
// "2026-07-14 05:19:33.919Z" (UTC) -> "2026-07-14 13:19" local; "" when unreadable.
std::string utcToLocal(const std::string& stamp);
// A FILETIME (a file's mtime) -> "2026-12-11 09:29" local.
std::string fileTimeLocal(long long fileTime);
bool hasCjk(const std::string& s);

// ---- settings -----------------------------------------------------------------

std::string settingText(const winshun::Json& settings, const char* key);
int settingInt(const winshun::Json& settings, const char* key, int fallback);
bool settingBool(const winshun::Json& settings, const char* key, bool fallback);

// ---- files and the environment ------------------------------------------------

std::optional<std::string> readTextFile(const std::wstring& path);
std::optional<winshun::Json> readJsonFile(const std::wstring& path);
bool isFile(const std::wstring& path);
bool isDirectory(const std::wstring& path);
std::wstring envDir(const wchar_t* name);
// %APPDATA% and %LOCALAPPDATA%, with the USERPROFILE fallbacks for the shells
// that do not export them.
std::wstring appData();
std::wstring localAppData();
std::wstring findIn(const std::wstring& dir, std::initializer_list<const wchar_t*> names);
std::wstring findOnPath(std::initializer_list<const wchar_t*> names);
// "C:\path\Dinox.exe,0" / "\"C:\path\Dinox.exe\",0" -> "C:\path\Dinox.exe".
std::wstring iconPath(const std::wstring& raw);

// ---- processes ----------------------------------------------------------------

std::wstring quoteArg(const std::wstring& arg);
// Runs one command with no window while reading both pipes.
bool runCapture(const std::wstring& exe, const std::vector<std::wstring>& args, int timeoutMs,
                std::string& stdoutText, std::string& stderrText, DWORD& exitCode, std::string& why);

// ---- HTTP (WinHTTP, for SiYuan's kernel and Memos) ----------------------------

struct HttpResponse {
    int status = 0;
    std::string body;
};
// SiYuan's kernel: JSON POST with `Authorization: Token`.
bool httpPost(const std::string& url, const std::string& payload, const std::string& token, int timeoutMs,
              HttpResponse& out, std::string& why);
// Memos: GET with `Authorization: Bearer`.
bool httpGet(const std::string& url, const std::string& token, int timeoutMs, HttpResponse& out,
             std::string& why);
// Is anything accepting connections there? Dead ports fail at once instead of
// costing the HTTP client a connect timeout on every keystroke.
bool tcpAccept(const std::string& host, int port, int timeoutMs);
bool splitBase(const std::string& base, std::string& host, int& port);
// 127.0.0.0/8, ::1, localhost. Used to decide whether a token that was read
// from this machine's config may travel to that address at all.
bool isLoopbackHost(const std::string& host);
// A path on a fixed local disk. Programs found automatically have to be: a USB
// stick (or a share) that happens to hold a look-alike folder is not the app the
// user installed. A path the user typed is taken as it is.
bool onFixedDrive(const std::wstring& path);

} // namespace ns