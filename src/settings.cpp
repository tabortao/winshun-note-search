#include "settings.h"

#include <algorithm>
#include <string>
#include <vector>

#include "arcmd.h"
#include "content.h"
#include "dinox.h"
#include "memos.h"
#include "obsidian.h"
#include "siyuan.h"
#include "version.h"

using winshun::Json;

namespace ui {
namespace {

const char* K_SIYUAN_ON = "siyuanOn";
const char* K_SIYUAN_URL = "siyuanUrl";
const char* K_SIYUAN_TOKEN = "siyuanToken";
const char* K_SIYUAN_WORKSPACE = "siyuanWorkspace";
const char* K_SIYUAN_CLI = "siyuanCli";
const char* K_OBSIDIAN_ON = "obsidianOn";
const char* K_OBSIDIAN_VAULT = "obsidianVault";
const char* K_OBSIDIAN_CLI = "obsidianCli";
const char* K_OBSIDIAN_OUTPUT = "obsidianOutput";
const char* K_DINOX_ON = "dinoxOn";
const char* K_DINOX_APP = "dinoxApp";
const char* K_DINOX_CLI = "dinoxCli";
const char* K_DINOX_NODE = "dinoxNode";
const char* K_ARCMD_ON = "arcmdOn";
const char* K_ARCMD_CLI = "arcmdCli";
const char* K_ARCMD_SPACE = "arcmdSpace";
const char* K_CONTENT_ON = "contentOn";
const char* K_CONTENT_CLI = "contentCli";
const char* K_MEMOS_ON = "memosOn";
const char* K_MEMOS_URL = "memosUrl";
const char* K_MEMOS_TOKEN = "memosToken";
const char* K_MAX_RESULTS = "maxResults";
const char* K_TIMEOUT = "sourceTimeoutMs";

// Every setting the manifest declares, and how the window treats it. Only
// these are ever sent back with updateSettings(): a `number` has to arrive as
// a number, and a `password`/`folder`/`file`/`hotkey` would be ignored.
struct Field {
    const char* key;
    enum class Kind { Text, Number, Bool, Choice } kind;
};

const Field kFields[] = {
    {K_SIYUAN_ON, Field::Kind::Bool},
    {K_SIYUAN_URL, Field::Kind::Text},
    {K_SIYUAN_TOKEN, Field::Kind::Text},
    {K_SIYUAN_WORKSPACE, Field::Kind::Text},
    {K_SIYUAN_CLI, Field::Kind::Text},
    {K_OBSIDIAN_ON, Field::Kind::Bool},
    {K_OBSIDIAN_VAULT, Field::Kind::Text},
    {K_OBSIDIAN_CLI, Field::Kind::Text},
    {K_OBSIDIAN_OUTPUT, Field::Kind::Choice},
    {K_DINOX_ON, Field::Kind::Bool},
    {K_DINOX_APP, Field::Kind::Text},
    {K_DINOX_CLI, Field::Kind::Text},
    {K_DINOX_NODE, Field::Kind::Text},
    {K_ARCMD_ON, Field::Kind::Bool},
    {K_ARCMD_CLI, Field::Kind::Text},
    {K_ARCMD_SPACE, Field::Kind::Text},
    {K_CONTENT_ON, Field::Kind::Bool},
    {K_CONTENT_CLI, Field::Kind::Text},
    {K_MEMOS_ON, Field::Kind::Bool},
    {K_MEMOS_URL, Field::Kind::Text},
    {K_MEMOS_TOKEN, Field::Kind::Text},
    {K_MAX_RESULTS, Field::Kind::Number},
    {K_TIMEOUT, Field::Kind::Number},
};

Json node(const std::string& type, Json::Object props)
{
    props["type"] = Json(type);
    return Json(std::move(props));
}

std::string textOf(const Json& values, const char* key, const std::string& fallback)
{
    const Json& value = values[key];
    if (value.isString())
        return ns::trim(value.toString());
    if (value.isNumber())
        return std::to_string(static_cast<long long>(value.toNumber()));
    return fallback;
}

long long numberOf(const Json& values, const char* key, long long fallback)
{
    const Json& value = values[key];
    if (value.isNumber())
        return static_cast<long long>(value.toNumber());
    if (value.isString()) {
        try {
            return std::stoll(ns::trim(value.toString()));
        } catch (...) {
            return fallback;
        }
    }
    return fallback;
}

bool boolOf(const Json& values, const char* key, bool fallback)
{
    const Json& value = values[key];
    if (value.isBool())
        return value.toBool();
    if (value.isString()) {
        const std::string text = ns::trim(value.toString());
        if (text == "true" || text == "1")
            return true;
        if (text == "false" || text == "0")
            return false;
    }
    return fallback;
}

long long clampNumber(const char* key, long long value)
{
    if (std::string(key) == K_MAX_RESULTS)
        return std::max(6LL, std::min(60LL, value));
    if (std::string(key) == K_TIMEOUT)
        return std::max(500LL, std::min(10000LL, value));
    return value;
}

std::string choiceValue(const Json& values, const char* key, const std::string& fallback)
{
    const std::string text = textOf(values, key, fallback);
    return (text == "auto" || text == "com" || text == "exe") ? text : "auto";
}

// The settings as they would be after the window's edits.
Json merged(const Json& settings, const Json& values)
{
    Json out = settings;
    for (const Field& field : kFields) {
        switch (field.kind) {
        case Field::Kind::Bool:
            out.set(field.key, Json(boolOf(values, field.key, ns::settingBool(settings, field.key, true))));
            break;
        case Field::Kind::Number:
            out.set(field.key, Json(clampNumber(
                                field.key, numberOf(values, field.key, ns::settingInt(settings, field.key, 20)))));
            break;
        case Field::Kind::Choice:
            out.set(field.key, Json(choiceValue(values, field.key,
                                                ns::settingText(settings, field.key))));
            break;
        case Field::Kind::Text:
            out.set(field.key, Json(textOf(values, field.key, ns::settingText(settings, field.key))));
            break;
        }
    }
    return out;
}

// What updateSettings() sends back to Win顺: only declared settings, with the
// types the host can persist.
Json writable(const Json& settings)
{
    Json out(Json::Object {});
    for (const Field& field : kFields) {
        switch (field.kind) {
        case Field::Kind::Bool:
            out.set(field.key, Json(ns::settingBool(settings, field.key, true)));
            break;
        case Field::Kind::Number:
            out.set(field.key, Json(clampNumber(field.key, ns::settingInt(settings, field.key, 20))));
            break;
        case Field::Kind::Choice:
            out.set(field.key, Json(choiceValue(settings, field.key, "auto")));
            break;
        case Field::Kind::Text:
            out.set(field.key, Json(ns::settingText(settings, field.key)));
            break;
        }
    }
    return out;
}

Json valuesOf(const Json& settings)
{
    Json out(Json::Object {});
    for (const Field& field : kFields) {
        switch (field.kind) {
        case Field::Kind::Bool:
            out.set(field.key, Json(ns::settingBool(settings, field.key, true)));
            break;
        case Field::Kind::Number:
            out.set(field.key, Json(ns::settingInt(settings, field.key, 20)));
            break;
        case Field::Kind::Choice:
            out.set(field.key, Json(choiceValue(settings, field.key, "auto")));
            break;
        case Field::Kind::Text:
            out.set(field.key, Json(ns::settingText(settings, field.key)));
            break;
        }
    }
    return out;
}

Json defaults()
{
    Json out(Json::Object {});
    for (const Field& field : kFields) {
        switch (field.kind) {
        case Field::Kind::Bool:
            out.set(field.key, Json(true));
            break;
        case Field::Kind::Number:
            out.set(field.key, Json(std::string(field.key) == K_MAX_RESULTS ? 20 : 2500));
            break;
        case Field::Kind::Choice:
            out.set(field.key, Json("auto"));
            break;
        case Field::Kind::Text:
            out.set(field.key, Json(""));
            break;
        }
    }
    return out;
}

Json::Object kvAdd(const std::string& label, const std::string& value, const char* tone)
{
    return Json::Object {
        {"label", Json(label)},
        {"value", Json(value.empty() ? std::string("—") : value)},
        {"mono", Json(true)},
        {"tone", Json(tone)},
    };
}

std::string onOff(bool on)
{
    return on ? "开" : "关";
}

Json kvItems(const Json& settings)
{
    const sy::Conn sy = sy::connection(settings);
    const ob::Conn ob = ob::connection(settings);
    const dx::Cli dx = dx::locate(settings);

    Json::Array items;
    items.push_back(Json(kvAdd("启用的来源",
                               std::string("思源 ") + onOff(ns::settingBool(settings, K_SIYUAN_ON, true))
                                   + " · Obsidian " + onOff(ns::settingBool(settings, K_OBSIDIAN_ON, true))
                                   + " · Dinox " + onOff(ns::settingBool(settings, K_DINOX_ON, true))
                                   + " · ArcMD " + onOff(ns::settingBool(settings, K_ARCMD_ON, true))
                                   + " · 文件内容 " + onOff(ns::settingBool(settings, K_CONTENT_ON, true))
                                   + " · Memos " + onOff(ns::settingBool(settings, K_MEMOS_ON, true)),
                               "default")));
    if (sy.hasBase()) {
        items.push_back(Json(kvAdd("思源内核", sy.base, "ok")));
        items.push_back(Json(kvAdd("内核来源", sy.explicitBase ? "设置里填的" : "port.json 自动探测", "muted")));
    } else {
        items.push_back(Json(kvAdd("思源内核", "没有探到（会改用 siyuan.exe）", "warn")));
    }
    items.push_back(Json(kvAdd("思源 token",
                               sy.token.empty()
                                   ? (sy.localTokenWithheld
                                          ? std::string("没有发送：地址不是本机，本机 token 不外发")
                                          : std::string("没有（API 会返回 401，远程内核请自己填 token）"))
                                   : std::string("已就绪"),
                               sy.token.empty() ? "warn" : "default")));
    items.push_back(Json(kvAdd("思源工作空间", sy.workspace, sy.workspace.empty() ? "warn" : "default")));
    items.push_back(Json(kvAdd("siyuan.exe", sy.cli, sy.cli.empty() ? "warn" : "default")));
    items.push_back(Json(kvAdd("Obsidian 命令行",
                               ob.cli.empty() ? std::string("没有找到") : ob.cli + (ob.console ? "（Console）" : "（exe，常没有输出）"),
                               ob.cli.empty() ? "warn" : "default")));
    items.push_back(Json(kvAdd("Obsidian 仓库", ob.vaultName, ob.hasVault() ? "ok" : "warn")));
    items.push_back(Json(kvAdd("Obsidian 文件夹", ob.vaultRoot, ob.vaultRoot.empty() ? "warn" : "muted")));
    items.push_back(Json(kvAdd("dino 命令行", dx.ok() ? dx.display : std::string("没有找到"),
                               dx.ok() ? "default" : "warn")));
    const std::wstring app = dx::appExe(settings);
    items.push_back(Json(kvAdd("Dinox.exe", app.empty() ? std::string("没有找到") : winshun::utf8(app),
                               app.empty() ? "warn" : "default")));
    items.push_back(Json(kvAdd("dinoxapp:// 协议", dx::appRegistered() ? "已注册" : "没注册（Enter 直接启动 Dinox.exe）",
                               dx::appRegistered() ? "ok" : "muted")));
    const std::string arcmdCli = ac::cliDisplay(settings);
    items.push_back(Json(kvAdd("ArcMD 命令行", arcmdCli.empty() ? std::string("没有找到") : arcmdCli,
                               arcmdCli.empty() ? "warn" : "default")));
    const std::string arcmdSpace = ns::trim(ns::settingText(settings, K_ARCMD_SPACE));
    items.push_back(Json(kvAdd("ArcMD 空间", arcmdSpace.empty() ? std::string("全部（留空）") : arcmdSpace,
                               "muted")));
    const std::string contentCli = fc::cliDisplay(settings);
    items.push_back(Json(kvAdd("Win顺 内容 ws.exe", contentCli.empty() ? std::string("没有找到") : contentCli,
                               contentCli.empty() ? "warn" : "default")));
    const std::string memosBase = mm::baseOf(settings);
    items.push_back(Json(kvAdd("Memos 地址", memosBase.empty() ? "没有填（关闭或不搜）" : memosBase,
                               memosBase.empty() ? "warn" : "ok")));
    items.push_back(Json(kvAdd("Memos 访问令牌", ns::settingText(settings, K_MEMOS_TOKEN).empty()
                                                     ? "没有填（接口会返回 401）"
                                                     : "已就绪",
                               ns::settingText(settings, K_MEMOS_TOKEN).empty() ? "warn" : "default")));
    return Json(std::move(items));
}

Json effectiveSummaryItems(const Json& settings)
{
    struct Entry {
        const char* label;
        const char* key;
    };
    const Entry entries[] = {
        {"思源", K_SIYUAN_ON}, {"Obsidian", K_OBSIDIAN_ON}, {"Dinox", K_DINOX_ON},
        {"ArcMD", K_ARCMD_ON}, {"文件内容", K_CONTENT_ON}, {"Memos", K_MEMOS_ON},
    };
    std::string enabled;
    std::string disabled;
    for (const Entry& entry : entries) {
        if (ns::settingBool(settings, entry.key, true))
            enabled += (enabled.empty() ? "" : "、") + std::string(entry.label);
        else
            disabled += (disabled.empty() ? "" : "、") + std::string(entry.label);
    }
    Json::Array items;
    items.push_back(Json(kvAdd("已启用来源", enabled.empty() ? "无" : enabled, enabled.empty() ? "warn" : "ok")));
    items.push_back(Json(kvAdd("已关闭来源", disabled.empty() ? "无" : disabled,
                               disabled.empty() ? "muted" : "warn")));
    items.push_back(Json(kvAdd("搜索方式", "六处并行 · 边搜边出", "muted")));
    return Json(std::move(items));
}

} // namespace

Panel::Panel(winshun::Plugin& plugin)
    : m_plugin(plugin)
{
}

Panel::~Panel()
{
    stop();
}

void Panel::open(const Json& settings)
{
    post(Json(Json::Object {{"kind", "open"}, {"settings", settings}}));
}

void Panel::event(const Json& event)
{
    post(Json(Json::Object {{"kind", "event"}, {"event", event}}));
}

void Panel::settingsChanged(const Json& settings)
{
    m_settings = settings;
    if (!m_values.isObject())
        m_values = valuesOf(settings);
}

void Panel::stop()
{
    m_cancel.store(true);
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_stopped = true;
        m_queue.clear();
    }
    m_cv.notify_all();
    if (m_thread.joinable())
        m_thread.detach();
}

void Panel::post(Json command)
{
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stopped)
            return;
        m_queue.push_back(std::move(command));
        if (!m_thread.joinable())
            m_thread = std::thread(&Panel::uiLoop, this);
    }
    m_cv.notify_one();
}

void Panel::uiLoop()
{
    for (;;) {
        Json command;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this] { return m_stopped || !m_queue.empty(); });
            if (m_stopped)
                return;
            command = std::move(m_queue.front());
            m_queue.pop_front();
        }
        const std::string kind = command["kind"].toString();
        if (kind == "open")
            showWindow(command["settings"]);
        else if (kind == "event")
            handleEvent(command["event"]);
    }
}

Json Panel::windowSpec()
{
    const Json settings = merged(m_settings, m_values);
    const std::string output = choiceValue(settings, K_OBSIDIAN_OUTPUT, "auto");

    Json::Array sections;
    sections.push_back(node("section", {
        {"title", Json("怎么用")},
        {"children", Json(Json::Array {
             node("text", {{"id", Json("usage")},
                           {"selectable", Json(true)},
                           {"text", Json("触发词：bjss 项目管理、biji 项目管理、notes 项目管理；也可以不带空格：bjss项目管理、biji项目管理、notes项目管理。六处同时查，结果按来源分组；Enter 在对应软件里打开，Ctrl+Enter 复制正文，Shift+Enter 复制引用链接。单个来源连不上时其余照常显示。")}}),
         })},
    }));

    Json::Array overview;
    overview.push_back(node("kv", {{"id", Json("effectiveSummary")}, {"items", effectiveSummaryItems(settings)}}));
    overview.push_back(node("row", {{"spacing", Json(8)},
                                    {"children", Json(Json::Array {
         node("text", {{"variant", Json("caption")},
                       {"tone", Json("muted")},
                       {"text", Json("各来源实际用到的地址、命令行和仓库；保存后重新探测")}}),
         node("button", {{"id", Json("toggleEffective")},
                         {"text", Json(m_effectiveExpanded ? "收起" : "详情")},
                         {"icon", Json(m_effectiveExpanded ? "ph:eye-slash" : "ph:info")},
                         {"variant", Json("subtle")}}),
     })}}));
    if (m_effectiveExpanded) {
        overview.push_back(node("kv", {{"id", Json("effective")}, {"items", kvItems(settings)}}));
    }
    sections.push_back(node("section", {
        {"title", Json("当前生效")},
        {"subtitle", Json("哪些来源开着、怎么搜；点「详情」查看实际探测到的地址与路径")},
        {"children", Json(std::move(overview))},
    }));

    Json::Array siyuan;
    siyuan.push_back(node("toggle", {{"id", Json(K_SIYUAN_ON)},
                                     {"label", Json("搜思源笔记")},
                                     {"description", Json("关掉就只有 Obsidian、Dinox、ArcMD、文件内容和 Memos")},
                                     {"value", Json(ns::settingBool(settings, K_SIYUAN_ON, true))}}));
    siyuan.push_back(node("input", {{"id", Json(K_SIYUAN_URL)},
                                    {"label", Json("内核地址")},
                                    {"description", Json("留空自动探测本机端口（~/.config/siyuan/port.json，再试 6806）；填别的机器的地址时，下面的 token 必须自己填")},
                                    {"placeholder", Json("http://127.0.0.1:6806")},
                                    {"value", Json(ns::settingText(settings, K_SIYUAN_URL))}}));
    siyuan.push_back(node("input", {{"id", Json(K_SIYUAN_TOKEN)},
                                    {"label", Json("API token")},
                                    {"description", Json("留空则从本机 conf/conf.json 的 api.token 读，并且只发给 127.0.0.1 / localhost；内核地址是别的机器时必须在这里填 token。填了会以明文存进 WinShun.ini")},
                                    {"placeholder", Json("留空自动读 conf.json")},
                                    {"value", Json(ns::settingText(settings, K_SIYUAN_TOKEN))}}));
    siyuan.push_back(node("input", {{"id", Json(K_SIYUAN_WORKSPACE)},
                                    {"label", Json("工作空间")},
                                    {"description", Json("siyuan.exe 后备用；留空自动探测（workspace.json）")},
                                    {"placeholder", Json("例如 D:\\SiYuan")},
                                    {"value", Json(ns::settingText(settings, K_SIYUAN_WORKSPACE))}}));
    siyuan.push_back(node("input", {{"id", Json(K_SIYUAN_CLI)},
                                    {"label", Json("siyuan.exe")},
                                    {"description", Json("留空自动找 <安装目录>\\resources\\kernel\\siyuan.exe")},
                                    {"placeholder", Json("siyuan.exe")},
                                    {"value", Json(ns::settingText(settings, K_SIYUAN_CLI))}}));
    sections.push_back(node("section", {
        {"title", Json("思源笔记")},
        {"children", Json(std::move(siyuan))},
    }));

    const std::string known = ob::knownVaults();
    Json::Array obsidian;
    obsidian.push_back(node("toggle", {{"id", Json(K_OBSIDIAN_ON)},
                                       {"label", Json("搜 Obsidian")},
                                       {"description", Json("走 Obsidian 1.12.7+ 自带的命令行（设置 › 常规 › 命令行界面）")},
                                       {"value", Json(ns::settingBool(settings, K_OBSIDIAN_ON, true))}}));
    obsidian.push_back(node("input", {{"id", Json(K_OBSIDIAN_VAULT)},
                                      {"label", Json("仓库名")},
                                      {"description", Json(known.empty() ? std::string("没有读到 obsidian.json；打开一次 Obsidian 再来")
                                                                          : "已知：" + known)},
                                      {"placeholder", Json("留空用最近打开的那个")},
                                      {"value", Json(ns::settingText(settings, K_OBSIDIAN_VAULT))}}));
    obsidian.push_back(node("input", {{"id", Json(K_OBSIDIAN_CLI)},
                                      {"label", Json("Obsidian CLI")},
                                      {"description", Json("留空自动找安装目录里的 Obsidian.com")},
                                      {"placeholder", Json("…\\Obsidian\\Obsidian.com")},
                                      {"value", Json(ns::settingText(settings, K_OBSIDIAN_CLI))}}));
    obsidian.push_back(node("choice", {
        {"id", Json(K_OBSIDIAN_OUTPUT)},
        {"label", Json("CLI 输出方式")},
        {"description", Json("Obsidian.exe 是 GUI 程序，命令行输出常被吞掉；能用 Console 包装器就用它")},
        {"value", Json(output)},
        {"options", Json(Json::Array {
             Json(Json::Object {{"value", Json("auto")}, {"label", Json("自动（优先 Obsidian.com）")}}),
             Json(Json::Object {{"value", Json("com")}, {"label", Json("强制 Obsidian.com")}}),
             Json(Json::Object {{"value", Json("exe")}, {"label", Json("强制 Obsidian.exe")}}),
         })},
    }));
    sections.push_back(node("section", {
        {"title", Json("Obsidian")},
        {"children", Json(std::move(obsidian))},
    }));

    Json::Array dinox;
    dinox.push_back(node("toggle", {{"id", Json(K_DINOX_ON)},
                                    {"label", Json("搜 Dinox")},
                                    {"description", Json("走本机的 dino 命令行，查本地索引")},
                                    {"value", Json(ns::settingBool(settings, K_DINOX_ON, true))}}));
    dinox.push_back(node("input", {{"id", Json(K_DINOX_APP)},
                                   {"label", Json("Dinox.exe")},
                                   {"description", Json("留空自动找卸载登记里的 DisplayIcon 和 Program Files\\Dinox")},
                                   {"placeholder", Json("…\\Dinox\\Dinox.exe")},
                                   {"value", Json(ns::settingText(settings, K_DINOX_APP))}}));
    dinox.push_back(node("input", {{"id", Json(K_DINOX_CLI)},
                                   {"label", Json("dino 命令行")},
                                   {"description", Json("留空自动找 %APPDATA%\\npm 下的 dinox.js 或 dinox.cmd")},
                                   {"placeholder", Json("…\\npm\\dinox.js")},
                                   {"value", Json(ns::settingText(settings, K_DINOX_CLI))}}));
    dinox.push_back(node("input", {{"id", Json(K_DINOX_NODE)},
                                   {"label", Json("node.exe")},
                                   {"description", Json("dino 是 Node 脚本；留空自动找")},
                                   {"placeholder", Json("node.exe")},
                                   {"value", Json(ns::settingText(settings, K_DINOX_NODE))}}));
    sections.push_back(node("section", {
        {"title", Json("Dinox")},
        {"children", Json(std::move(dinox))},
    }));

    Json::Array arcmd;
    arcmd.push_back(node("toggle", {{"id", Json(K_ARCMD_ON)},
                                    {"label", Json("搜 ArcMD")},
                                    {"description", Json("优先走 ArcMD 自带的命令行（arcmd），查当前空间或指定空间")},
                                    {"value", Json(ns::settingBool(settings, K_ARCMD_ON, true))}}));
    arcmd.push_back(node("input", {{"id", Json(K_ARCMD_CLI)},
                                   {"label", Json("ArcMD 命令行")},
                                   {"description", Json("留空自动找 %LOCALAPPDATA%\\Programs\\ArcMD\\ArcMD.exe 或 PATH 里的 arcmd")},
                                   {"placeholder", Json("…\\ArcMD\\ArcMD.exe")},
                                   {"value", Json(ns::settingText(settings, K_ARCMD_CLI))}}));
    arcmd.push_back(node("input", {{"id", Json(K_ARCMD_SPACE)},
                                   {"label", Json("空间名")},
                                   {"description", Json("留空搜全部空间；只搜某一个空间就填它的名字（例如 Personal）")},
                                   {"placeholder", Json("留空 = 全部空间")},
                                   {"value", Json(ns::settingText(settings, K_ARCMD_SPACE))}}));
    sections.push_back(node("section", {
        {"title", Json("ArcMD")},
        {"children", Json(std::move(arcmd))},
    }));

    Json::Array contentSection;
    contentSection.push_back(node("toggle", {{"id", Json(K_CONTENT_ON)},
                                             {"label", Json("搜 Win顺 本地文件内容")},
                                             {"description", Json("复用 Win顺 设置 › 搜索范围 › 文件内容 里的本地内容搜索范围，走 ws.exe grep --json")},
                                             {"value", Json(ns::settingBool(settings, K_CONTENT_ON, true))}}));
    contentSection.push_back(node("input", {{"id", Json(K_CONTENT_CLI)},
                                            {"label", Json("ws.exe 路径")},
                                            {"description", Json("留空自动找 Win顺 安装目录的 bin\\ws.exe（含注册表 InstallLocation 与 PATH）")},
                                            {"placeholder", Json("…\\WinShun\\bin\\ws.exe")},
                                            {"value", Json(ns::settingText(settings, K_CONTENT_CLI))}}));
    sections.push_back(node("section", {
        {"title", Json("文件内容（Win顺 搜索范围）")},
        {"children", Json(std::move(contentSection))},
    }));

    Json::Array memos;
    memos.push_back(node("toggle", {{"id", Json(K_MEMOS_ON)},
                                    {"label", Json("搜 Memos")},
                                    {"description", Json("走 Memos 的 REST API（v0.24+），需要实例地址和访问令牌")},
                                    {"value", Json(ns::settingBool(settings, K_MEMOS_ON, true))}}));
    memos.push_back(node("input", {{"id", Json(K_MEMOS_URL)},
                                   {"label", Json("Memos 地址")},
                                   {"description", Json("自建或托管的 Memos 实例地址，例如 https://memos.example.com（末尾斜杠可省）")},
                                   {"placeholder", Json("https://memos.example.com")},
                                   {"value", Json(ns::settingText(settings, K_MEMOS_URL))}}));
    memos.push_back(node("input", {{"id", Json(K_MEMOS_TOKEN)},
                                   {"label", Json("访问令牌")},
                                   {"description", Json("在 Memos 的 设置 › 访问令牌 里生成（memos_pat_…）；会以明文存进 WinShun.ini")},
                                   {"placeholder", Json("memos_pat_…")},
                                   {"value", Json(ns::settingText(settings, K_MEMOS_TOKEN))}}));
    sections.push_back(node("section", {
        {"title", Json("Memos")},
        {"children", Json(std::move(memos))},
    }));

    Json::Array common;
    common.push_back(node("slider", {{"id", Json(K_MAX_RESULTS)},
                                     {"label", Json("最多显示几条")},
                                     {"description", Json("6–60，按来源六等分（每源约六分之一），也受 Win顺 每屏上限约束")},
                                     {"min", Json(6)},
                                     {"max", Json(60)},
                                     {"step", Json(3)},
                                     {"decimals", Json(0)},
                                     {"unit", Json("条")},
                                     {"value", Json(ns::settingInt(settings, K_MAX_RESULTS, 20))}}));
    common.push_back(node("slider", {{"id", Json(K_TIMEOUT)},
                                     {"label", Json("单源超时")},
                                     {"description", Json("六个来源并行查，每个最多等这么久；总耗时约等于最慢的一个")},
                                     {"min", Json(500)},
                                     {"max", Json(10000)},
                                     {"step", Json(500)},
                                     {"decimals", Json(0)},
                                     {"unit", Json("ms")},
                                     {"value", Json(ns::settingInt(settings, K_TIMEOUT, 2500))}}));
    sections.push_back(node("section", {
        {"title", Json("通用")},
        {"subtitle", Json("保存后由 Win顺 写进 WinShun.ini 的 [Plugin.tabortao.note-search] 段（Setting.*）")},
        {"children", Json(std::move(common))},
    }));

    sections.push_back(node("section", {
        {"title", Json("测试连接")},
        {"children", Json(Json::Array {
             node("text", {{"id", Json("testout")},
                           {"variant", Json("mono")},
                           {"tone", Json("muted")},
                           {"selectable", Json(true)},
                           {"text", Json("还没测过：点下面的「测试连接」")}}),
             node("text", {{"variant", Json("caption")},
                           {"tone", Json("faint")},
                           {"text", Json("思源验内核与命令行；Obsidian 验 CLI 与仓库；Dinox 验 dino 与本地库；ArcMD 验 CLI；文件内容验 ws.exe 与内容索引；Memos 验地址与令牌。各报 ✓/✗ 与耗时。")}}),
         })},
    }));

    Json::Array buttons;
    buttons.push_back(node("button", {{"id", Json("save")},
                                      {"text", Json("保存")},
                                      {"icon", Json("ph:check")},
                                      {"variant", Json("primary")}}));
    buttons.push_back(node("button", {{"id", Json("reset")},
                                      {"text", Json("重置为自动")},
                                      {"icon", Json("ph:arrow-counter-clockwise")},
                                      {"variant", Json("subtle")}}));
    buttons.push_back(node("button", {{"id", Json("test")},
                                      {"text", Json("测试连接")},
                                      {"icon", Json("ph:plug")},
                                      {"variant", Json("subtle")}}));
    buttons.push_back(node("button", {{"text", Json("关闭")}, {"close", Json(true)}}));

    auto tab = [](const char* id, const char* title, Json::Array body) {
        return Json(Json::Object {
            {"id", Json(id)},
            {"title", Json(title)},
            {"body", Json(std::move(body))},
        });
    };
    auto only = [&sections](std::size_t index) {
        Json::Array body;
        body.push_back(sections[index]);
        return body;
    };
    Json::Array tabs;
    tabs.push_back(tab("overview", "当前生效", only(1)));
    tabs.push_back(tab("siyuan", "思源笔记", only(2)));
    tabs.push_back(tab("obsidian", "Obsidian", only(3)));
    tabs.push_back(tab("dinox", "Dinox", only(4)));
    tabs.push_back(tab("arcmd", "ArcMD", only(5)));
    tabs.push_back(tab("content", "文件内容", only(6)));
    tabs.push_back(tab("memos", "Memos", only(7)));
    Json::Array commonBody;
    commonBody.push_back(sections[8]);
    commonBody.push_back(sections[0]);
    tabs.push_back(tab("common", "通用", std::move(commonBody)));
    tabs.push_back(tab("test", "测试连接", only(9)));

    return Json(Json::Object {
        {"id", Json("main")},
        {"title", Json("笔记搜索 · 设置")},
        {"subtitle", Json("tabortao.note-search " NS_VERSION)},
        {"icon", Json("ph:books")},
        {"width", Json(780)},
        {"height", Json(660)},
        {"body", Json(Json::Array {
             node("tabs", {{"id", Json("mainTabs")},
                           {"current", Json("overview")},
                           {"tabs", Json(std::move(tabs))}}),
         })},
        {"footer", Json(Json::Object {{"actions", Json(std::move(buttons))}})},
    });
}

void Panel::showWindow(const Json& settings)
{
    if (!m_plugin.hasHostUi()) {
        m_plugin.notifyUser("这个 Win顺 版本不支持插件自己的设置窗口，请在插件卡片里改设置");
        return;
    }
    m_settings = settings.isObject() ? settings : m_plugin.settings();
    m_values = valuesOf(m_settings);
    m_effectiveExpanded = false;
    m_open = true;
    const Json answer = m_plugin.openUi(windowSpec(), &m_cancel);
    // The host validates the tree (each node needs a type, depth ≤ 12, …). A
    // rejected window would otherwise fail silently, so say why in plugins.log.
    if (answer.has("error"))
        winshun::debug("note-search: ui_open 失败：" + answer["error"].dump());
    else if (!answer["open"].toBool(false))
        winshun::debug("note-search: ui_open 没有打开窗口：" + answer.dump());
}

void Panel::refreshEffective(const Json& settings)
{
    Json::Object patch{
        {"effectiveSummary", Json(Json::Object {{"items", effectiveSummaryItems(settings)}})},
    };
    if (m_effectiveExpanded)
        patch.emplace("effective", Json(Json::Object {{"items", kvItems(settings)}}));
    m_plugin.updateUi(Json(Json::Object {{"id", Json("main")}, {"patch", Json(std::move(patch))}}), &m_cancel);
}

void Panel::notice(const std::string& text, const char* tone)
{
    Json::Object notice{{"text", Json(text)}, {"tone", Json(tone)}};
    m_plugin.updateUi(Json(Json::Object {{"id", Json("main")}, {"notice", Json(std::move(notice))}}), &m_cancel);
}

std::string Panel::testText()
{
    const Json settings = merged(m_settings, m_values);
    auto line = [](const std::string& name, bool ok, long long ms, const std::string& detail,
                   const std::string& error) {
        std::string out = name + "  " + (ok ? "✓" : "✗") + "  " + std::to_string(ms) + " ms";
        const std::string tail = ok ? detail : error;
        if (!tail.empty())
            out += "  ·  " + tail;
        return out;
    };

    std::string text;
    const sy::Test sy = sy::test(settings);
    text += line("思源 · 内核 API", sy.api.ok, sy.api.ms, sy.api.detail, sy.api.error);
    text += "\n" + line("思源 · siyuan.exe", sy.cli.ok, sy.cli.ms, sy.cli.detail, sy.cli.error);

    const ob::Test ob = ob::test(settings);
    text += "\n" + line("Obsidian · CLI", ob.cli.ok, ob.cli.ms, ob.cli.detail, ob.cli.error);
    text += "\n" + line("Obsidian · 仓库", ob.vault.ok, ob.vault.ms, ob.vault.detail, ob.vault.error);

    const dx::Test dx = dx::test(settings);
    text += "\n" + line("Dinox · dino", dx.version.ok, dx.version.ms, dx.version.detail, dx.version.error);
    text += "\n" + line("Dinox · 本地库", dx.stats.ok, dx.stats.ms, dx.stats.detail, dx.stats.error);

    const ac::Test arcmdTest = ac::test(settings);
    text += "\n" + line("ArcMD · CLI", arcmdTest.api.ok, arcmdTest.api.ms, arcmdTest.api.detail, arcmdTest.api.error);

    const fc::Test contentTest = fc::test(settings);
    text += "\n" + line("文件内容 · ws", contentTest.api.ok, contentTest.api.ms, contentTest.api.detail,
                        contentTest.api.error);

    const mm::Test memosTest = mm::test(settings);
    text += "\n" + line("Memos · API", memosTest.api.ok, memosTest.api.ms, memosTest.api.detail, memosTest.api.error);
    return text;
}

void Panel::handleEvent(const Json& event)
{
    const std::string type = event["type"].toString();
    if (type == "close") {
        m_open = false;
        return;
    }
    if (event["values"].isObject()) {
        if (!m_values.isObject())
            m_values = Json(Json::Object {});
        for (const auto& [key, value] : event["values"].toObject())
            m_values.set(key, value);
    }
    if (type != "click")
        return;

    const std::string id = event["id"].toString();
    if (id == "toggleEffective") {
        m_effectiveExpanded = !m_effectiveExpanded;
        const Json spec = windowSpec();
        m_plugin.updateUi(Json(Json::Object {
                              {"id", Json("main")},
                              {"body", spec["body"]},
                              {"values", m_values},
                          }),
                          &m_cancel);
        return;
    }
    if (id == "save") {
        const Json settings = merged(m_settings, m_values);
        m_plugin.updateSettings(writable(settings));
        sy::forget();
        ob::forget();
        dx::forget();
        m_settings = settings;
        refreshEffective(settings);
        notice("已保存，下一次搜索生效", "ok");
        return;
    }
    if (id == "reset") {
        m_values = defaults();
        const Json settings = merged(m_settings, m_values);
        m_plugin.updateSettings(writable(settings));
        sy::forget();
        ob::forget();
        dx::forget();
        m_settings = settings;
        m_plugin.updateUi(Json(Json::Object {{"id", Json("main")}, {"values", m_values}}), &m_cancel);
        refreshEffective(settings);
        notice("已恢复自动探测", "ok");
        return;
    }
    if (id == "test") {
        const std::string text = testText();
        const bool ok = text.find("✗") == std::string::npos;
        Json::Object line{{"text", Json(text)},
                          {"tone", Json(ok ? "ok" : "error")}};
        Json::Object patch{
            {"testout", Json(std::move(line))},
            {"mainTabs", Json(Json::Object {{"current", Json("test")}})},
        };
        m_plugin.updateUi(Json(Json::Object {{"id", Json("main")}, {"patch", Json(std::move(patch))}}), &m_cancel);
        return;
    }
}

} // namespace ui