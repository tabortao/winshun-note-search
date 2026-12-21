#include "arcmd.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using winshun::Json;

namespace ac {
namespace {

struct Cli {
    enum class Mode { None, Exe, Cmd };
    Mode mode = Mode::None;
    std::string exe;
    std::wstring shim;
    std::string display;

    bool ok() const { return mode != Mode::None; }
};

constexpr auto PROBE_TIMEOUT = 8000;

struct Space {
    std::string name;
    std::string root;
};

// `arcmd spaces -json` is another process start for a list that only changes
// when the user adds a Space, so the answer is kept for two minutes.
struct SpaceCache {
    std::mutex mutex;
    std::string key;
    std::vector<Space> spaces;
    std::chrono::steady_clock::time_point at{};
};

SpaceCache& spaceCache()
{
    static SpaceCache value;
    return value;
}

constexpr auto SPACES_TTL = std::chrono::seconds(120);

bool endsWith(const std::wstring& text, const wchar_t* tail)
{
    const std::size_t n = std::wcslen(tail);
    return text.size() >= n && text.compare(text.size() - n, n, tail) == 0;
}

Cli classify(const std::wstring& path)
{
    Cli cli;
    cli.mode = Cli::Mode::Exe;
    cli.exe = winshun::utf8(path);
    if (endsWith(path, L".cmd") || endsWith(path, L".bat")) {
        cli.mode = Cli::Mode::Cmd;
        std::wstring shell = ns::envDir(L"ComSpec");
        if (shell.empty())
            shell = L"C:\\Windows\\System32\\cmd.exe";
        cli.exe = winshun::utf8(shell);
        cli.shim = path;
    }
    cli.display = winshun::utf8(path);
    return cli;
}

Cli locate(const Json& settings)
{
    const std::string configured = ns::trim(ns::settingText(settings, "arcmdCli"));
    if (!configured.empty()) {
        const std::wstring path = winshun::wide(configured);
        if (ns::isFile(path))
            return classify(path);
        return {};
    }
    const std::wstring local = ns::localAppData();
    const std::wstring programFiles = ns::envDir(L"PROGRAMFILES");
    auto fixedOnly = [](const std::wstring& found) {
        return !found.empty() && ns::onFixedDrive(found) ? found : std::wstring();
    };
    for (const std::wstring& dir : {local + L"\\Programs\\ArcMD", local + L"\\ArcMD", programFiles + L"\\ArcMD"}) {
        if (const std::wstring found = fixedOnly(ns::findIn(dir, {L"ArcMD.exe", L"arcmd.exe"})); !found.empty())
            return classify(found);
    }
    if (const std::wstring found = fixedOnly(ns::findOnPath({L"ArcMD.exe", L"arcmd.exe"})); !found.empty())
        return classify(found);
    if (const std::wstring shim = fixedOnly(ns::findIn(local + L"\\ArcMD\\bin", {L"arcmd.cmd"})); !shim.empty())
        return classify(shim);
    if (const std::wstring shim = fixedOnly(ns::findOnPath({L"arcmd.cmd", L"arcmd.bat"})); !shim.empty())
        return classify(shim);
    return {};
}

bool run(const Cli& cli, std::vector<std::wstring> args, int timeoutMs, std::string& raw, std::string& err,
         DWORD& code, std::string& why)
{
    std::vector<std::wstring> full;
    if (cli.mode == Cli::Mode::Cmd) {
        full.push_back(L"/c");
        full.push_back(cli.shim);
    }
    full.insert(full.end(), args.begin(), args.end());
    return ns::runCapture(winshun::wide(cli.exe), full, timeoutMs, raw, err, code, why);
}

std::string textOf(const Json& value)
{
    return value.isString() ? value.toString() : std::string();
}

std::string messageOf(const Json& answer)
{
    std::string message = ns::trim(textOf(answer["message"]));
    if (message.empty())
        message = ns::trim(textOf(answer["error"]["message"]));
    if (message.empty())
        message = ns::trim(textOf(answer["error"]));
    return ns::head(ns::compact(message), 200);
}

bool envelopeOk(const Json& answer)
{
    return answer.isObject() && answer["ok"].toBool(false);
}

std::string stemOf(const std::string& path)
{
    std::string name = path;
    const std::size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos)
        name = name.substr(slash + 1);
    if (name.size() > 3 && name.compare(name.size() - 3, 3, ".md") == 0)
        name.resize(name.size() - 3);
    return name;
}

std::wstring diskPath(const std::string& root, const std::string& relative)
{
    std::wstring path = winshun::wide(root);
    if (!path.empty() && path.back() != L'\\' && path.back() != L'/')
        path.push_back(L'\\');
    std::wstring tail = winshun::wide(relative);
    for (wchar_t& ch : tail) {
        if (ch == L'/')
            ch = L'\\';
    }
    return path + tail;
}

std::string mtimeOf(const std::wstring& path)
{
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!::GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
        return {};
    ULARGE_INTEGER stamp{};
    stamp.LowPart = data.ftLastWriteTime.dwLowDateTime;
    stamp.HighPart = data.ftLastWriteTime.dwHighDateTime;
    return ns::fileTimeLocal(static_cast<long long>(stamp.QuadPart));
}

struct Passage {
    std::string path;
    std::string title;
    std::string snippet;
};

bool parseHeader(const std::string& line, std::string& path, std::string& title)
{
    if (line.size() < 4 || line[0] != '[')
        return false;
    const std::size_t close = line.find("] ");
    if (close == std::string::npos)
        return false;
    bool digits = close > 1;
    for (std::size_t i = 1; i < close; ++i) {
        if (line[i] < '0' || line[i] > '9') {
            digits = false;
            break;
        }
    }
    if (!digits)
        return false;
    std::string rest = line.substr(close + 2);
    const std::size_t open = rest.rfind(" (");
    if (open != std::string::npos && !rest.empty() && rest.back() == ')') {
        path = rest.substr(0, open);
        std::string meta = rest.substr(open + 2, rest.size() - open - 3);
        const std::size_t lineAt = meta.rfind(", L");
        if (lineAt != std::string::npos)
            meta.resize(lineAt);
        title = ns::trim(meta);
    } else {
        path = rest;
        title.clear();
    }
    path = ns::trim(path);
    return !path.empty();
}

std::vector<Passage> parseOutput(const std::string& output)
{
    std::vector<Passage> out;
    std::size_t at = 0;
    while (at < output.size()) {
        std::size_t end = output.find('\n', at);
        if (end == std::string::npos)
            end = output.size();
        std::string line = output.substr(at, end - at);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        at = end + 1;
        std::string path, title;
        if (!parseHeader(line, path, title))
            continue;
        Passage passage;
        passage.path = path;
        passage.title = title;
        // Passage lines look like "     3→the text"; keep everything after →.
        while (at < output.size()) {
            std::size_t next = output.find('\n', at);
            if (next == std::string::npos)
                next = output.size();
            std::string body = output.substr(at, next - at);
            if (!body.empty() && body.back() == '\r')
                body.pop_back();
            if (parseHeader(body, path, title))
                break;
            at = next + 1;
            const std::string arrow = "\xE2\x86\x92"; // →
            const std::size_t pos = body.find(arrow);
            if (pos != std::string::npos) {
                if (!passage.snippet.empty())
                    passage.snippet += "\n";
                passage.snippet += ns::trim(body.substr(pos + arrow.size()));
            } else if (!ns::trim(body).empty()) {
                if (!passage.snippet.empty())
                    passage.snippet += "\n";
                passage.snippet += ns::trim(body);
            }
        }
        out.push_back(std::move(passage));
    }
    return out;
}

} // namespace

Test test(const Json& settings)
{
    Test out;
    const Cli cli = locate(settings);
    if (!cli.ok()) {
        out.api.error = "找不到 ArcMD 命令行（%LOCALAPPDATA%\\Programs\\ArcMD 或 PATH）";
        return out;
    }
    std::vector<std::wstring> args = {L"status", L"-json"};
    std::string raw, err;
    DWORD code = 0;
    std::string why;
    const auto t0 = std::chrono::steady_clock::now();
    const bool finished = run(cli, args, PROBE_TIMEOUT, raw, err, code, why);
    out.api.ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    if (!finished) {
        out.api.error = why == "timeout" ? "8 秒没有返回" : why;
        return out;
    }
    const auto parsed = Json::parse(ns::trim(raw));
    if (!parsed || !parsed->isObject()) {
        out.api.error = code != 0 ? ns::head(ns::compact(ns::trim(err.empty() ? raw : err)), 160) : "输出看不懂";
        return out;
    }
    if (!envelopeOk(*parsed)) {
        std::string message = messageOf(*parsed);
        out.api.error = message.empty() ? "arcmd status 失败" : message;
        return out;
    }
    const Json& result = (*parsed)["result"];
    const std::string version = ns::trim(textOf(result["version"]));
    const int spaces = static_cast<int>(result["spaceCount"].toInt(0));
    out.api.ok = true;
    out.api.detail = version.empty() ? "ArcMD" : "v" + version;
    out.api.detail += " · " + std::to_string(spaces) + " 个空间";
    return out;
}

struct SpaceResult {
    bool ok = true;
    ns::Failure fail;
    std::vector<ns::Hit> hits;
};

// One Space, one `arcmd` process. Spaces run side by side: with three Spaces
// the wait is one CLI start instead of three.
void searchSpace(const Cli& cli, const Space& space, const std::string& keyword, int limit, int budget,
                 int spaceCount, SpaceResult& out)
{
    std::vector<std::wstring> args;
    args.push_back(winshun::wide("space=" + space.name));
    args.push_back(L"search");
    args.push_back(winshun::wide("query=" + keyword));
    args.push_back(winshun::wide("limit=" + std::to_string(std::max(1, limit))));
    args.push_back(L"-json");
    std::string raw, err, why;
    DWORD code = 0;
    if (!run(cli, args, budget, raw, err, code, why)) {
        out.ok = false;
        out.fail = why == "timeout"
            ? ns::Failure{"ArcMD 没有按时返回",
                          "arcmd status 看看 ArcMD 是否在正常运行；也可以在插件设置里关掉 ArcMD 单独搜别处"}
            : ns::Failure{"起不了 ArcMD 命令行", "检查插件设置里的 ArcMD 命令行路径"};
        return;
    }
    const auto parsed = Json::parse(ns::trim(raw));
    if (!parsed || !parsed->isObject() || !envelopeOk(*parsed)) {
        std::string detail = parsed ? messageOf(*parsed) : ns::compact(ns::trim(err.empty() ? raw : err));
        if (detail.empty())
            detail = "退出码 " + std::to_string(code);
        out.ok = false;
        out.fail = {"ArcMD 搜索失败", ns::head(detail, 220)};
        return;
    }
    const std::string output = textOf((*parsed)["result"]["output"]);
    const std::string spaceLabel = ns::trim(textOf((*parsed)["result"]["space"]));
    const std::string where = spaceLabel.empty() ? space.name : spaceLabel;
    std::vector<std::string> seen;
    for (const Passage& passage : parseOutput(output)) {
        if (std::find(seen.begin(), seen.end(), passage.path) != seen.end())
            continue;
        seen.push_back(passage.path);
        if (static_cast<int>(out.hits.size()) >= limit * std::max(1, spaceCount))
            break;
        ns::Hit hit;
        hit.source = ns::ARCMD;
        hit.id = where + "/" + passage.path;
        std::string title = ns::compact(passage.title);
        if (title.empty())
            title = stemOf(passage.path);
        hit.title = ns::head(title, 140);
        hit.doc = hit.title;
        hit.where = where;
        hit.path = passage.path;
        const std::wstring file = diskPath(space.root, passage.path);
        hit.updated = mtimeOf(file);
        hit.sortKey = hit.updated;
        std::string content;
        if (!space.root.empty()) {
            if (const auto text = ns::readTextFile(file); text)
                content = ns::trim(*text);
        }
        if (content.empty())
            content = ns::trim(passage.snippet);
        hit.text = content.empty() ? hit.title : content;
        hit.detail = ns::head(hit.text, 4000);
        hit.extra = ns::head(ns::compact(passage.snippet), 300);
        hit.ref = "[[" + title + "]]";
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
}

ns::Outcome search(const Json& settings, const std::string& keyword, int limit, int timeoutMs)
{
    ns::Outcome out;
    out.source = ns::ARCMD;
    const auto started = std::chrono::steady_clock::now();
    const auto deadline = started + std::chrono::milliseconds(timeoutMs);
    auto finish = [&out, &started] {
        out.ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started)
                     .count();
        return out;
    };
    auto remaining = [&deadline]() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now())
            .count();
    };

    const Cli cli = locate(settings);
    if (!cli.ok()) {
        const std::string configured = ns::trim(ns::settingText(settings, "arcmdCli"));
        out.fail = {"找不到 ArcMD 命令行",
                    configured.empty() ? "装好 ArcMD 后重试，或在插件设置里填 ArcMD.exe 的路径"
                                       : "设置里的 ArcMD 命令行不存在：" + ns::head(configured, 100)};
        return finish();
    }

    // Spaces tell us which Space(s) to search and where their files live.
    const std::string cacheKey = cli.exe + "|" + winshun::utf8(cli.shim);
    std::vector<Space> spaces;
    {
        auto& store = spaceCache();
        {
            std::lock_guard<std::mutex> lock(store.mutex);
            const auto now = std::chrono::steady_clock::now();
            if (store.key == cacheKey && now - store.at < SPACES_TTL)
                spaces = store.spaces;
        }
        if (spaces.empty()) {
            std::string raw, err, why;
            DWORD code = 0;
            const int budget = static_cast<int>(std::max<long long>(200, remaining()));
            const bool finished = run(cli, {L"spaces", L"-json"}, budget, raw, err, code, why);
            if (!finished) {
                if (why == "timeout") {
                    out.fail = {"ArcMD 没有在 " + std::to_string(timeoutMs) + " ms 内返回",
                                "arcmd status 看看 ArcMD 是否在正常运行；也可以在插件设置里关掉 ArcMD 单独搜别处"};
                } else {
                    out.fail = {"起不了 ArcMD 命令行", "检查插件设置里的 ArcMD 命令行路径"};
                }
                return finish();
            }
            const auto parsed = Json::parse(ns::trim(raw));
            if (!parsed || !parsed->isObject() || !envelopeOk(*parsed)) {
                std::string detail = parsed ? messageOf(*parsed) : ns::compact(ns::trim(err.empty() ? raw : err));
                if (detail.empty())
                    detail = "退出码 " + std::to_string(code);
                out.fail = {"ArcMD 空间列表读不出来", ns::head(detail, 220)};
                return finish();
            }
            for (const Json& item : (*parsed)["result"]["spaces"].toArray()) {
                const std::string name = ns::trim(textOf(item["name"]));
                if (name.empty())
                    continue;
                spaces.push_back({name, ns::trim(textOf(item["root"]))});
            }
            if (!spaces.empty()) {
                std::lock_guard<std::mutex> lock(store.mutex);
                store.key = cacheKey;
                store.spaces = spaces;
                store.at = std::chrono::steady_clock::now();
            }
        }
    }

    const std::string wanted = ns::trim(ns::settingText(settings, "arcmdSpace"));
    if (!wanted.empty()) {
        std::vector<Space> picked;
        for (const Space& space : spaces) {
            if (space.name == wanted)
                picked.push_back(space);
        }
        if (picked.empty()) {
            out.fail = {"ArcMD 里没有「" + ns::head(wanted, 60) + "」这个空间",
                        "在插件设置里改 ArcMD 空间名，或留空搜全部空间"};
            return finish();
        }
        spaces = std::move(picked);
    }

    out.ok = true;
    out.backend = "cli";
    if (spaces.empty())
        return finish();

    const int budget = static_cast<int>(std::max<long long>(200, remaining()));
    const int spaceCount = static_cast<int>(spaces.size());
    std::vector<SpaceResult> results(spaces.size());
    std::vector<std::thread> workers;
    for (std::size_t i = 0; i < spaces.size(); ++i)
        workers.emplace_back([&cli, &spaces, &keyword, limit, budget, spaceCount, &results, i] {
            searchSpace(cli, spaces[i], keyword, limit, budget, spaceCount, results[i]);
        });
    for (std::thread& worker : workers) {
        if (worker.joinable())
            worker.join();
    }
    for (const SpaceResult& result : results) {
        if (result.ok)
            continue;
        out.ok = false;
        out.hits.clear();
        out.fail = result.fail;
        if (out.fail.title.find("没有按时返回") != std::string::npos)
            out.fail.title = "ArcMD 没有在 " + std::to_string(timeoutMs) + " ms 内返回";
        return finish();
    }
    for (SpaceResult& result : results) {
        for (ns::Hit& hit : result.hits)
            out.hits.push_back(std::move(hit));
    }
    return finish();
}

std::string cliDisplay(const Json& settings)
{
    const Cli cli = locate(settings);
    return cli.ok() ? cli.display : std::string();
}

bool openNote(const Json& settings, const std::string& space, const std::string& path, std::string& why)
{
    const Cli cli = locate(settings);
    if (!cli.ok()) {
        why = "找不到 ArcMD 命令行";
        return false;
    }
    std::vector<std::wstring> args;
    if (!space.empty())
        args.push_back(winshun::wide("space=" + space));
    args.push_back(L"open");
    args.push_back(winshun::wide("file=" + path));
    std::string raw, err;
    DWORD code = 0;
    const bool finished = run(cli, args, 4000, raw, err, code, why);
    if (!finished)
        return false;
    if (code != 0) {
        const std::string detail = ns::compact(ns::trim(err.empty() ? raw : err));
        why = detail.empty() ? "arcmd open 退出码 " + std::to_string(code) : ns::head(detail, 160);
        return false;
    }
    return true;
}

} // namespace ac
