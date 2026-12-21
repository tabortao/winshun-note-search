#include "content.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <string>
#include <vector>

using winshun::Json;

namespace fc {
namespace {

constexpr auto PROBE_TIMEOUT = 2000;

std::string textOf(const Json& value)
{
    return value.isString() ? value.toString() : std::string();
}

std::wstring dirName(const std::wstring& path)
{
    const std::size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

std::wstring fromRegistry()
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
            if (display.find(L"Win顺") != std::wstring::npos || display.find(L"WinShun") != std::wstring::npos) {
                std::wstring location = value(L"InstallLocation");
                while (!location.empty() && (location.back() == L'\\' || location.back() == L'/'))
                    location.pop_back();
                if (location.empty())
                    location = dirName(ns::iconPath(value(L"DisplayIcon")));
                ::RegCloseKey(entry);
                if (!location.empty()) {
                    ::RegCloseKey(key);
                    return location + L"\\bin\\ws.exe";
                }
                continue;
            }
            ::RegCloseKey(entry);
        }
        ::RegCloseKey(key);
    }
    return {};
}

// Returns the ws.exe path, or empty when it cannot be found / is configured badly.
std::wstring locate(const Json& settings)
{
    const std::string configured = ns::trim(ns::settingText(settings, "contentCli"));
    if (!configured.empty()) {
        const std::wstring path = winshun::wide(configured);
        return ns::isFile(path) ? path : std::wstring();
    }
    std::vector<std::wstring> candidates;
    // Inside Win顺 the plugin host sits next to bin\ws.exe.
    wchar_t self[1024] = {};
    if (::GetModuleFileNameW(nullptr, self, 1024) > 0)
        candidates.push_back(dirName(self) + L"\\bin\\ws.exe");
    if (const std::wstring reg = fromRegistry(); !reg.empty())
        candidates.push_back(reg);
    for (const wchar_t* root : {L"PROGRAMFILES", L"PROGRAMFILES(X86)", L"ProgramW6432", L"LOCALAPPDATA"}) {
        const std::wstring base = ns::envDir(root);
        if (base.empty())
            continue;
        candidates.push_back(base + L"\\WinShun\\bin\\ws.exe");
        candidates.push_back(base + L"\\Programs\\WinShun\\bin\\ws.exe");
    }
    if (const std::wstring onPath = ns::findOnPath({L"ws.exe"}); !onPath.empty())
        candidates.push_back(onPath);
    for (const std::wstring& found : candidates) {
        if (ns::isFile(found) && ns::onFixedDrive(found))
            return found;
    }
    return {};
}

std::string localStamp(const std::string& raw)
{
    std::string stamp = ns::trim(raw);
    if (stamp.size() >= 16 && stamp[10] == 'T') {
        stamp[10] = ' ';
        return stamp.substr(0, 16);
    }
    return ns::utcToLocal(stamp);
}

std::string placeOf(const Json& location)
{
    const std::string kind = textOf(location["kind"]);
    const int number = static_cast<int>(location["number"].toInt(0));
    const int line = static_cast<int>(location["line"].toInt(0));
    if (kind == "line" || (kind.empty() && line > 0))
        return "第 " + std::to_string(line > 0 ? line : number) + " 行";
    if (kind == "page")
        return "第 " + std::to_string(number) + " 页";
    if (kind == "slide")
        return "第 " + std::to_string(number) + " 张幻灯片";
    if (kind == "row" || location["sheet"].isString()) {
        const std::string sheet = textOf(location["sheet"]);
        return (sheet.empty() ? std::string() : "[" + sheet + "] ") + "第 " + std::to_string(number) + " 行";
    }
    if (number > 0)
        return "第 " + std::to_string(number) + " 处";
    return {};
}

std::string fileNameOf(const std::string& path)
{
    const std::size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string parentOf(const std::string& path)
{
    const std::size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

bool isTextFile(const std::string& path)
{
    const std::size_t dot = path.find_last_of('.');
    if (dot == std::string::npos)
        return false;
    std::string ext = path.substr(dot + 1);
    for (char& ch : ext)
        ch = static_cast<char>(::tolower(static_cast<unsigned char>(ch)));
    static const char* const kText[] = {
        "md", "markdown", "txt", "text", "json", "yaml", "yml", "xml", "csv", "tsv", "log", "ini", "conf",
        "toml", "js", "mjs", "cjs", "ts", "tsx", "jsx", "py", "c", "cc", "cpp", "h", "hpp", "cs", "java", "go",
        "rs", "html", "htm", "css", "scss", "less", "sql", "bat", "cmd", "ps1", "sh", "vue", "svelte", "lua",
        "r", "rb", "php", "tex", "rst", "org",
    };
    for (const char* item : kText) {
        if (ext == item)
            return true;
    }
    return false;
}

bool envelopeOk(const Json& parsed)
{
    return parsed.isObject() && parsed["connected"].toBool(false);
}

} // namespace

std::string cliDisplay(const Json& settings)
{
    const std::wstring exe = locate(settings);
    return exe.empty() ? std::string() : winshun::utf8(exe);
}

Test test(const Json& settings)
{
    Test out;
    const std::wstring exe = locate(settings);
    if (exe.empty()) {
        out.api.error = "找不到 Win顺 的 bin\\ws.exe";
        return out;
    }
    std::string raw, err;
    DWORD code = 0;
    std::string why;
    const auto t0 = std::chrono::steady_clock::now();
    const bool finished = ns::runCapture(exe, {L"status", L"--json"}, PROBE_TIMEOUT, raw, err, code, why);
    out.api.ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    if (!finished) {
        out.api.error = why == "timeout" ? "2 秒没有返回" : why;
        return out;
    }
    const auto parsed = Json::parse(ns::trim(raw));
    if (!parsed || !parsed->isObject()) {
        std::string detail = ns::compact(ns::trim(err.empty() ? raw : err));
        out.api.error = detail.empty() ? "ws status 输出看不懂" : ns::head(detail, 160);
        return out;
    }
    if (!envelopeOk(*parsed)) {
        out.api.error = "连不上正在运行的 Win顺（ws status）";
        return out;
    }
    const std::string version = ns::trim(textOf((*parsed)["version"]));
    const Json& content = (*parsed)["content_index"];
    out.api.ok = true;
    out.api.detail = version.empty() ? "Win顺" : "v" + version;
    if (!content["enabled"].toBool(false)) {
        out.api.detail += " · 内容索引未开启（Win顺 设置 › 搜索范围 › 文件内容）";
    } else {
        out.api.detail += " · 内容索引 " + std::to_string(content["files"].toInt(0)) + " 个文件";
    }
    return out;
}

ns::Outcome search(const Json& settings, const std::string& keyword, int limit, int timeoutMs)
{
    ns::Outcome out;
    out.source = ns::CONTENT;
    const auto started = std::chrono::steady_clock::now();
    auto finish = [&out, &started] {
        out.ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started)
                     .count();
        return out;
    };

    const std::wstring exe = locate(settings);
    if (exe.empty()) {
        const std::string configured = ns::trim(ns::settingText(settings, "contentCli"));
        out.fail = {"找不到 Win顺 的 ws.exe",
                    configured.empty() ? "在 Win顺 安装目录的 bin\\ws.exe，或在插件设置里手动填它的路径"
                                       : "设置里的 ws.exe 路径不存在：" + ns::head(configured, 100)};
        return finish();
    }

    std::vector<std::wstring> args = {L"grep", L"--json", L"-n", std::to_wstring(std::max(1, limit)), L"--",
                                      winshun::wide(keyword)};
    std::string raw, err, why;
    DWORD code = 0;
    const bool finished = ns::runCapture(exe, args, timeoutMs, raw, err, code, why);
    if (!finished) {
        if (why == "timeout") {
            out.fail = {"Win顺 内容搜索没有在 " + std::to_string(timeoutMs) + " ms 内返回",
                        "Win顺 可能正在建立内容索引；也可以在插件设置里关掉 文件内容 单独搜别处"};
        } else {
            out.fail = {"起不了 Win顺 的 ws.exe", "检查插件设置里的 ws.exe 路径"};
        }
        return finish();
    }

    const std::string text = ns::trim(raw);
    const auto parsed = Json::parse(text);
    if (!parsed || !parsed->isArray()) {
        std::string detail = ns::compact(ns::trim(err.empty() ? text : err));
        if (detail.find("索引") != std::string::npos) {
            out.fail = {"Win顺 的内容索引没有开启",
                        "在 Win顺 设置 › 搜索范围 › 文件内容 里打开开关并添加本地内容搜索范围"};
        } else {
            out.fail = {"Win顺 内容搜索失败", detail.empty() ? "退出码 " + std::to_string(code) : ns::head(detail, 220)};
        }
        return finish();
    }

    out.ok = true;
    out.backend = "cli";
    for (const Json& item : parsed->toArray()) {
        if (static_cast<int>(out.hits.size()) >= limit)
            break;
        const std::string path = ns::trim(textOf(item["path"]));
        if (path.empty())
            continue;
        const std::string snippet = ns::trim(textOf(item["snippet"]));
        const std::string file = fileNameOf(path);
        std::string title = file;
        const std::size_t dot = title.find_last_of('.');
        if (dot != std::string::npos && dot > 0)
            title.resize(dot);

        const std::string place = placeOf(item["location"]);
        const std::string folder = parentOf(path);
        ns::Hit hit;
        hit.source = ns::CONTENT;
        hit.id = path;
        hit.title = ns::head(ns::compact(title), 140);
        hit.doc = file;
        hit.where = folder + (place.empty() ? std::string() : " · " + place);
        hit.path = path;
        hit.updated = localStamp(textOf(item["modified"]));
        hit.sortKey = hit.updated;
        std::string content;
        if (isTextFile(path)) {
            if (const auto disk = ns::readTextFile(winshun::wide(path)); disk) {
                const std::size_t size = disk->size();
                if (size <= 2u * 1024u * 1024u)
                    content = ns::trim(*disk);
            }
        }
        if (content.empty())
            content = snippet;
        hit.text = content.empty() ? hit.title : content;
        hit.detail = (place.empty() ? std::string() : "[" + place + "]\n") + ns::head(hit.text, 4000);
        hit.extra = ns::head(ns::compact(snippet), 300);
        hit.ref = path;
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
    return finish();
}

} // namespace fc
