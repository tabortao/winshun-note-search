#include "obsidian.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <cctype>
#include <string>
#include <vector>

using winshun::Json;

namespace ob {
namespace {

// ---------------------------------------------------------------- paths

std::string lastSegment(const std::string& path)
{
    const std::size_t cut = path.find_last_of("/\\");
    return cut == std::string::npos ? path : path.substr(cut + 1);
}

std::string folderOf(const std::string& path)
{
    const std::size_t cut = path.find_last_of('/');
    if (cut == std::string::npos)
        return {};
    std::string folder = path.substr(0, cut);
    folder.erase(std::remove(folder.begin(), folder.end(), '\\'), folder.end());
    return folder;
}

std::string lower(std::string text)
{
    for (char& ch : text)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return text;
}

std::string stem(const std::string& path)
{
    std::string name = lastSegment(path);
    if (name.size() > 3 && lower(name.substr(name.size() - 3)) == ".md")
        name = name.substr(0, name.size() - 3);
    return name;
}

// ---------------------------------------------------------------- discovery

std::wstring fromRegistry()
{
    const wchar_t* keys[] = {
        L"Software\\Classes\\obsidian\\shell\\open\\command",
    };
    for (const wchar_t* key : keys) {
        HKEY handle = nullptr;
        if (::RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_READ, &handle) != ERROR_SUCCESS)
            continue;
        wchar_t value[2048] = {};
        DWORD size = sizeof value;
        const LONG status = ::RegQueryValueExW(handle, L"", nullptr, nullptr,
                                               reinterpret_cast<BYTE*>(value), &size);
        ::RegCloseKey(handle);
        if (status != ERROR_SUCCESS || value[0] == L'\0')
            continue;
        std::wstring text = value;
        // "C:\path\Obsidian.exe" "%1"  ->  C:\path\Obsidian.exe
        if (text.front() == L'"') {
            const std::size_t close = text.find(L'"', 1);
            text = close == std::wstring::npos ? std::wstring() : text.substr(1, close - 1);
        } else {
            const std::size_t space = text.find(L' ');
            if (space != std::wstring::npos)
                text.erase(space);
        }
        if (!text.empty() && ns::isFile(text) && ns::onFixedDrive(text))
            return text;
    }
    return {};
}

// Obsidian.exe sits in the install folder; Obsidian.com (the console wrapper
// that actually prints) is right next to it.
std::wstring siblingConsole(const std::wstring& exe)
{
    const std::size_t slash = exe.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return {};
    const std::wstring com = exe.substr(0, slash) + L"\\Obsidian.com";
    return ns::isFile(com) ? com : std::wstring();
}

std::wstring obsidianExe()
{
    if (const std::wstring found = fromRegistry(); !found.empty())
        return found;
    for (const wchar_t* root : {L"PROGRAMFILES", L"PROGRAMFILES(X86)", L"LOCALAPPDATA"}) {
        const std::wstring base = ns::envDir(root);
        if (base.empty())
            continue;
        for (const wchar_t* sub : {L"\\Obsidian", L"\\Programs\\Obsidian"}) {
            const std::wstring found = ns::findIn(base + sub, {L"Obsidian.exe"});
            if (!found.empty() && ns::onFixedDrive(found))
                return found;
        }
    }
    return {};
}

// `auto` prefers the console wrapper; `exe` is the fallback that usually shows
// nothing on stdout, and the settings say so.
std::wstring resolveCli(const Json& settings)
{
    const std::string wanted = ns::settingText(settings, "obsidianCli");
    const std::string mode = ns::settingText(settings, "obsidianOutput");
    const bool forceExe = mode == "exe";

    if (!wanted.empty()) {
        const std::wstring path = winshun::wide(wanted);
        const std::wstring com = siblingConsole(path);
        if (!forceExe && !com.empty())
            return com;
        if (ns::isFile(path))
            return path;
        return {};
    }
    const std::wstring exe = obsidianExe();
    if (exe.empty())
        return {};
    if (!forceExe) {
        if (const std::wstring com = siblingConsole(exe); !com.empty())
            return com;
    }
    return exe;
}

struct Vault {
    std::string name;
    std::string path;
    bool open = false;
};

std::vector<Vault> vaults()
{
    std::vector<Vault> out;
    const auto conf = ns::readJsonFile(ns::appData() + L"\\obsidian\\obsidian.json");
    if (!conf || !conf->isObject())
        return out;
    for (const auto& [id, value] : (*conf)["vaults"].toObject()) {
        (void)id;
        const std::string path = value["path"].toString();
        if (path.empty())
            continue;
        Vault vault;
        vault.path = path;
        vault.name = lastSegment(path);
        vault.open = value["open"].toBool();
        if (!vault.name.empty())
            out.push_back(vault);
    }
    return out;
}

// The settings window's worker and a search thread both come here, so the
// fields are read and written under `mutex`; build() runs outside it.
struct Cache {
    std::mutex mutex;
    std::string key;
    Conn conn;
    std::chrono::steady_clock::time_point at{};
};

Cache& cache()
{
    static Cache value;
    return value;
}

constexpr auto CONN_TTL = std::chrono::seconds(120);

Conn build(const Json& settings)
{
    Conn conn;
    const std::wstring cli = resolveCli(settings);
    if (!cli.empty()) {
        conn.cli = winshun::utf8(cli);
        const std::string cliLower = lower(conn.cli);
        conn.console = cliLower.size() < 4 || cliLower.substr(cliLower.size() - 4) != ".exe";
    }

    const std::vector<Vault> all = vaults();
    for (const Vault& vault : all)
        conn.vaults += (conn.vaults.empty() ? "" : "、") + vault.name;

    const std::string wanted = ns::settingText(settings, "obsidianVault");
    const std::string wantedLower = lower(wanted);
    const Vault* chosen = nullptr;
    if (!wanted.empty()) {
        // A name the user typed is a decision: pass it on even when
        // obsidian.json does not know it (the CLI then says "Vault not found",
        // which is a much better answer than silently searching another vault).
        for (const Vault& vault : all) {
            if (lower(vault.name) == wantedLower || lower(vault.path) == wantedLower) {
                chosen = &vault;
                break;
            }
        }
    } else {
        for (const Vault& vault : all) {
            if (vault.open) {
                chosen = &vault;
                break;
            }
        }
        if (!chosen && !all.empty())
            chosen = &all.front();
    }
    if (chosen) {
        conn.vaultName = chosen->name;
        conn.vaultRoot = chosen->path;
    } else if (!wanted.empty()) {
        conn.vaultName = wanted; // the user typed one we have not seen
    }
    return conn;
}

// ---------------------------------------------------------------- running the CLI

struct Answer {
    bool ran = false;
    DWORD exitCode = 0;
    std::string out;
    std::string err;
    std::string why;
};

Answer runPlain(const Conn& conn, const std::vector<std::string>& args, int timeoutMs)
{
    Answer answer;
    if (conn.cli.empty()) {
        answer.why = "找不到 Obsidian 的命令行";
        return answer;
    }
    std::vector<std::wstring> wide;
    for (const std::string& arg : args)
        wide.push_back(winshun::wide(arg));
    answer.ran = ns::runCapture(winshun::wide(conn.cli), wide, timeoutMs, answer.out, answer.err,
                                answer.exitCode, answer.why);
    return answer;
}

Answer run(const Conn& conn, const std::vector<std::string>& args, int timeoutMs)
{
    if (conn.vaultName.empty())
        return runPlain(conn, args, timeoutMs);
    // vault= has to be the first argument.
    std::vector<std::string> withVault;
    withVault.push_back("vault=" + conn.vaultName);
    withVault.insert(withVault.end(), args.begin(), args.end());
    return runPlain(conn, withVault, timeoutMs);
}

// "Error: …", "Vault not found." or nothing at all: the CLI failed, even
// though it always exits 0.
bool badAnswer(const std::string& text)
{
    const std::string lowered = lower(text);
    return text.empty() || lowered.rfind("error", 0) == 0 || lowered.find("vault not found") != std::string::npos;
}

// The CLI exits 0 even when it failed: whatever came out decides.
bool looksLikeJson(const std::string& text)
{
    const std::string trimmed = ns::trim(text);
    return !trimmed.empty() && (trimmed.front() == '[' || trimmed.front() == '{');
}

// `search` and `search:context` answer "No matches found." (plain text, exit 0)
// when nothing matches. That is an answer with zero hits, not a failure — and
// it comes back before any JSON, so it has to be recognised here.
bool noMatches(const std::string& text)
{
    const std::string lowered = lower(ns::compact(text));
    return lowered.rfind("no matches", 0) == 0 || lowered.rfind("no results", 0) == 0
        || lowered.rfind("nothing found", 0) == 0;
}

// The CLI needs a running Obsidian: with the app closed it answers "The CLI is
// unable to find Obsidian…" (or a refused connection) instead of searching.
// Recognising that ends the source right away — no second command, no switching
// to Obsidian.exe, nothing that would keep the user waiting for nothing.
bool notRunning(const std::string& text)
{
    const std::string lowered = lower(text);
    return lowered.find("unable to find obsidian") != std::string::npos
        || lowered.find("make sure obsidian is running") != std::string::npos
        || lowered.find("obsidian is not running") != std::string::npos
        || lowered.find("econnrefused") != std::string::npos
        || lowered.find("connection refused") != std::string::npos;
}

std::string failureText(const Answer& answer)
{
    const std::string out = ns::compact(ns::trim(answer.out));
    const std::string err = ns::compact(ns::trim(answer.err));
    if (!out.empty())
        return ns::head(out, 160);
    if (!err.empty())
        return ns::head(err, 160);
    if (!answer.ran)
        return answer.why;
    return "退出码 " + std::to_string(answer.exitCode) + "，没有输出";
}

std::string fileTime(const Conn& conn, const std::string& path)
{
    if (conn.vaultRoot.empty() || path.empty())
        return {};
    std::wstring full = winshun::wide(conn.vaultRoot);
    if (!full.empty() && full.back() != L'\\' && full.back() != L'/')
        full.push_back(L'\\');
    std::wstring relative = winshun::wide(path);
    for (wchar_t& ch : relative)
        if (ch == L'/')
            ch = L'\\';
    full += relative;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!::GetFileAttributesExW(full.c_str(), GetFileExInfoStandard, &data))
        return {};
    ULARGE_INTEGER stamp{};
    stamp.LowPart = data.ftLastWriteTime.dwLowDateTime;
    stamp.HighPart = data.ftLastWriteTime.dwHighDateTime;
    return ns::fileTimeLocal(static_cast<long long>(stamp.QuadPart));
}

std::vector<Json> parseSearch(const std::string& text)
{
    const auto parsed = Json::parse(ns::trim(text));
    if (!parsed || !parsed->isArray())
        return {};
    return parsed->toArray();
}

} // namespace

// ---------------------------------------------------------------- discovery

std::string knownVaults()
{
    std::string names;
    for (const Vault& vault : vaults())
        names += (names.empty() ? "" : "、") + vault.name;
    return names;
}

Conn connection(const Json& settings, bool refresh)
{
    const std::string key = ns::settingText(settings, "obsidianCli") + "\n"
        + ns::settingText(settings, "obsidianOutput") + "\n" + ns::settingText(settings, "obsidianVault");
    auto& store = cache();
    {
        std::lock_guard<std::mutex> lock(store.mutex);
        const auto now = std::chrono::steady_clock::now();
        if (!refresh && !store.key.empty() && store.key == key && now - store.at < CONN_TTL)
            return store.conn;
    }
    Conn fresh = build(settings);
    const auto at = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(store.mutex);
        store.conn = fresh;
        store.key = key;
        store.at = at;
    }
    return fresh;
}

void forget()
{
    auto& store = cache();
    std::lock_guard<std::mutex> lock(store.mutex);
    store.key.clear();
    store.at = {};
}

// ---------------------------------------------------------------- test

Test test(const Json& settings)
{
    Test out;
    out.conn = build(settings);

    if (!out.conn.hasCli()) {
        out.cli.error = "找不到 Obsidian（Obsidian.com / Obsidian.exe）";
    } else {
        // `version` needs no vault: asking with vault= made a wrong vault name
        // look like a broken command line.
        const auto t0 = std::chrono::steady_clock::now();
        const Answer answer = runPlain(out.conn, {"version"}, 8000);
        out.cli.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - t0)
                         .count();
        const std::string version = ns::compact(ns::trim(answer.out));
        if (!answer.ran) {
            out.cli.error = answer.why == "timeout" ? "8 秒没有返回" : answer.why;
        } else if (badAnswer(version)) {
            out.cli.error = failureText(answer);
        } else {
            out.cli.ok = true;
            out.cli.detail = ns::head(version, 60);
        }
    }

    if (out.conn.hasVault() && out.cli.ok) {
        const auto t0 = std::chrono::steady_clock::now();
        const Answer answer = run(out.conn, {"vault", "info=name"}, 8000);
        out.vault.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - t0)
                           .count();
        const std::string text = ns::compact(ns::trim(answer.out));
        if (!answer.ran) {
            out.vault.error = answer.why;
        } else if (badAnswer(text)) {
            out.vault.error = failureText(answer);
        } else {
            out.vault.ok = true;
            out.vault.detail = "仓库 " + ns::head(text, 60);
        }
    } else if (!out.conn.hasVault()) {
        out.vault.error = "没有读到仓库列表（%APPDATA%\\obsidian\\obsidian.json），设置里填仓库名";
    } else {
        out.vault.error = "命令行不通，先看上一行";
    }
    return out;
}

// ---------------------------------------------------------------- search

ns::Outcome search(const Json& settings, const std::string& keyword, int limit, int timeoutMs)
{
    ns::Outcome out;
    out.source = ns::OBSIDIAN;
    const auto started = std::chrono::steady_clock::now();
    const Conn conn = connection(settings);

    if (!conn.hasCli()) {
        out.ok = false;
        out.fail = {"没有找到 Obsidian 的命令行",
                    "安装 Obsidian 1.12.7+ 后，在 设置 › 常规 里打开「命令行界面」，再在插件设置里点测试连接"};
        return out;
    }
    if (!conn.hasVault()) {
        out.ok = false;
        out.fail = {"没有找到 Obsidian 仓库",
                    "打开一次 Obsidian，或在插件设置里填仓库名（现在已知：" +
                        (knownVaults().empty() ? std::string("一个都没有") : knownVaults()) + "）"};
        return out;
    }

    Answer answer = run(conn,
                        {"search:context", "query=" + keyword, "format=json",
                         "limit=" + std::to_string(std::max(1, limit))},
                        timeoutMs);
    if (!answer.ran && answer.why == "timeout") {
        out.ok = false;
        out.fail = {"Obsidian 命令行没有在预期时间内返回", "Obsidian 刚启动时会慢一次，再搜一次试试"};
        out.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - started)
                     .count();
        return out;
    }
    if (!answer.ran) {
        out.ok = false;
        out.fail = {"起不了 Obsidian 命令行", answer.why};
        out.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - started)
                     .count();
        return out;
    }

    if (notRunning(answer.out + " " + answer.err)) {
        out.ok = false;
        out.fail = {"Obsidian 没有启动",
                    "先打开 Obsidian 再搜：它的命令行只有 Obsidian 正在运行时才能用"};
        out.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - started)
                     .count();
        return out;
    }

    std::string text = ns::trim(answer.out);
    std::vector<Json> rows;
    bool contextForm = true;
    if (looksLikeJson(text))
        rows = parseSearch(text);

    if (noMatches(text)) {
        // "No matches found." — zero hits, nothing to try again.
        out.ok = true;
        out.backend = "cli";
        out.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - started)
                     .count();
        return out;
    }

    if (!looksLikeJson(text) || text.empty()) {
        // Older CLIs know `search` only, and a broken setup prints a sentence
        // instead of JSON. Try the plain command once before calling it an error.
        const Answer plain = run(
            conn, {"search", "query=" + keyword, "format=json", "limit=" + std::to_string(std::max(1, limit))},
            timeoutMs);
        if (plain.ran && looksLikeJson(plain.out)) {
            text = ns::trim(plain.out);
            rows = parseSearch(text);
            contextForm = false;
        } else if (plain.ran && noMatches(ns::trim(plain.out))) {
            out.ok = true;
            out.backend = "cli";
            out.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - started)
                         .count();
            return out;
        } else {
            out.ok = false;
            const std::string detail = failureText(answer);
            if (lower(detail).find("vault not found") != std::string::npos) {
                out.fail = {"Obsidian 里没有这个仓库", detail};
            } else if (detail.find("Command") != std::string::npos || detail.find("Error") != std::string::npos) {
                out.fail = {"Obsidian 命令行还没打开",
                            "Obsidian › 设置 › 常规 › 命令行界面，打开后重开 Obsidian；" + detail};
            } else if (!conn.console) {
                out.fail = {"Obsidian.exe 不打印命令行输出",
                            "把插件设置里的「CLI 输出方式」改成自动或 Obsidian.com"};
            } else {
                out.fail = {"Obsidian 命令行没有返回结果", detail};
            }
            out.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - started)
                         .count();
            return out;
        }
    }

    out.ok = true;
    out.backend = "cli";
    for (const Json& row : rows) {
        if (static_cast<int>(out.hits.size()) >= limit)
            break;
        const std::string file = row.isString() ? row.toString() : row["file"].toString();
        if (file.empty())
            continue;
        ns::Hit hit;
        hit.source = ns::OBSIDIAN;
        hit.id = file;
        hit.path = file;
        hit.doc = stem(file);
        hit.where = conn.vaultName + (folderOf(file).empty() ? "" : " · " + folderOf(file));
        hit.title = hit.doc.empty() ? file : hit.doc;
        hit.updated = fileTime(conn, file);
        hit.sortKey = hit.updated;

        std::string preview;
        std::string body;
        if (contextForm) {
            for (const Json& match : row["matches"].toArray()) {
                const std::string line = ns::compact(ns::plain(match["text"].toString()));
                if (line.empty())
                    continue;
                const std::string number = std::to_string(static_cast<long long>(match["line"].toInt(0)));
                preview += (preview.empty() ? "" : "\n") + number + "  " + line;
                body += (body.empty() ? "" : "\n") + line;
            }
        }
        if (preview.empty()) {
            preview = file;
            body = hit.doc;
        }
        hit.extra = preview;
        hit.text = body.empty() ? hit.doc : body;
        hit.detail = ns::head(hit.text, 4000);
        hit.ref = wikiRef(file);
        hit.backend = "cli";

        std::vector<std::string> parts;
        if (!hit.where.empty())
            parts.push_back(hit.where);
        if (!hit.updated.empty())
            parts.push_back(hit.updated);
        for (std::size_t i = 0; i < parts.size(); ++i)
            hit.subtitle += (i ? " · " : "") + parts[i];
        out.hits.push_back(std::move(hit));
    }
    out.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                 std::chrono::steady_clock::now() - started)
                 .count();
    return out;
}

// ---------------------------------------------------------------- actions

bool openNote(const Conn& conn, const std::string& path, std::string& why)
{
    if (conn.cli.empty() || path.empty()) {
        why = "没有命令行或路径";
        return false;
    }
    const Answer answer = run(conn, {"open", "path=" + path}, 2500);
    if (!answer.ran) {
        why = answer.why;
        return false;
    }
    const std::string text = ns::compact(ns::trim(answer.out));
    if (text.empty() || lower(text).find("error") == 0) {
        why = failureText(answer);
        return false;
    }
    return true;
}

bool readNote(const Conn& conn, const std::string& path, std::size_t maxChars, std::string& text,
              std::string& why)
{
    if (conn.cli.empty() || path.empty()) {
        why = "没有命令行或路径";
        return false;
    }
    const Answer answer = run(conn, {"read", "path=" + path}, 2500);
    if (!answer.ran) {
        why = answer.why;
        return false;
    }
    const std::string body = ns::trim(answer.out);
    if (body.empty() || (body.size() > 6 && lower(body.substr(0, 6)) == "error:")) {
        why = failureText(answer);
        return false;
    }
    text = ns::head(body, maxChars);
    return true;
}

std::string wikiRef(const std::string& path)
{
    const std::string name = stem(path);
    return name.empty() ? std::string() : "[[" + name + "]]";
}

} // namespace ob