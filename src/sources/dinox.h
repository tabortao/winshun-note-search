// dinox.h — Dinox as one of the three sources, through the local dino CLI.
//
// The CLI is `dino` (npm package @dinoxx/dinox-cli). It is a Node script, so
// this plugin runs it as `node.exe <…>\dist\dinox.js …` — no cmd.exe in between,
// which is what keeps Chinese keywords from being mangled by a code page. A
// standalone dinox.exe or the npm .cmd shim still work when the cliPath setting
// points at one.
//
// The search itself is read-only: `dino note search <words> --format json
// --limit N`. No --select: dino 3.5.2 drops fields it does not recognise in
// --select (it asks for `notes.title` and gets nothing back), while the default
// payload already carries id / title / summary / tags / created_at / boxes.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "common.h"

namespace dx {

// What the CLI was resolved to: an exe (dino.exe), a script (dinox.js) run by
// node.exe, or the npm .cmd shim run by cmd.exe.
struct Cli {
    enum class Mode { None, Exe, Script, Cmd } mode = Mode::None;
    std::string exe;     // dino.exe / node.exe / cmd.exe
    std::string script;  // dinox.js, when mode is Script
    std::string shim;    // dinox.cmd, when mode is Cmd
    std::string display; // what the settings window shows
    bool ok() const { return mode != Mode::None; }
};

// ---- discovery ----------------------------------------------------------------

Cli locate(const winshun::Json& settings, bool refresh = false);
void forget();

// ---- connection test (the settings window's 测试连接) -----------------------

struct Probe {
    bool ok = false;
    long long ms = 0;
    std::string detail;
    std::string error;
};

struct Test {
    Cli cli;
    Probe version; // dino --version
    Probe stats;   // dino meta stats — reads the local database
};

Test test(const winshun::Json& settings);

// ---- search -------------------------------------------------------------------

ns::Outcome search(const winshun::Json& settings, const std::string& keyword, int limit, int timeoutMs);

// ---- opening -------------------------------------------------------------------

// True when the Dinox app registered one of its note links (dinoxapp://,
// dinox://, dinox-note://) on this machine.
bool appRegistered();

// Where Dinox.exe is: the appPath setting, else the uninstall entry's
// DisplayIcon and the usual folders. Empty: not installed / path is gone.
std::wstring appExe(const winshun::Json& settings);

// Starts Dinox.exe with the note URL as its argument — what a registered
// dinoxapp:// handler would run, and what Dinox 6 does not always register.
bool launchApp(const std::wstring& exe, const std::string& url, std::string& why);

// Exports one note as Markdown into `folder` and returns the file written: the
// last resort when neither a handler nor Dinox.exe can be found.
bool exportNote(const winshun::Json& settings, const std::string& id, const std::string& folder,
                std::string& path, std::string& why);

// %TEMP%\winshun-note-search, made when missing.
std::string tempFolder();

} // namespace dx