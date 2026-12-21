// 笔记搜索 —— Win顺 插件（C++，常驻）。
//
// 输入 `bjss 关键词`（或 `biji`、`notes`）同时搜思源笔记、Obsidian、Dinox、
// ArcMD、Win顺 文件内容和 Memos，结果合并成一个列表，按来源分组：Enter 在
// 对应软件里打开，Ctrl+Enter 复制正文，Shift+Enter 复制引用链接。
//
// `bjss` 是「笔记搜索」的拼音首字母；`biji` 和 `notes` 是另外两个写法。原来的
// `note` / `笔记` 已经被别的插件占了（Obsidian 快速笔记），所以没有用。
//
// The process speaks the Win顺 resident protocol (JSON-RPC 2.0, one line per
// message, UTF-8) on stdin/stdout; winshun.h wraps that. Diagnostics go to
// stderr, which Win顺 writes to plugins.log.

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "common.h"
#include "arcmd.h"
#include "content.h"
#include "dinox.h"
#include "memos.h"
#include "merge.h"
#include "obsidian.h"
#include "settings.h"
#include "siyuan.h"
#include "version.h"
#include "winshun.h"

namespace {

const char* VERSION = NS_VERSION;
const char* ICON = "ph:books";
const char* WARN = "ph:warning";
const char* GEAR = "ph:gear";

// The six sources in the order the merged list shows them.
struct SourceDef {
    const char* key;
    const char* label;
    const char* onKey;
};

const SourceDef kSources[] = {
    {ns::SIYUAN, "思源", "siyuanOn"},
    {ns::OBSIDIAN, "Obsidian", "obsidianOn"},
    {ns::DINOX, "Dinox", "dinoxOn"},
    {ns::ARCMD, "ArcMD", "arcmdOn"},
    {ns::CONTENT, "文件内容", "contentOn"},
    {ns::MEMOS, "Memos", "memosOn"},
};

const SourceDef& defOf(const std::string& key)
{
    for (const SourceDef& def : kSources) {
        if (key == def.key)
            return def;
    }
    return kSources[0];
}

std::string sourceTag(const std::string& source)
{
    return std::string("[") + defOf(source).label + "] ";
}

std::vector<winshun::Action> actions()
{
    return {
        {"open", "打开笔记", "Enter"},
        {"copy", "复制正文", "Ctrl+Enter"},
        {"copyref", "复制引用链接", "Shift+Enter"},
        {"settings", "设置"}, // no key: right-click menu only
    };
}

winshun::Item hint(const std::string& title, const std::string& subtitle = {})
{
    return winshun::Item("hint", title, subtitle).withIcon(ICON).invalid();
}

// A row that takes the user's next step: opening this plugin's settings window.
winshun::Item settingsRow(const std::string& subtitle = {})
{
    return winshun::Item("setup", "笔记搜索 · 设置",
                         subtitle.empty() ? "六个来源的开关、地址、条数、测试连接" : subtitle)
        .withIcon(GEAR)
        .withPreview("Enter 打开设置窗口；也可以在任意一行上右键 › 设置")
        .withActions({{"settings", "设置", "Enter"}})
        .withData(winshun::Json(winshun::Json::Object {{"kind", "settings"}}));
}

// The trigger word is not part of the query: `bjss 项目管理`, `bjss项目管理`,
// `bjss:项目管理` -> "项目管理". Same for biji / notes.
std::string keywordOf(const winshun::Query& q)
{
    std::string text = winshun::trim(q.text);
    if (q.trigger != "regex")
        return text;
    for (const std::string* body : {&q.raw, &q.text}) {
        std::string value = winshun::trim(*body);
        if (value.size() < 2)
            continue;
        std::string head = value.substr(0, std::min<std::size_t>(5, value.size()));
        for (char& ch : head)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        std::size_t lead = 0;
        if (head.compare(0, 5, "notes") == 0)
            lead = 5;
        else if (head.compare(0, 4, "biji") == 0)
            lead = 4;
        else if (head.compare(0, 4, "bjss") == 0)
            lead = 4;
        if (lead == 0)
            continue;
        std::string rest = value.substr(lead);
        for (;;) {
            if (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t' || rest.front() == ':'))
                rest.erase(0, 1);
            else if (rest.size() >= 3 && static_cast<unsigned char>(rest[0]) == 0xEF
                && static_cast<unsigned char>(rest[1]) == 0xBC
                && static_cast<unsigned char>(rest[2]) == 0x9A) // full-width colon
                rest.erase(0, 3);
            else
                break;
        }
        return winshun::trim(rest);
    }
    return text;
}

int maxResultsOf(const winshun::Json& settings, int hostLimit)
{
    int wanted = ns::settingInt(settings, "maxResults", 20);
    wanted = std::max(6, std::min(60, wanted));
    if (hostLimit <= 0)
        hostLimit = 200;
    return std::max(1, std::min(wanted, hostLimit));
}

// Each source gets about a sixth of the rows, so one chatty source cannot push
// the other five out of the list.
int perSourceLimit(int maxResults)
{
    return std::max(3, (maxResults + 5) / 6);
}

int timeoutOf(const winshun::Json& settings)
{
    return std::max(500, std::min(10000, ns::settingInt(settings, "sourceTimeoutMs", 2500)));
}

std::string previewOf(const ns::Hit& hit)
{
    std::string preview;
    if (!hit.extra.empty())
        preview = hit.extra + "\n\n";
    const std::string backend = hit.backend != "api" ? "命令行" : (hit.source == ns::SIYUAN ? "内核 API" : "API");
    preview += "来源：" + std::string(defOf(hit.source).label) + "（" + backend + "）";
    if (!hit.doc.empty())
        preview += "\n文档：" + hit.doc;
    if (!hit.path.empty() && hit.path != hit.doc)
        preview += "\n位置：" + hit.path;
    if (!hit.updated.empty())
        preview += "\n更新：" + hit.updated;
    return preview;
}

std::string urlEscape(const std::string& text)
{
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (const char ch : text) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'
            || c == '.' || c == '~') {
            out.push_back(ch);
        } else if (c == '/') {
            out.push_back('/');
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0x0F]);
        }
    }
    return out;
}

std::string lower(std::string text)
{
    for (char& ch : text)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return text;
}

class NoteSearch final : public winshun::Plugin {
public:
    NoteSearch() : m_panel(*this) {}

protected:
    winshun::Items query(const winshun::Query& q) override
    {
        m_lastQuery = q.queryId;
        const winshun::Json& settings = this->settings();
        const std::string keyword = keywordOf(q);
        if (keyword.empty())
            return {hint("搜索六处笔记：先打关键词", "例如 bjss 项目管理、biji 周报、notes学习")};

        const int maxResults = maxResultsOf(settings, q.limit);
        const int perSource = perSourceLimit(maxResults);
        const int timeoutMs = timeoutOf(settings);

        const bool details = capabilities()["details"].toBool();
        auto rowsOf = [&details](const std::vector<ns::Hit>& hits) {
            winshun::Items rows;
            for (const ns::Hit& hit : hits) {
                winshun::Item item(hit.source + ":" + hit.id, sourceTag(hit.source) + hit.title, hit.subtitle);
                item.withIcon(ICON)
                    .withCopy(hit.text.empty() ? hit.title : hit.text)
                    .withPreview(previewOf(hit))
                    .withData(winshun::Json(winshun::Json::Object {
                        {"source", hit.source},
                        {"id", hit.id},
                        {"title", hit.title},
                        {"text", hit.text},
                        {"ref", hit.ref},
                        {"doc", hit.doc},
                        {"where", hit.where},
                        {"path", hit.path},
                        {"updated", hit.updated},
                        {"backend", hit.backend},
                        {"detail", hit.detail},
                    }))
                    .withActions(actions());
                if (details)
                    item.withDetails();
                rows.push_back(std::move(item));
            }
            return rows;
        };

        std::array<ns::Outcome, 6> outcomes;
        std::array<bool, 6> finished{};
        std::mutex finishedMutex;
        int finishedCount = 0;
        int started = 0;
        std::vector<std::thread> workers;
        for (std::size_t i = 0; i < std::size(kSources); ++i) {
            ns::Outcome& outcome = outcomes[i];
            const SourceDef& def = kSources[i];
            outcome.source = def.key;
            outcome.enabled = ns::settingBool(settings, def.onKey, true);
            if (!outcome.enabled)
                continue;
            ++started;
            // One thread per source: the total time is the slowest source, not
            // the sum of the six.
            workers.emplace_back([&, i, def] {
                switch (def.key[0]) {
                case 's': outcome = sy::search(settings, keyword, perSource, timeoutMs); break;
                case 'o': outcome = ob::search(settings, keyword, perSource, timeoutMs); break;
                case 'd': outcome = dx::search(settings, keyword, perSource, timeoutMs); break;
                case 'a': outcome = ac::search(settings, keyword, perSource, timeoutMs); break;
                case 'c': outcome = fc::search(settings, keyword, perSource, timeoutMs); break;
                default: outcome = mm::search(settings, keyword, perSource, timeoutMs); break;
                }
                outcome.enabled = true;
                std::lock_guard<std::mutex> lock(finishedMutex);
                finished[i] = true;
                ++finishedCount;
            });
        }

        // Rows for the sources that answered so far: the fast ones (kernel API,
        // local index) show up in well under a second instead of waiting for the
        // slowest CLI. replace=true keeps the list from growing duplicates.
        auto pushPartial = [&] {
            std::vector<ns::Outcome> ready;
            {
                std::lock_guard<std::mutex> lock(finishedMutex);
                for (std::size_t i = 0; i < std::size(outcomes); ++i) {
                    if (finished[i])
                        ready.push_back(outcomes[i]);
                }
            }
            if (ready.empty())
                return;
            const std::vector<ns::Hit> hits = ns::merge(ready, maxResults);
            if (hits.empty())
                return;
            winshun::Items rows = rowsOf(hits);
            rows.push_back(settingsRow(""));
            partial(m_lastQuery, rows, true);
        };

        int seen = 0;
        for (;;) {
            int now = 0;
            {
                std::lock_guard<std::mutex> lock(finishedMutex);
                now = finishedCount;
            }
            if (now != seen) {
                seen = now;
                pushPartial();
            }
            if (now >= started)
                break;
            ::Sleep(8);
        }
        for (std::thread& worker : workers) {
            if (worker.joinable())
                worker.join();
        }

        std::string timing;
        for (const ns::Outcome& outcome : outcomes) {
            if (!outcome.enabled)
                continue;
            timing += (timing.empty() ? "" : " · ") + std::string(defOf(outcome.source).label) + " "
                + (outcome.ok ? std::to_string(static_cast<long long>(outcome.hits.size())) + " 条"
                              : std::string("失败"))
                + " " + std::to_string(outcome.ms) + " ms";
        }
        winshun::debug("note-search: " + keyword + " → " + timing);

        std::vector<ns::Outcome> list(outcomes.begin(), outcomes.end());
        const std::vector<ns::Hit> hits = ns::merge(list, maxResults);

        winshun::Items items = rowsOf(hits);

        // The list ends with what is missing, never with invented rows.
        bool anyFailed = false;
        bool anyDisabled = false;
        for (const ns::Outcome& outcome : outcomes) {
            const std::string label = defOf(outcome.source).label;
            if (!outcome.enabled) {
                anyDisabled = true;
                items.push_back(winshun::Item(outcome.source + ":off", "已关闭 " + label + " 这一源",
                                              "设置 › 插件 › 笔记搜索 里可以重新打开")
                                    .withIcon(WARN)
                                    .invalid());
                continue;
            }
            if (outcome.ok)
                continue;
            anyFailed = true;
            items.push_back(winshun::Item(outcome.source + ":fail", label + " 这次没搜成：" + outcome.fail.title,
                                          outcome.fail.next)
                                .withIcon(WARN)
                                .withPreview("耗时 " + std::to_string(outcome.ms) + " ms；其余来源照常显示")
                                .invalid());
        }

        if (hits.empty()) {
            if (!anyFailed)
                items.push_back(hint("「" + keyword + "」六处都没有找到", "换个词再试，或者先在对应的软件里确认这条笔记存在"));
        }
        items.push_back(settingsRow(anyFailed || anyDisabled ? "修好来源、打开关掉的来源、改条数和超时" : ""));
        return items;
    }

    // The same 20 seconds of cache for identical words.
    winshun::Json queryResult(const winshun::Query& q) override
    {
        return winshun::Json(winshun::Json::Object {
            {"items", winshun::itemsJson(query(q))},
            {"cache", 20},
        });
    }

    winshun::Effects action(const winshun::ActionRequest& request) override
    {
        const winshun::Json& item = request.item;
        const winshun::Json& data = item["data"];
        const std::string source = data["source"].toString();
        const std::string id = data["id"].isString() ? data["id"].toString() : item["id"].toString();
        const std::string title = data["title"].toString();
        std::string body = data["text"].toString();
        if (body.empty())
            body = item["copy"].toString();
        if (body.empty())
            body = title;

        const std::string verb = lower(request.action.empty() ? "default" : request.action);

        // The 设置 row and the right-click menu entry on any result.
        if (verb == "settings" || data["kind"].toString() == "settings") {
            openSettings();
            return {winshun::effect::notify("已打开笔记搜索设置"), winshun::effect::hide()};
        }

        if (verb == "copy") {
            // Obsidian hides the note behind a command line: read the whole
            // note now, and fall back to the matched lines when that fails.
            if (source == ns::OBSIDIAN) {
                std::string text;
                std::string why;
                if (ob::readNote(ob::connection(settings()), data["path"].toString(), 4000, text, why))
                    body = text;
            }
            return {winshun::effect::copy(body), winshun::effect::notify("已复制正文"), winshun::effect::hide()};
        }

        if (verb == "copyref") {
            std::string reference = data["ref"].toString();
            if (reference.empty()) {
                if (source == ns::SIYUAN)
                    reference = "((" + id + "))";
                else if (source == ns::OBSIDIAN)
                    reference = ob::wikiRef(data["path"].toString());
                else if (source == ns::MEMOS)
                    reference = mm::memoUrl(mm::baseOf(settings()), id);
                else if (source == ns::ARCMD)
                    reference = "[[" + title + "]]";
                else if (source == ns::CONTENT)
                    reference = data["path"].toString();
                else
                    reference = "dinoxapp://note/details/" + id;
            }
            return {winshun::effect::copy(reference),
                    winshun::effect::notify(source == ns::SIYUAN ? "已复制块引用，粘进思源即可" : "已复制引用链接"),
                    winshun::effect::hide()};
        }

        if (id.empty())
            return {winshun::effect::notify("这一行没有 ID，打不开"), winshun::effect::hide()};

        if (source == ns::SIYUAN) {
            // siyuan:// is the link protocol SiYuan registers; ShellExecute hands
            // it to the running SiYuan and jumps to that block.
            return {winshun::effect::openUrl("siyuan://blocks/" + id), winshun::effect::hide()};
        }

        if (source == ns::OBSIDIAN) {
            const ob::Conn conn = ob::connection(settings());
            std::string why;
            if (ob::openNote(conn, data["path"].toString(), why))
                return {winshun::effect::hide()};
            const std::string vault = conn.vaultName.empty() ? std::string() : conn.vaultName;
            return {winshun::effect::openUrl("obsidian://open?vault=" + urlEscape(vault) + "&file="
                                             + urlEscape(data["path"].toString())),
                    winshun::effect::hide()};
        }

        if (source == ns::MEMOS) {
            std::string url = data["ref"].toString();
            if (url.empty())
                url = mm::memoUrl(mm::baseOf(settings()), id);
            return {winshun::effect::openUrl(url), winshun::effect::hide()};
        }

        if (source == ns::ARCMD) {
            std::string why;
            if (ac::openNote(settings(), data["where"].toString(), data["path"].toString(), why))
                return {winshun::effect::hide()};
            return {winshun::effect::notify("打不开 ArcMD 笔记：" + why), winshun::effect::hide()};
        }

        if (source == ns::CONTENT)
            return {winshun::effect::openPath(data["path"].toString()), winshun::effect::hide()};

        // Dinox: the protocol when it is registered, else the app itself with
        // the note URL (Dinox 6 does not always register the handler), else an
        // exported Markdown file so Enter still opens something.
        const std::string url = "dinoxapp://note/details/" + id;
        if (dx::appRegistered())
            return {winshun::effect::openUrl(url), winshun::effect::hide()};
        const std::wstring exe = dx::appExe(settings());
        std::string why;
        if (!exe.empty() && dx::launchApp(exe, url, why))
            return {winshun::effect::hide()};
        std::string path;
        if (dx::exportNote(settings(), id, dx::tempFolder(), path, why))
            return {winshun::effect::openPath(path), winshun::effect::notify("没找到 Dinox.exe，打开的是导出的 Markdown"),
                    winshun::effect::hide()};
        return {winshun::effect::notify("打不开 Dinox 笔记：没找到 Dinox.exe，导出也失败（" + why + "）"),
                winshun::effect::hide()};
    }

    std::optional<winshun::Json> details(const winshun::Json& item, const std::string&) override
    {
        const winshun::Json& data = item["data"];
        const std::string source = data["source"].toString();
        const std::string body = data["detail"].isString() ? data["detail"].toString() : data["text"].toString();
        std::string text = "来源：" + std::string(defOf(source).label);
        if (!data["doc"].toString().empty())
            text += "\n文档：" + data["doc"].toString();
        if (!data["where"].toString().empty())
            text += "\n位置：" + data["where"].toString();
        if (!data["updated"].toString().empty())
            text += "\n更新：" + data["updated"].toString();
        text += "\n\n" + body;
        return winshun::Json(winshun::Json::Object {{"text", winshun::trim(text)}});
    }

    void cancel(long long queryId) override
    {
        if (m_lastQuery == queryId)
            m_lastQuery = 0;
    }

    // An address, a CLI path or a timeout changed: probe again next time.
    void settingsChanged(const winshun::Json& settings) override
    {
        sy::forget();
        ob::forget();
        dx::forget();
        m_panel.settingsChanged(settings);
    }
    // ArcMD's CLI is found on every query (no cache), so nothing to forget.

    // The card's 「设置」 button (manifest: "settingsWindow": true), and the
    // 设置 row / right-click entry.
    void showSettings() override { openSettings(); }

    // Clicks and edits in the window the host renders for us.
    void uiEvent(const winshun::Json& event) override { m_panel.event(event); }

    void shuttingDown() override { m_panel.stop(); }

    std::string name() const override { return "笔记搜索"; }

private:
    void openSettings() { m_panel.open(settings()); }

    long long m_lastQuery = 0;
    ui::Panel m_panel;
};

} // namespace

// wmain: the plugin takes no command-line arguments (everything comes from
// stdin as UTF-8 JSON), but the entry point stays wide so any future arguments
// are Unicode; paths and CLI arguments are converted with winshun::wide().
int wmain()
{
    // Deliberately not destroyed: the settings worker is detached on shutdown
    // (it can only finish after serve() declares the tool channel closed), and
    // the process exits right after serve() returns.
    auto* plugin = new NoteSearch();
    return plugin->serve();
}