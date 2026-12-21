// stub-cli.cpp — one stand-in for siyuan.exe, Obsidian.com, dino and arcmd, for
// tools/protocol-test.cpp. It is a build product, never shipped with the plugin.
//
// The test writes which answers to give into one JSON file and names it in the
// environment variable NOTESEARCH_TEST_STUB:
//
//     {"siyuan":"ok|empty|junk|fail|slow", "obsidian":"ok|empty|junk|fail|slow|nomatch",
//      "dinox":…, "arcmd":"ok|empty|junk|fail|slow|nomatch", "content":"ok|empty|junk|fail|slow|nomatch",
//      "obsidian":"ok|empty|junk|fail|slow|nomatch|closed"}
//
// All three sources find their "CLI" through their own setting (siyuanCli /
// obsidianCli / dinoxCli), so no real note app is needed. Every call is also
// appended to <that file>.args.txt, so the test can assert the arguments it got
// (vault= first, format=json after the command name, --limit …).

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "common.h"

#include <windows.h>

#include <string>
#include <vector>

namespace {

std::string modeOf(const char* source, const std::string& file)
{
    if (file.empty())
        return "ok";
    const auto text = ns::readTextFile(winshun::wide(file));
    if (!text)
        return "ok";
    const auto parsed = winshun::Json::parse(*text);
    if (!parsed || !parsed->isObject())
        return "ok";
    const std::string mode = (*parsed)[source].toString();
    return mode.empty() ? "ok" : mode;
}

void say(const std::string& text)
{
    ::WriteFile(::GetStdHandle(STD_OUTPUT_HANDLE), text.data(), static_cast<DWORD>(text.size()), nullptr, nullptr);
}

void oops(const std::string& text)
{
    ::WriteFile(::GetStdHandle(STD_ERROR_HANDLE), text.data(), static_cast<DWORD>(text.size()), nullptr, nullptr);
}

std::string joined(const std::vector<std::string>& args)
{
    std::string out;
    for (const std::string& arg : args)
        out += (out.empty() ? "" : " ") + arg;
    return out;
}

const char* kSiyuanBlocks =
    "{\"blocks\":[{\"id\":\"20260101000000-aaa111\",\"box\":\"box-1\",\"hPath\":\"/工作/项目管理\","
    "\"content\":\"项目<mark>管理</mark> 的第一步\",\"fcontent\":\"项目管理 的第一步\","
    "\"updated\":\"20261210093000\",\"ial\":{\"title\":\"项目管理手册\"}},"
    "{\"id\":\"20260101000000-bbb222\",\"box\":\"box-2\",\"hPath\":\"/读书/笔记\","
    "\"content\":\"另一条旧<mark>管理</mark>记录\",\"fcontent\":\"另一条旧管理记录\","
    "\"updated\":\"20250101080000\",\"ial\":{\"title\":\"旧笔记\"}}],\"matchedBlockCount\":2}";

const char* kObsidianRows =
    "[{\"file\":\"notes/Plan.md\",\"matches\":[{\"line\":3,\"text\":\"# 项目管理\"},"
    "{\"line\":9,\"text\":\"- 项目管理的第一步\"}]},"
    "{\"file\":\"archive/Old.md\",\"matches\":[{\"line\":1,\"text\":\"旧的 项目管理 草稿\"}]}]";

const char* kDinoxNotes =
    "{\"ok\":true,\"data\":{\"meta\":{\"query\":\"x\",\"returned_count\":2,\"total_count\":9,"
    "\"stale\":false},\"notes\":[{\"id\":\"note-1\",\"title\":\"Project plan\","
    "\"summary\":\"First note body line one\",\"tags\":[\"work\"],"
    "\"created_at\":\"2026-07-14 05:19:33.919Z\",\"boxes\":[\"Projects\"]},"
    "{\"id\":\"note-2\",\"title\":\"Second note\",\"summary\":\"\",\"tags\":[],"
    "\"created_at\":\"\",\"boxes\":[]}]}}";

} // namespace

int wmain(int argc, wchar_t** argv)
{
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i)
        args.push_back(winshun::utf8(argv[i]));

    auto is = [&args](std::size_t at, const char* text) {
        return args.size() > at && args[at] == text;
    };

    // Which source is asking: siyuan starts with `search`/`sql`, dino with
    // `note`/`--version`/`meta`, ArcMD with `status`/`spaces` or `space=…`
    // followed by a command, Obsidian with `vault=…` or a bare command name.
    std::string source = "obsidian";
    if (is(0, "search") || is(0, "sql") || is(1, "sql"))
        source = "siyuan";
    else if (is(0, "note") || is(0, "--version") || is(0, "meta"))
        source = "dinox";
    else if (is(0, "grep") || (is(0, "status") && args.size() > 1 && args[1] == "--json"))
        source = "content";
    else if (is(0, "status") || is(0, "spaces")
             || (args.size() > 1 && args[0].rfind("space=", 0) == 0
                 && (args[1] == "search" || args[1] == "open" || args[1] == "read" || args[1] == "status"
                     || args[1] == "spaces")))
        source = "arcmd";

    const std::string stubFile = winshun::utf8(ns::envDir(L"NOTESEARCH_TEST_STUB"));
    const std::string mode = modeOf(source.c_str(), stubFile);

    if (!stubFile.empty()) {
        const std::string log = stubFile + ".args.txt";
        const std::string line = source + ": " + joined(args) + "\n";
        // The three sources run in parallel and all append here: FILE_SHARE_READ
        // alone made one of them fail to open the file and its line vanish.
        for (int attempt = 0; attempt < 20; ++attempt) {
            const HANDLE file = ::CreateFileW(winshun::wide(log).c_str(), FILE_APPEND_DATA,
                                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                              FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                ::WriteFile(file, line.data(), static_cast<DWORD>(line.size()), nullptr, nullptr);
                ::CloseHandle(file);
                break;
            }
            ::Sleep(5);
        }
    }

    if (mode == "slow")
        ::Sleep(4000);

    if (source == "siyuan") {
        if (is(0, "sql")) {
            if (mode == "fail") {
                oops("sql: no such table");
                return 1;
            }
            say("[{\"n\":30102}]");
            return 0;
        }
        if (mode == "fail") {
            oops("siyuan search: workspace not found");
            return 1;
        }
        if (mode == "junk") {
            say("this is not json");
            return 0;
        }
        if (mode == "empty") {
            say("{\"blocks\":[],\"matchedBlockCount\":0}");
            return 0;
        }
        say(kSiyuanBlocks);
        return 0;
    }

    if (source == "content") {
        if (is(0, "status")) {
            if (mode == "fail") {
                oops("ws: not connected");
                return 2;
            }
            say(R"({"connected":true,"version":"0.99.14","content_index":{"enabled":true,"files":1,"local":true,"pending":0}})");
            return 0;
        }
        if (mode == "fail") {
            oops("ws: 内容索引没有开启\n");
            return 2;
        }
        if (mode == "junk") {
            say("not json");
            return 0;
        }
        if (mode == "empty" || mode == "nomatch") {
            say("[]");
            return 1;
        }
        say(R"([{"location":{"kind":"line","line":12},"modified":"2026-12-10T08:30:00+08:00","path":"C:\\Temp\\docs\\项目计划.md","score":54,"snippet":"# 项目计划\n- 项目管理的第一步"},{"location":{"kind":"page","number":3},"modified":"2026-12-09T10:00:00+08:00","path":"C:\\Temp\\docs\\报告.pdf","score":40,"snippet":"关于项目管理的说明"}])");
        return 0;
    }

    if (source == "arcmd") {
        if (mode == "fail") {
            oops("arcmd: something broke\n");
            return 1;
        }
        const std::size_t at = (!args.empty() && args[0].rfind("space=", 0) == 0) ? 1 : 0;
        const std::string space = at == 1 ? args[0].substr(6) : std::string("Personal");
        if (is(at, "status")) {
            winshun::Json activeObj(winshun::Json::Object {
                {"name", winshun::Json("Personal")},
                {"docCount", winshun::Json(3)},
            });
            winshun::Json resultObj(winshun::Json::Object {
                {"version", winshun::Json("0.9.5")},
                {"spaceCount", winshun::Json(2)},
                {"activeSpace", std::move(activeObj)},
            });
            winshun::Json envelope(winshun::Json::Object {
                {"ok", winshun::Json(true)},
                {"result", std::move(resultObj)},
            });
            say(envelope.dump());
            return 0;
        }
        if (is(at, "spaces")) {
            winshun::Json personal(winshun::Json::Object {
                {"name", winshun::Json("Personal")},
                {"root", winshun::Json("C:\\Temp\\ArcMD\\Personal")},
                {"active", winshun::Json(true)},
                {"docCount", winshun::Json(3)},
            });
            winshun::Json external(winshun::Json::Object {
                {"name", winshun::Json("外部空间")},
                {"root", winshun::Json("C:\\Temp\\ArcMD\\外部空间")},
                {"docCount", winshun::Json(2)},
            });
            winshun::Json::Array spaceList;
            spaceList.push_back(std::move(personal));
            spaceList.push_back(std::move(external));
            winshun::Json resultObj(winshun::Json::Object {
                {"spaces", winshun::Json(std::move(spaceList))},
            });
            winshun::Json envelope(winshun::Json::Object {
                {"ok", winshun::Json(true)},
                {"result", std::move(resultObj)},
            });
            say(envelope.dump());
            return 0;
        }
        if (is(at, "open")) {
            say("Opened\n");
            return 0;
        }
        if (is(at, "search")) {
            std::string output;
            if (mode == "empty" || mode == "nomatch") {
                output = "No relevant passages for \"x\".\n";
            } else if (mode == "junk") {
                output = "this is not the passage format\n";
            } else {
                output = "2 relevant passages in 2 documents.\n"
                         "[1] 笔记/计划.md (项目计划, L3)\n"
                         "     3\xE2\x86\x92- 项目管理的第一步\n"
                         "[2] 笔记/归档/旧.md (旧项目, L1)\n"
                         "     1\xE2\x86\x92旧的 项目管理 草稿\n";
            }
            winshun::Json resultObj(winshun::Json::Object {
                {"mode", winshun::Json("search")},
                {"output", winshun::Json(output)},
                {"space", winshun::Json(space)},
            });
            winshun::Json envelope(winshun::Json::Object {
                {"ok", winshun::Json(true)},
                {"result", std::move(resultObj)},
            });
            say(envelope.dump());
            return 0;
        }
    }

    if (source == "dinox") {
        if (is(0, "--version")) {
            say("3.5.2\n");
            return 0;
        }
        if (is(0, "meta")) {
            say("{\"ok\":true,\"data\":{\"stale\":false,\"stats\":{\"notes_count\":792,\"tags_count\":120}}}");
            return 0;
        }
        if (mode == "fail") {
            say("{\"ok\":false,\"code\":\"INTERNAL_ERROR\",\"message\":\"better-sqlite3 was built for another "
                "Node.js\",\"exit_code\":1}");
            return 1;
        }
        if (mode == "junk") {
            say("this is not json either");
            return 0;
        }
        if (mode == "empty") {
            say("{\"ok\":true,\"data\":{\"meta\":{\"total_count\":0},\"notes\":[]}}");
            return 0;
        }
        say(kDinoxNotes);
        return 0;
    }

    const std::size_t at = (!args.empty() && args[0].rfind("vault=", 0) == 0) ? 1 : 0;
    if (is(at, "version")) {
        say("1.12.7 (stub)\n");
        return 0;
    }
    if (is(at, "vault")) {
        say("TestVault\n");
        return 0;
    }
    if (is(at, "vaults")) {
        say("TestVault\tC:\\Temp\\TestVault\n");
        return 0;
    }
    if (is(at, "open")) {
        if (mode == "fail") {
            say("Error: Vault not found.\n");
            return 0;
        }
        say("Opened: notes/Plan.md\n");
        return 0;
    }
    if (is(at, "read")) {
        say("# Plan\n\nbody text from the note\n");
        return 0;
    }
    if (is(at, "search:context") || is(at, "search")) {
        if (mode == "fail") {
            say("Vault not found.\n");
            return 0;
        }
        // Obsidian closed: the real CLI says this, exit 0, and nothing else works.
        if (mode == "closed") {
            say("The CLI is unable to find Obsidian. Please make sure Obsidian is running and try again.\n");
            return 0;
        }
        if (mode == "junk") {
            say("not a json answer");
            return 0;
        }
        if (mode == "empty") {
            say("[]");
            return 0;
        }
        // The real CLI prints this sentence, exit 0, when nothing matches.
        if (mode == "nomatch") {
            say("No matches found.\n");
            return 0;
        }
        say(kObsidianRows);
        return 0;
    }
    say("Error: Command not found.");
    return 0;
}