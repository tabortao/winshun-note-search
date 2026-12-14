#include "dinox.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <string>
#include <vector>

using winshun::Json;

namespace dx {
namespace {

bool endsWith(const std::wstring& text, const wchar_t* tail)
{
    const std::size_t n = std::wcslen(tail);
    return text.size() >= n && text.compare(text.size() - n, n, tail) == 0;
}

std::wstring nodeExe(const std::string& configured)
{
    const std::string wanted = ns::trim(configured);
    if (!wanted.empty()) {
        const std::wstring path = winshun::wide(wanted);
        if (ns::isFile(path))
            return path;
    }
    const std::wstring npm = ns::appData();
    const std::wstring local = ns::localAppData();
    const std::wstring programFiles = ns::envDir(L"PROGRAMFILES");
    // Auto-detected programs have to live on a fixed disk: a stick or a share
    // that happens to hold the same folder is not the app the user installed.
    auto fixedOnly = [](const std::wstring& found) {
        return !found.empty() && ns::onFixedDrive(found) ? found : std::wstring();
    };
    for (const std::wstring& dir : {npm, local}) {
        if (!dir.empty()) {
            if (const std::wstring found = fixedOnly(ns::findIn(dir + L"\\npm", {L"node.exe"})); !found.empty())
                return found;
        }
    }
    if (const std::wstring found = fixedOnly(ns::findIn(programFiles + L"\\nodejs", {L"node.exe"})); !found.empty())
        return found;
    if (const std::wstring found = fixedOnly(ns::findIn(local + L"\\Programs\\nodejs", {L"node.exe"})); !found.empty())
        return found;
    if (const std::wstring found = fixedOnly(ns::findIn(local + L"\\Volta\\bin", {L"node.exe"})); !found.empty())
        return found;
    return fixedOnly(ns::findOnPath({L"node.exe"}));
}

std::wstring cliScript()
{
    const std::wstring appdata = ns::appData();
    const std::wstring local = ns::localAppData();
    const wchar_t* tail = L"\\node_modules\\@dinoxx\\dinox-cli\\dist\\dinox.js";
    for (const std::wstring& base : {appdata + L"\\npm", local + L"\\npm"}) {
        const std::wstring path = base + tail;
        if (ns::isFile(path) && ns::onFixedDrive(path))
            return path;
    }
    return {};
}

Cli classify(const std::wstring& path)
{
    Cli cli;
    cli.mode = Cli::Mode::Exe;
    cli.exe = winshun::utf8(path);
    if (endsWith(path, L".js")) {
        cli.mode = Cli::Mode::Script;
        cli.script = cli.exe;
        cli.exe.clear();
    } else if (endsWith(path, L".cmd") || endsWith(path, L".bat")) {
        cli.mode = Cli::Mode::Cmd;
        cli.exe = winshun::utf8(ns::envDir(L"ComSpec"));
        if (cli.exe.empty())
            cli.exe = "C:\\Windows\\System32\\cmd.exe";
        cli.shim = winshun::utf8(path);
    }
    cli.display = winshun::utf8(path);
    return cli;
}

// `script` overrides the cliPath setting (auto-detection has no settings copy
// to put it in: a Json copy would share its object with the host's).
Cli resolve(const Json& settings, const std::wstring& script = {})
{
    Cli cli;
    const std::string configured = script.empty() ? ns::settingText(settings, "dinoxCli")
                                                  : winshun::utf8(script);
    if (!configured.empty())
        cli = classify(winshun::wide(configured));
    if (cli.mode == Cli::Mode::None)
        return cli;
    if (cli.mode == Cli::Mode::Script) {
        const std::wstring node = nodeExe(ns::settingText(settings, "dinoxNode"));
        if (node.empty()) {
            const std::wstring shim = ns::findIn(ns::appData() + L"\\npm", {L"dinox.cmd"});
            if (!shim.empty() && ns::onFixedDrive(shim))
                return classify(shim);
            cli.mode = Cli::Mode::None;
            cli.display.clear();
            return cli;
        }
        cli.exe = winshun::utf8(node);
        cli.display = cli.script;
        return cli;
    }
    return cli;
}

// Reached by search threads and by the settings window's worker; guarded.
struct Cache {
    std::mutex mutex;
    std::string key;
    Cli cli;
    std::chrono::steady_clock::time_point at{};
};

Cache& cache()
{
    static Cache value;
    return value;
}

constexpr auto CLI_TTL = std::chrono::seconds(120);

Cli locateFresh(const Json& settings)
{
    Cli cli;
    const std::string configured = ns::settingText(settings, "dinoxCli");
    if (!configured.empty()) {
        const std::wstring path = winshun::wide(configured);
        const bool absolute = path.size() > 1
            && (path[1] == L':' || (path.size() > 2 && path[0] == L'\\' && path[1] == L'\\'));
        if (absolute && !ns::isFile(path))
            return cli; // a path the user typed is a decision: report it, do not guess
        cli = resolve(settings);
        if (cli.ok())
            return cli;
    }
    if (const std::wstring script = cliScript(); !script.empty()) {
        cli = resolve(settings, script);
        if (cli.ok())
            return cli;
    }
    if (const std::wstring shim = ns::findIn(ns::appData() + L"\\npm", {L"dinox.cmd"});
        !shim.empty() && ns::onFixedDrive(shim))
        return classify(shim);
    if (const std::wstring exe = ns::findOnPath({L"dinox.exe"}); !exe.empty() && ns::onFixedDrive(exe))
        return classify(exe);
    if (const std::wstring shim = ns::findOnPath({L"dinox.cmd", L"dinox.bat"});
        !shim.empty() && ns::onFixedDrive(shim))
        return classify(shim);
    return cli;
}

std::vector<std::wstring> prefix(const Cli& cli)
{
    std::vector<std::wstring> args;
    if (cli.mode == Cli::Mode::Script)
        args.push_back(winshun::wide(cli.script));
    else if (cli.mode == Cli::Mode::Cmd) {
        args.push_back(L"/c");
        args.push_back(winshun::wide(cli.shim));
    }
    return args;
}

std::string textOf(const Json& value)
{
    return value.isString() ? value.toString() : std::string();
}

std::string arrayJoined(const Json& value, const char* sep)
{
    std::string out;
    for (const Json& item : value.toArray()) {
        const std::string text = ns::trim(textOf(item));
        if (text.empty())
            continue;
        if (!out.empty())
            out += sep;
        out += text;
    }
    return out;
}

std::string errorText(const Json& answer)
{
    std::string message = ns::trim(textOf(answer["message"]));
    if (message.empty())
        message = ns::trim(textOf(answer["error"]["message"]));
    return ns::head(ns::compact(message), 220);
}

std::string suggested(const Json& answer)
{
    return ns::trim(textOf(answer["suggested_action"]["command"]));
}

void runSearch(const Cli& cli, const std::string& keyword, int limit, int timeoutMs, ns::Outcome& out)
{
    // Options first, keyword last behind `--`: otherwise a keyword that starts
    // with `-` is parsed as an option (dino note search "-卡片" -> unknown option).
    std::vector<std::wstring> args = prefix(cli);
    args.push_back(L"note");
    args.push_back(L"search");
    for (const wchar_t* part : {L"--format", L"json", L"--limit"})
        args.push_back(part);
    args.push_back(std::to_wstring(limit));
    args.push_back(L"--");
    args.push_back(winshun::wide(keyword));

    std::string raw, err;
    DWORD code = 0;
    std::string why;
    const bool finished = ns::runCapture(winshun::wide(cli.exe), args, timeoutMs, raw, err, code, why);
    if (!finished && why == "timeout") {
        out.ok = false;
        out.fail = {"dino 没有在 " + std::to_string(timeoutMs) + " ms 内返回",
                    "dino daemon status 看看后台服务；也可以在插件设置里关掉 Dinox 单独搜别处"};
        return;
    }
    if (!finished) {
        out.ok = false;
        out.fail = {"起不了 dino 命令行", "检查插件设置里的 dino 命令行 / node.exe 路径"};
        return;
    }

    const std::string text = ns::trim(raw);
    const auto parsed = Json::parse(text);
    if (!parsed || !parsed->isObject()) {
        out.ok = false;
        std::string detail = ns::compact(ns::trim(err.empty() ? text : err));
        if (detail.empty())
            detail = "退出码 " + std::to_string(code);
        out.fail = {"看不懂 dino 的输出", ns::head(detail, 220)};
        return;
    }
    if ((*parsed)["ok"].isBool() && !(*parsed)["ok"].toBool()) {
        const std::string detail = errorText(*parsed);
        const std::string next = suggested(*parsed);
        const std::string kind = textOf((*parsed)["code"]);
        if (kind.find("AUTH") != std::string::npos || kind.find("LOGIN") != std::string::npos) {
            out.ok = false;
            out.fail = {"dino 还没有登录 Dinox 账号", "在终端运行 dino auth login 扫码登录"};
            return;
        }
        out.ok = false;
        out.fail = {"dino 搜索失败", next.empty() ? (detail.empty() ? "在终端跑一次 dino note search" : detail)
                                                  : next};
        return;
    }

    out.ok = true;
    out.backend = "cli";
    const Json& notes = (*parsed)["data"]["notes"];
    for (const Json& note : notes.toArray()) {
        if (static_cast<int>(out.hits.size()) >= limit)
            break;
        ns::Hit hit;
        hit.source = ns::DINOX;
        hit.id = textOf(note["id"]);
        if (hit.id.empty())
            continue;
        const std::string title = ns::compact(textOf(note["title"]));
        const std::string summary = ns::compact(textOf(note["summary"]));
        hit.title = title.empty() ? ns::head(summary, 120) : ns::head(title, 140);
        if (hit.title.empty())
            hit.title = hit.id;
        hit.doc = hit.title;
        hit.where = arrayJoined(note["boxes"], " / ");
        const std::string tags = arrayJoined(note["tags"], " ");
        hit.updated = ns::utcToLocal(textOf(note["created_at"]));
        hit.sortKey = hit.updated;
        hit.text = summary.empty() ? hit.title : summary;
        hit.detail = ns::head(summary, 4000);
        hit.path = hit.where;
        hit.ref = "dinoxapp://note/details/" + hit.id;
        hit.backend = "cli";
        std::vector<std::string> parts;
        if (!hit.where.empty())
            parts.push_back(hit.where);
        if (!tags.empty())
            parts.push_back(tags);
        if (!hit.updated.empty())
            parts.push_back(hit.updated);
        for (std::size_t i = 0; i < parts.size(); ++i)
            hit.subtitle += (i ? " · " : "") + parts[i];
        out.hits.push_back(std::move(hit));
    }
}

// ---------------------------------------------------------------- opening

std::wstring appFromUninstall()
{
    struct Root {
        HKEY key;
        const wchar_t* sub;
    };
    const Root roots[] = {
        {HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
        {HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
        {HKEY_LOCAL_MACHINE, L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
    };
    for (const Root& root : roots) {
        HKEY key = nullptr;
        if (::RegOpenKeyExW(root.key, root.sub, 0, KEY_READ, &key) != ERROR_SUCCESS)
            continue;
        for (DWORD index = 0;; ++index) {
            wchar_t name[512] = {};
            DWORD length = 512;
            if (::RegEnumKeyExW(key, index, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                break;
            HKEY entry = nullptr;
            if (::RegOpenKeyExW(key, name, 0, KEY_READ, &entry) != ERROR_SUCCESS)
                continue;
            auto value = [entry](const wchar_t* field) {
                wchar_t buffer[1024] = {};
                DWORD size = sizeof buffer;
                if (::RegQueryValueExW(entry, field, nullptr, nullptr, reinterpret_cast<BYTE*>(buffer), &size)
                    != ERROR_SUCCESS)
                    return std::wstring();
                return std::wstring(buffer);
            };
            const std::wstring display = value(L"DisplayName");
            if (display.find(L"Dinox") != std::wstring::npos) {
                const std::wstring exe = ns::iconPath(value(L"DisplayIcon"));
                ::RegCloseKey(entry);
                if (!exe.empty() && ns::isFile(exe) && ns::onFixedDrive(exe)) {
                    ::RegCloseKey(key);
                    return exe;
                }
                continue;
            }
            ::RegCloseKey(entry);
        }
        ::RegCloseKey(key);
    }
    return {};
}

} // namespace

// ---------------------------------------------------------------- discovery

Cli locate(const Json& settings, bool refresh)
{
    const std::string key = ns::settingText(settings, "dinoxCli") + "\n"
        + ns::settingText(settings, "dinoxNode");
    auto& store = cache();
    {
        std::lock_guard<std::mutex> lock(store.mutex);
        const auto now = std::chrono::steady_clock::now();
        if (!refresh && !store.key.empty() && store.key == key && now - store.at < CLI_TTL)
            return store.cli;
    }
    Cli fresh = locateFresh(settings);
    const auto at = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(store.mutex);
        store.cli = fresh;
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

std::string tempFolder()
{
    std::wstring base;
    const DWORD n = ::GetTempPathW(0, nullptr);
    if (n > 0) {
        std::vector<wchar_t> buffer(n);
        if (::GetTempPathW(n, buffer.data()) > 0)
            base.assign(buffer.data());
    }
    if (base.empty())
        base = ns::envDir(L"TEMP");
    std::wstring dir = base + L"winshun-note-search";
    ::CreateDirectoryW(dir.c_str(), nullptr);
    return winshun::utf8(dir);
}

// ---------------------------------------------------------------- test

Test test(const Json& settings)
{
    Test out;
    out.cli = locate(settings);
    if (!out.cli.ok()) {
        out.version.error = "找不到 dino 命令行（PATH、%APPDATA%\\npm、Program Files）";
        out.stats.error = "先装好 npm i -g @dinoxx/dinox-cli";
        return out;
    }

    {
        std::vector<std::wstring> args = prefix(out.cli);
        args.push_back(L"--version");
        std::string raw, err;
        DWORD code = 0;
        std::string why;
        const auto t0 = std::chrono::steady_clock::now();
        const bool finished = ns::runCapture(winshun::wide(out.cli.exe), args, 8000, raw, err, code, why);
        out.version.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0)
                             .count();
        const std::string text = ns::compact(ns::trim(raw));
        if (!finished || code != 0 || text.empty()) {
            out.version.error = !finished ? (why == "timeout" ? "8 秒没有返回" : why)
                                          : ns::head(text.empty() ? ns::compact(ns::trim(err)) : text, 120);
        } else {
            out.version.ok = true;
            out.version.detail = text;
        }
    }

    {
        std::vector<std::wstring> args = prefix(out.cli);
        for (const wchar_t* part : {L"meta", L"stats", L"--format", L"json"})
            args.push_back(part);
        std::string raw, err;
        DWORD code = 0;
        std::string why;
        const auto t0 = std::chrono::steady_clock::now();
        const bool finished = ns::runCapture(winshun::wide(out.cli.exe), args, 8000, raw, err, code, why);
        out.stats.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - t0)
                           .count();
        const auto parsed = Json::parse(ns::trim(raw));
        if (!finished) {
            out.stats.error = why == "timeout" ? "8 秒没有返回" : why;
        } else if (!parsed || !parsed->isObject() || !(*parsed)["ok"].toBool()) {
            out.stats.error = parsed ? errorText(*parsed) : "输出看不懂";
        } else {
            const Json& stats = (*parsed)["data"]["stats"];
            out.stats.ok = true;
            out.stats.detail = std::to_string(static_cast<long long>(stats["notes_count"].toInt(0))) + " 条笔记 · "
                + std::to_string(static_cast<long long>(stats["tags_count"].toInt(0))) + " 个标签";
        }
    }
    return out;
}

// ---------------------------------------------------------------- search

ns::Outcome search(const Json& settings, const std::string& keyword, int limit, int timeoutMs)
{
    ns::Outcome out;
    out.source = ns::DINOX;
    const auto started = std::chrono::steady_clock::now();
    const Cli cli = locate(settings);
    if (!cli.ok()) {
        const std::string configured = ns::settingText(settings, "dinoxCli");
        out.ok = false;
        out.fail = {"找不到 dino 命令行",
                    configured.empty()
                        ? "npm i -g @dinoxx/dinox-cli 装一下，或在插件设置里填 dinox.js 的路径"
                        : "设置里的 dino 命令行不存在：" + ns::head(configured, 100)};
        return out;
    }
    runSearch(cli, keyword, limit, timeoutMs, out);
    out.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                 std::chrono::steady_clock::now() - started)
                 .count();
    return out;
}

// ---------------------------------------------------------------- opening

bool appRegistered()
{
    struct Key {
        HKEY root;
        const wchar_t* path;
    };
    const Key keys[] = {
        {HKEY_CURRENT_USER, L"Software\\Classes\\dinoxapp\\shell\\open\\command"},
        {HKEY_CURRENT_USER, L"Software\\Classes\\dinox\\shell\\open\\command"},
        {HKEY_CURRENT_USER, L"Software\\Classes\\dinox-note\\shell\\open\\command"},
        {HKEY_LOCAL_MACHINE, L"Software\\Classes\\dinoxapp\\shell\\open\\command"},
        {HKEY_LOCAL_MACHINE, L"Software\\Classes\\dinox\\shell\\open\\command"},
        {HKEY_LOCAL_MACHINE, L"Software\\Classes\\dinox-note\\shell\\open\\command"},
    };
    for (const Key& key : keys) {
        HKEY handle = nullptr;
        if (::RegOpenKeyExW(key.root, key.path, 0, KEY_READ, &handle) != ERROR_SUCCESS)
            continue;
        wchar_t value[1024] = {};
        DWORD size = sizeof value;
        const LONG status = ::RegQueryValueExW(handle, L"", nullptr, nullptr,
                                               reinterpret_cast<BYTE*>(value), &size);
        ::RegCloseKey(handle);
        if (status == ERROR_SUCCESS && value[0] != L'\0')
            return true;
    }
    return false;
}

std::wstring appExe(const Json& settings)
{
    const std::string configured = ns::settingText(settings, "dinoxApp");
    if (!configured.empty()) {
        const std::wstring path = winshun::wide(configured);
        return ns::isFile(path) ? path : std::wstring();
    }
    if (const std::wstring found = appFromUninstall(); !found.empty())
        return found;
    for (const wchar_t* root : {L"PROGRAMFILES", L"PROGRAMFILES(X86)", L"LOCALAPPDATA"}) {
        const std::wstring base = ns::envDir(root);
        if (base.empty())
            continue;
        for (const wchar_t* sub : {L"\\Dinox", L"\\Programs\\Dinox"}) {
            const std::wstring found = ns::findIn(base + sub, {L"Dinox.exe"});
            if (!found.empty() && ns::onFixedDrive(found))
                return found;
        }
    }
    return {};
}

bool launchApp(const std::wstring& exe, const std::string& url, std::string& why)
{
    if (exe.empty() || !ns::isFile(exe)) {
        why = "找不到 Dinox.exe";
        return false;
    }
    std::wstring command = ns::quoteArg(exe) + L" " + ns::quoteArg(winshun::wide(url));
    std::vector<wchar_t> writable(command.begin(), command.end());
    writable.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    // No handle inheritance: the child would otherwise keep Win顺's JSON-RPC
    // pipes open after this plugin exits. Dinox forwards the URL to the
    // instance already running and quits, so nothing is waited for.
    if (!::CreateProcessW(exe.c_str(), writable.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT,
                          nullptr, nullptr, &startup, &process)) {
        why = "CreateProcess failed " + std::to_string(::GetLastError());
        return false;
    }
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    return true;
}

bool exportNote(const Json& settings, const std::string& id, const std::string& folder, std::string& path,
                std::string& why)
{
    const Cli cli = locate(settings);
    if (!cli.ok()) {
        why = "找不到 dino 命令行";
        return false;
    }
    const std::wstring wideFolder = winshun::wide(folder);
    ::CreateDirectoryW(wideFolder.c_str(), nullptr);

    std::vector<std::wstring> args = prefix(cli);
    for (const wchar_t* part : {L"note", L"export"})
        args.push_back(part);
    args.push_back(winshun::wide(id));
    for (const wchar_t* part : {L"--type", L"markdown", L"--output"})
        args.push_back(part);
    args.push_back(wideFolder);
    args.push_back(L"--overwrite");
    for (const wchar_t* part : {L"--format", L"json"})
        args.push_back(part);

    std::string raw, err;
    DWORD code = 0;
    std::string runWhy;
    const bool finished = ns::runCapture(winshun::wide(cli.exe), args, 8000, raw, err, code, runWhy);
    if (!finished) {
        why = runWhy == "timeout" ? "导出超时" : runWhy;
        return false;
    }
    const auto parsed = Json::parse(ns::trim(raw));
    if (!parsed || !parsed->isObject() || !(*parsed)["ok"].toBool()) {
        why = parsed ? errorText(*parsed) : ns::compact(ns::trim(err.empty() ? raw : err));
        if (why.empty())
            why = "退出码 " + std::to_string(code);
        return false;
    }
    for (const Json& file : (*parsed)["data"]["files"].toArray()) {
        const std::string written = textOf(file["path"]);
        if (!written.empty()) {
            path = written;
            return true;
        }
    }
    why = "dino 没有说导出的文件在哪";
    return false;
}

} // namespace dx