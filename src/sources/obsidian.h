// obsidian.h — Obsidian as one of the three sources, through its official CLI.
//
// Obsidian 1.12.7+ ships a command line named `obsidian` (the npm package
// `obsidian-cli` is a different, unofficial thing — not used here). It talks to
// the running Obsidian, so the app has to be open with
//
//     设置 › 常规 › 命令行界面  (Settings › General › Command line interface)
//
// switched on. On Windows the exe is Obsidian.exe, which is a GUI program and
// usually has no stdout at all; the console wrapper Obsidian.com next to it is
// what actually prints. `obsidianOutput` decides which one is used.
//
// Two things the CLI does that shape this file:
//   * it returns exit code 0 even when it failed, so every answer is judged by
//     parsing the output, never by the exit code;
//   * `vault=` has to be the first argument, and output options come after the
//     command name: `obsidian vault="X" search:context query="y" format=json`.
#pragma once

#include <string>

#include "common.h"

namespace ob {

struct Conn {
    std::string cli;       // …\Obsidian.com or …\Obsidian.exe
    bool console = true;   // cli is the console wrapper
    std::string vaultName; // the vault the CLI was told to use
    std::string vaultRoot; // its folder, for file times; empty when unknown
    std::string vaults;    // every known vault, for the settings window
    bool hasCli() const { return !cli.empty(); }
    bool hasVault() const { return !vaultName.empty(); }
};

// ---- discovery ----------------------------------------------------------------

// CLI path, vault name and vault folder; cached for two minutes.
Conn connection(const winshun::Json& settings, bool refresh = false);
void forget();

// Every vault name seen in %APPDATA%\obsidian\obsidian.json, "、" separated.
std::string knownVaults();

// ---- connection test (the settings window's 测试连接) -----------------------

struct Probe {
    bool ok = false;
    long long ms = 0;
    std::string detail;
    std::string error;
};

struct Test {
    Conn conn;
    Probe cli;    // obsidian version
    Probe vault;  // obsidian vaults verbose
};

Test test(const winshun::Json& settings);

// ---- search -------------------------------------------------------------------

ns::Outcome search(const winshun::Json& settings, const std::string& keyword, int limit, int timeoutMs);

// ---- actions ------------------------------------------------------------------

// `obsidian open path=…`: brings Obsidian to the note. False + `why` when the
// CLI refused (the caller then falls back to the obsidian:// URL).
bool openNote(const Conn& conn, const std::string& path, std::string& why);

// The note's markdown (`obsidian read path=…`), cut to `maxChars`.
bool readNote(const Conn& conn, const std::string& path, std::size_t maxChars, std::string& text,
              std::string& why);

// "notes/Plan.md" -> "[[Plan]]"
std::string wikiRef(const std::string& path);

} // namespace ob