#include "siyuan.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <vector>

using winshun::Json;

namespace sy {
namespace {

// ---------------------------------------------------------------- caches

// Three search threads and the settings window's worker all reach these caches,
// so every read and write of them is under `mutex`; building a connection is slow
// (network, process start) and happens outside the lock.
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

struct BooksCache {
    std::mutex mutex;
    std::string key;
    std::map<std::string, std::string> names;
    std::chrono::steady_clock::time_point at{};
};

BooksCache& books()
{
    static BooksCache value;
    return value;
}

constexpr auto CONN_TTL = std::chrono::seconds(120);
constexpr auto BOOKS_TTL = std::chrono::seconds(300);

std::wstring configDir()
{
    const std::wstring home = ns::envDir(L"USERPROFILE");
    return home.empty() ? std::wstring() : home + L"\\.config\\siyuan";
}

bool pidAlive(long long pid)
{
    if (pid <= 0)
        return false;
    const HANDLE process = ::OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (!process)
        return false;
    ::CloseHandle(process);
    return true;
}

long long nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// ---------------------------------------------------------------- HTTP

bool apiCall(const Conn& conn, const std::string& path, const Json& payload, int timeoutMs, Json& answer,
             ns::Failure& fail)
{
    ns::HttpResponse response;
    std::string why;
    if (!ns::httpPost(conn.base + path, payload.dump(), conn.token, timeoutMs, response, why)) {
        fail = {"连不上思源内核", conn.base + "（" + why + "）"};
        return false;
    }
    if (response.status == 401 || response.status == 403) {
        fail = {"思源的 token 不对", "在插件设置里填 API token，或留空让它从工作空间的 conf/conf.json 读"};
        return false;
    }
    if (response.status < 200 || response.status >= 300) {
        fail = {"思源接口返回 HTTP " + std::to_string(response.status), conn.base + path};
        return false;
    }
    const auto parsed = Json::parse(response.body);
    if (!parsed || !parsed->isObject()) {
        fail = {"思源的回应看不懂", ns::head(response.body, 120)};
        return false;
    }
    answer = *parsed;
    return true;
}

// Is there a kernel on this address? A wrong token still means "yes".
bool probe(const std::string& base, const std::string& token)
{
    ns::HttpResponse response;
    std::string why;
    if (!ns::httpPost(base + "/api/system/version", "{}", token, 300, response, why))
        return false;
    if (response.status == 401 || response.status == 403)
        return true;
    const auto parsed = Json::parse(response.body);
    return parsed && parsed->isObject() && parsed->has("data");
}

// ---------------------------------------------------------------- CLI

std::map<std::string, std::string> notebooksApi(const Conn& conn, int timeoutMs)
{
    auto& store = books();
    {
        std::lock_guard<std::mutex> lock(store.mutex);
        const auto now = std::chrono::steady_clock::now();
        if (store.key == conn.base && !store.names.empty() && now - store.at < BOOKS_TTL)
            return store.names;
    }
    Json answer;
    ns::Failure fail;
    std::map<std::string, std::string> names;
    if (apiCall(conn, "/api/notebook/lsNotebooks", Json(Json::Object {}), timeoutMs, answer, fail)) {
        for (const Json& book : answer["data"]["notebooks"].toArray()) {
            const std::string id = book["id"].toString();
            if (!id.empty())
                names[id] = ns::plain(book["name"].toString());
        }
    }
    {
        std::lock_guard<std::mutex> lock(store.mutex);
        store.key = conn.base;
        store.names = names;
        store.at = std::chrono::steady_clock::now();
    }
    return names;
}

std::string notebookNameFromWorkspace(const std::string& workspace, const std::string& box)
{
    if (workspace.empty() || box.empty())
        return {};
    const std::wstring path = winshun::wide(workspace) + L"\\data\\" + winshun::wide(box)
        + L"\\.siyuan\\conf.json";
    const auto conf = ns::readJsonFile(path);
    return conf ? ns::plain((*conf)["name"].toString()) : std::string();
}

// ---------------------------------------------------------------- the two backends

bool apiSearch(const Conn& conn, const std::string& keyword, int limit, int timeoutMs,
               std::vector<Json>& blocks, long long& total, ns::Failure& fail)
{
    Json payload(Json::Object {
        {"query", keyword},
        {"page", 1},
        {"pageSize", limit},
        {"method", 0},
        {"orderBy", 0},
        {"groupBy", 0},
    });
    Json answer;
    if (!apiCall(conn, "/api/search/fullTextSearchBlock", payload, timeoutMs, answer, fail))
        return false;
    const long long code = answer["code"].toInt(0);
    if (code != 0) {
        fail = {"思源搜索接口报错", answer["msg"].toString()};
        return false;
    }
    const Json& data = answer["data"];
    const Json& list = data["blocks"].isArray() ? data["blocks"] : data["documents"];
    blocks = list.toArray();
    total = data["matchedBlockCount"].toInt(static_cast<long long>(blocks.size()));
    winshun::debug("siyuan: api " + conn.base + " query=" + keyword + " blocks=" + std::to_string(blocks.size())
                   + " matched=" + std::to_string(total));
    return true;
}

bool cliSearch(const Conn& conn, const std::string& keyword, int limit, int timeoutMs,
               std::vector<Json>& blocks, long long& total, ns::Failure& fail)
{
    // Flags first, keyword last after `--`: a keyword that starts with `-` would
    // otherwise be read as a flag (siyuan search "-卡片" -> unknown shorthand).
    const std::vector<std::wstring> args = {
        L"search",
        L"-w",
        winshun::wide(conn.workspace),
        L"-f",
        L"json",
        L"-s",
        std::to_wstring(limit),
        L"--",
        winshun::wide(keyword),
    };
    std::string out, err;
    DWORD code = 0;
    std::string why;
    const bool finished = ns::runCapture(winshun::wide(conn.cli), args, timeoutMs, out, err, code, why);
    if (!finished && why == "timeout") {
        fail = {"思源命令行没有在预期时间内返回", "siyuan search " + keyword};
        return false;
    }
    if (!finished) {
        fail = {"思源命令行没能启动", why};
        return false;
    }
    const std::string text = ns::trim(out);
    if (code != 0 || text.empty() || text.front() != '{') {
        std::string detail = ns::trim(err.empty() ? text : err);
        fail = {"思源命令行搜索失败", ns::head(ns::compact(detail), 200)};
        return false;
    }
    const auto parsed = Json::parse(text);
    if (!parsed || !parsed->isObject()) {
        fail = {"思源命令行的输出看不懂", ns::head(text, 120)};
        return false;
    }
    blocks = (*parsed)["blocks"].toArray();
    total = (*parsed)["matchedBlockCount"].toInt(static_cast<long long>(blocks.size()));
    return true;
}

std::vector<ns::Hit> rows(const std::vector<Json>& blocks, const std::map<std::string, std::string>& books,
                          int limit, const std::string& backend)
{
    std::vector<ns::Hit> out;
    for (const Json& block : blocks) {
        if (static_cast<int>(out.size()) >= limit)
            break;
        ns::Hit hit;
        hit.source = ns::SIYUAN;
        hit.id = block["id"].toString();
        if (hit.id.empty())
            continue;
        std::string text = ns::plain(block["fcontent"].toString());
        if (text.empty())
            text = ns::plain(block["content"].toString());
        if (text.empty())
            text = ns::plain(block["name"].toString());
        hit.title = text.empty() ? ns::plain(block["hPath"].toString()) : ns::head(text, 160);
        if (hit.title.empty())
            hit.title = hit.id;
        hit.doc = ns::plain(block["ial"]["title"].toString());
        if (hit.doc.empty())
            hit.doc = ns::plain(block["alias"].toString());
        hit.path = ns::plain(block["hPath"].toString());
        hit.updated = ns::when(block["updated"].toString());
        if (hit.updated.empty())
            hit.updated = ns::when(block["created"].toString());
        hit.sortKey = hit.updated;
        const std::string box = block["box"].toString();
        const auto found = books.find(box);
        if (found != books.end())
            hit.where = found->second;
        std::vector<std::string> parts;
        if (!hit.doc.empty() && hit.doc != hit.title)
            parts.push_back(hit.doc);
        if (!hit.where.empty())
            parts.push_back(hit.where);
        if (!hit.updated.empty())
            parts.push_back(hit.updated);
        for (std::size_t i = 0; i < parts.size(); ++i)
            hit.subtitle += (i ? " · " : "") + parts[i];
        hit.text = text.empty() ? hit.title : text;
        std::string anchor = hit.title;
        std::replace(anchor.begin(), anchor.end(), '"', '\'');
        hit.ref = "((" + hit.id + " \"" + anchor + "\"))";
        hit.detail = ns::head(hit.text, 2000);
        hit.backend = backend;
        out.push_back(std::move(hit));
    }
    return out;
}

Conn build(const Json& settings)
{
    Conn conn;
    const std::string explicitBase = ns::settingText(settings, "siyuanUrl");
    conn.explicitBase = !explicitBase.empty();
    conn.workspace = workspacePath(ns::settingText(settings, "siyuanWorkspace"));
    // Two tokens: the one the user typed, and the one this machine's conf.json
    // holds. The second belongs to the local kernel only — it must not travel to
    // an address the user entered ("another computer"), where it would be
    // someone else's HTTP request to read.
    const std::string typedToken = ns::trim(ns::settingText(settings, "siyuanToken"));
    const std::string localToken = typedToken.empty() ? tokenFromConf(conn.workspace) : std::string();
    conn.explicitToken = !typedToken.empty();
    conn.token = typedToken;
    conn.cli = cliPath(ns::settingText(settings, "siyuanCli"));

    std::vector<std::string> candidates;
    if (conn.explicitBase) {
        std::string base = explicitBase;
        while (!base.empty() && base.back() == '/')
            base.pop_back();
        conn.explicitAddress = base;
        candidates.push_back(base);
    } else {
        for (int port : configPorts()) {
            if (candidates.size() >= 6)
                break;
            candidates.push_back("http://127.0.0.1:" + std::to_string(port));
        }
        candidates.push_back("http://127.0.0.1:6806");
    }
    bool withheld = false;
    for (const std::string& candidate : candidates) {
        std::string host;
        int port = 0;
        const bool split = ns::splitBase(candidate, host, port);
        const bool local = split && ns::isLoopbackHost(host); // == tokenAllowedFor(candidate)
        const std::string token = conn.explicitToken ? conn.token : (local ? localToken : std::string());
        if (!conn.explicitToken && !local && !localToken.empty())
            withheld = true;
        if (split && !ns::tcpAccept(host, port, conn.explicitBase ? 300 : 40))
            continue; // nothing listens: no point asking WinHTTP, which waits seconds
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = probe(candidate, token);
        const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - t0)
                                 .count();
        winshun::debug("siyuan: probe " + candidate + (ok ? " ok " : " - ") + std::to_string(ms) + " ms"
                       + (token.empty() && !local ? " (no token: not a loopback address)" : ""));
        if (ok) {
            conn.base = candidate;
            conn.token = token;
            break;
        }
    }
    if (conn.base.empty()) {
        // Nothing answered; keep the token for the settings window to report on,
        // but only when the address is local or the user typed it themselves.
        std::string host;
        int port = 0;
        const bool local = ns::splitBase(conn.explicitAddress, host, port) && ns::isLoopbackHost(host);
        conn.token = conn.explicitToken ? typedToken : (local || !conn.explicitBase ? localToken : std::string());
    }
    conn.localTokenWithheld = withheld && conn.token.empty();
    winshun::debug("siyuan: base=" + (conn.base.empty() ? "(none)" : conn.base)
                   + " token=" + (conn.token.empty() ? "(none)" : "(set)")
                   + " workspace=" + (conn.workspace.empty() ? "(none)" : conn.workspace)
                   + " cli=" + (conn.cli.empty() ? "(none)" : conn.cli));
    return conn;
}

} // namespace

// ---------------------------------------------------------------- discovery

std::vector<int> configPorts()
{
    std::vector<int> alive, rest;
    const auto conf = ns::readJsonFile(configDir() + L"\\port.json");
    if (conf && conf->isObject()) {
        struct Entry {
            long long pid;
            int port;
        };
        std::vector<Entry> entries;
        for (const auto& [key, value] : conf->toObject()) {
            long long pid = 0;
            try {
                pid = std::stoll(key);
            } catch (...) {
                continue;
            }
            int port = 0;
            if (value.isNumber())
                port = static_cast<int>(value.toInt());
            else if (value.isString())
                port = std::atoi(value.toString().c_str());
            if (port > 0 && port < 65536)
                entries.push_back({pid, port});
        }
        // Newer processes have larger PIDs, so the live kernel tends to sort first.
        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
            const bool aliveA = pidAlive(a.pid), aliveB = pidAlive(b.pid);
            if (aliveA != aliveB)
                return aliveA;
            return a.pid > b.pid;
        });
        for (const Entry& entry : entries)
            (pidAlive(entry.pid) ? alive : rest).push_back(entry.port);
    }
    std::vector<int> ports;
    for (const std::vector<int>* list : {&alive, &rest}) {
        for (int port : *list) {
            if (std::find(ports.begin(), ports.end(), port) == ports.end())
                ports.push_back(port);
        }
    }
    return ports;
}

std::string workspacePath(const std::string& setting)
{
    std::string wanted = ns::trim(setting);
    if (wanted.size() >= 2 && wanted.front() == '"' && wanted.back() == '"')
        wanted = ns::trim(wanted.substr(1, wanted.size() - 2));
    if (!wanted.empty() && ns::isDirectory(winshun::wide(wanted)))
        return wanted;

    const auto conf = ns::readJsonFile(configDir() + L"\\workspace.json");
    if (conf && conf->isArray()) {
        const auto& list = conf->toArray();
        for (auto it = list.rbegin(); it != list.rend(); ++it) {
            const std::string path = it->toString();
            if (!path.empty() && ns::isDirectory(winshun::wide(path)))
                return path;
        }
    }
    const std::wstring home = ns::envDir(L"USERPROFILE");
    const std::vector<std::wstring> guesses = {home + L"\\SiYuan", home + L"\\Documents\\SiYuan"};
    for (const std::wstring& guess : guesses) {
        if (ns::isDirectory(guess))
            return winshun::utf8(guess);
    }
    return {};
}

bool tokenAllowedFor(const std::string& base)
{
    std::string host;
    int port = 0;
    return ns::splitBase(base, host, port) && ns::isLoopbackHost(host);
}

std::string tokenFromConf(const std::string& workspace)
{
    std::vector<std::wstring> paths;
    if (!workspace.empty())
        paths.push_back(winshun::wide(workspace) + L"\\conf\\conf.json");
    paths.push_back(configDir() + L"\\conf\\conf.json");
    for (const std::wstring& path : paths) {
        const auto conf = ns::readJsonFile(path);
        if (!conf || !conf->isObject())
            continue;
        const std::string token = ns::trim((*conf)["api"]["token"].toString());
        if (!token.empty())
            return token;
    }
    return {};
}

// Where SiYuan is installed, according to the uninstall entry the installer
// writes (DisplayIcon -> <安装目录>\SiYuan.exe,0). Works for any drive without
// guessing at one.
std::wstring installDirFromRegistry()
{
    struct Root {
        HKEY key;
        const wchar_t* sub;
    };
    const Root roots[] = {
        {HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
        {HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
        {HKEY_LOCAL_MACHINE, L"Software\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
    };
    for (const Root& root : roots) {
        HKEY key = nullptr;
        if (::RegOpenKeyExW(root.key, root.sub, 0, KEY_READ, &key) != ERROR_SUCCESS)
            continue;
        std::wstring found;
        for (DWORD index = 0; found.empty(); ++index) {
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
            if (display.find(L"SiYuan") != std::wstring::npos || display.find(L"思源") != std::wstring::npos) {
                const std::wstring icon = ns::iconPath(value(L"DisplayIcon"));
                const std::size_t slash = icon.find_last_of(L"\\/");
                if (slash != std::wstring::npos && slash > 2)
                    found = icon.substr(0, slash);
            }
            ::RegCloseKey(entry);
        }
        ::RegCloseKey(key);
        if (!found.empty())
            return found;
    }
    return {};
}

std::string cliPath(const std::string& setting)
{
    std::string wanted = ns::trim(setting);
    if (wanted.size() >= 2 && wanted.front() == '"' && wanted.back() == '"')
        wanted = ns::trim(wanted.substr(1, wanted.size() - 2));
    if (!wanted.empty() && ns::isFile(winshun::wide(wanted)))
        return wanted;

    wchar_t found[MAX_PATH * 4];
    if (::SearchPathW(nullptr, L"siyuan.exe", nullptr, static_cast<DWORD>(std::size(found)), found, nullptr) > 0) {
        const std::wstring path(found);
        if (ns::onFixedDrive(path))
            return winshun::utf8(path);
    }

    // Only places the system itself names. Scanning C:..H:\Program Files would
    // run whatever a second drive or a plugged-in stick happens to hold, with no
    // user action beyond typing a keyword; the uninstall entry covers installs
    // on other drives (F:\Program Files\SiYuan, say) and comes from the system.
    struct Env {
        const wchar_t* name;
        std::vector<std::wstring> subdirs;
    };
    const std::vector<Env> envs = {
        {L"LOCALAPPDATA", {L"\\Programs\\SiYuan", L"\\SiYuan"}},
        {L"PROGRAMFILES", {L"\\SiYuan"}},
        {L"PROGRAMFILES(X86)", {L"\\SiYuan"}},
    };
    for (const Env& env : envs) {
        const std::wstring root = ns::envDir(env.name);
        if (root.empty())
            continue;
        for (const std::wstring& sub : env.subdirs) {
            const std::wstring path = root + sub + L"\\resources\\kernel\\siyuan.exe";
            if (ns::isFile(path) && ns::onFixedDrive(path))
                return winshun::utf8(path);
        }
    }

    if (const std::wstring install = installDirFromRegistry(); !install.empty()) {
        const std::wstring path = install + L"\\resources\\kernel\\siyuan.exe";
        if (ns::isFile(path) && ns::onFixedDrive(path))
            return winshun::utf8(path);
    }
    return {};
}

Conn connection(const Json& settings, bool refresh)
{
    const std::string key = ns::settingText(settings, "siyuanUrl") + "\n"
        + ns::settingText(settings, "siyuanToken") + "\n" + ns::settingText(settings, "siyuanWorkspace") + "\n"
        + ns::settingText(settings, "siyuanCli");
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
    {
        std::lock_guard<std::mutex> lock(store.mutex);
        store.key.clear();
        store.at = {};
    }
    auto& booksStore = books();
    {
        std::lock_guard<std::mutex> lock(booksStore.mutex);
        booksStore.names.clear();
        booksStore.key.clear();
        booksStore.at = {};
    }
}

// ---------------------------------------------------------------- test

Test test(const Json& settings)
{
    Test out;
    out.conn = build(settings);

    if (out.conn.hasBase()) {
        ns::HttpResponse response;
        std::string why;
        const auto t0 = std::chrono::steady_clock::now();
        const bool sent = ns::httpPost(out.conn.base + "/api/system/version", "{}", out.conn.token, 900,
                                       response, why);
        out.api.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - t0)
                         .count();
        if (!sent) {
            out.api.error = why;
        } else if (response.status == 401 || response.status == 403) {
            out.api.error = "HTTP " + std::to_string(response.status) + "：token 不对";
        } else if (response.status < 200 || response.status >= 300) {
            out.api.error = "HTTP " + std::to_string(response.status);
        } else {
            const auto parsed = Json::parse(response.body);
            const std::string version = parsed ? (*parsed)["data"].toString() : std::string();
            if (version.empty()) {
                out.api.error = "回应看不懂：" + response.body.substr(0, 80);
            } else {
                out.api.ok = true;
                out.api.detail = "内核 " + version;
            }
        }
    } else if (out.conn.localTokenWithheld) {
        out.api.error = "这个地址不是本机，本机读到的 token 没有发送；请在设置里填它自己的 token";
    } else if (!out.conn.explicitAddress.empty()) {
        out.api.error = "连不上设置里填的 " + out.conn.explicitAddress;
    } else {
        out.api.error = "没有可用的端口（port.json 里没有活着的内核，6806 也不通）";
    }

    if (out.conn.hasCli()) {
        std::string stdoutText;
        std::string stderrText;
        DWORD exitCode = 1;
        std::string why;
        const auto t0 = std::chrono::steady_clock::now();
        const bool finished = ns::runCapture(
            winshun::wide(out.conn.cli),
            {L"sql", L"SELECT COUNT(*) AS n FROM blocks", L"-w", winshun::wide(out.conn.workspace), L"-f",
             L"json"},
            8000, stdoutText, stderrText, exitCode, why);
        out.cli.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - t0)
                         .count();
        const auto parsed = Json::parse(stdoutText);
        if (!finished) {
            out.cli.error = why == "timeout" ? "8 秒没有返回" : why;
        } else if (exitCode != 0) {
            out.cli.error = ns::trim(stderrText).empty() ? "退出码 " + std::to_string(exitCode)
                                                         : ns::head(ns::compact(ns::trim(stderrText)), 120);
        } else if (!parsed || !parsed->isArray() || parsed->toArray().empty()) {
            out.cli.error = "输出看不懂：" + ns::head(stdoutText, 80);
        } else {
            const long long count = parsed->toArray().front()["n"].toInt(0);
            out.cli.ok = true;
            out.cli.detail = std::to_string(count) + " 个块";
        }
    } else {
        out.cli.error = "找不到 siyuan.exe 或工作空间";
    }
    return out;
}

// ---------------------------------------------------------------- search

ns::Outcome search(const Json& settings, const std::string& keyword, int limit, int timeoutMs)
{
    ns::Outcome out;
    out.source = ns::SIYUAN;
    const long long startedAt = nowMs();
    ns::Failure apiFail;
    ns::Failure cliFail;
    Conn conn = connection(settings);
    bool apiAnswered = false;
    std::vector<Json> apiBlocks;
    long long apiTotal = 0;

    if (conn.hasBase()) {
        // Leave the CLI its share of the budget: the two run one after the
        // other inside this source's timeout, not side by side.
        const int apiTimeout = std::max(500, timeoutMs * 3 / 5);
        if (apiSearch(conn, keyword, limit, apiTimeout, apiBlocks, apiTotal, apiFail)) {
            apiAnswered = true;
            if (!apiBlocks.empty()) {
                out.ok = true;
                out.backend = "api";
                out.hits = rows(apiBlocks, notebooksApi(conn, 800), limit, out.backend);
                out.ms = nowMs() - startedAt;
                return out;
            }
        } else {
            connection(settings, true); // the port may have moved to another kernel
        }
    } else if (!conn.explicitAddress.empty()) {
        apiFail = {"连不上思源笔记", conn.explicitAddress};
    } else {
        apiFail = {"没有找到正在运行的思源内核",
                   "可以在插件设置里填内核地址，例如 http://127.0.0.1:6806"};
    }

    // The API says "no hits" — for Chinese that has been wrong before (see
    // siyuan.h), so the CLI gets one chance before we believe it. A keyword
    // without CJK and no API hit is believed right away: the CLI is the slower
    // path, and English searches do work through the API.
    const bool worthAskingCli = conn.hasCli() && (!apiAnswered || ns::hasCjk(keyword));

    if (worthAskingCli) {
        std::vector<Json> cliBlocks;
        long long cliTotal = 0;
        const int left = static_cast<int>(timeoutMs - (nowMs() - startedAt));
        const int cliTimeout = std::max(600, left);
        if (cliSearch(conn, keyword, limit, cliTimeout, cliBlocks, cliTotal, cliFail)) {
            out.ok = true;
            out.backend = "cli";
            std::map<std::string, std::string> names;
            for (const Json& block : cliBlocks) {
                const std::string box = block["box"].toString();
                if (!box.empty() && names.find(box) == names.end())
                    names[box] = notebookNameFromWorkspace(conn.workspace, box);
            }
            out.hits = rows(cliBlocks, names, limit, out.backend);
            out.ms = nowMs() - startedAt;
            return out;
        }
    }

    if (apiAnswered) {
        // The API really did answer, it just has nothing: an empty success.
        out.ok = true;
        out.backend = "api";
        out.ms = nowMs() - startedAt;
        return out;
    }

    out.ok = false;
    if (!cliFail.title.empty())
        out.fail = cliFail;
    else
        out.fail = apiFail;
    if (out.fail.next.empty())
        out.fail.next = "设置 › 插件 › 笔记搜索 里可以改地址、token，或先关掉这个来源";
    out.ms = nowMs() - startedAt;
    return out;
}

} // namespace sy