#include "memos.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

using winshun::Json;

namespace mm {
namespace {

std::string urlEncode(const std::string& text)
{
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size() * 3);
    for (const char ch : text) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'
            || c == '.' || c == '~') {
            out.push_back(ch);
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0x0F]);
        }
    }
    return out;
}

std::string tokenOf(const Json& settings)
{
    return ns::trim(ns::settingText(settings, "memosToken"));
}

// "2026-12-20T14:49:11Z" -> "2026-12-20 14:49:11Z", which utcToLocal reads.
std::string isoToLocal(const std::string& stamp)
{
    std::string text = ns::trim(stamp);
    if (text.size() >= 19 && text[10] == 'T')
        text[10] = ' ';
    return ns::utcToLocal(text);
}

// Marks and HTML that would show up in a one-line title.
std::string cleanInline(const std::string& raw)
{
    std::string text = raw;
    // Images: ![](url) / ![alt](url) -> gone.
    for (std::size_t at = text.find("!["); at != std::string::npos; at = text.find("![", at)) {
        const std::size_t close = text.find(')', at);
        if (close == std::string::npos)
            break;
        text.erase(at, close - at + 1);
    }
    // Links: [text](url) -> text.
    for (std::size_t at = text.find('['); at != std::string::npos; at = text.find('[', at)) {
        const std::size_t mid = text.find("](", at);
        if (mid == std::string::npos)
            break;
        const std::size_t close = text.find(')', mid);
        if (close == std::string::npos)
            break;
        text.replace(at, close - at + 1, text.substr(at + 1, mid - at - 1));
    }
    for (const char* mark : {"**", "__", "~~", "`"}) {
        const std::string token(mark);
        for (std::size_t at = text.find(token); at != std::string::npos; at = text.find(token, at))
            text.erase(at, token.size());
    }
    return ns::plain(text);
}

std::string stripLineLead(std::string line)
{
    line = ns::trim(line);
    std::size_t lead = 0;
    while (lead < line.size() && (line[lead] == '#' || line[lead] == '>' || line[lead] == ' '))
        ++lead;
    if (lead < line.size() && (line[lead] == '-' || line[lead] == '*' || line[lead] == '+') && lead < line.size() - 1
        && line[lead + 1] == ' ') {
        ++lead;
    }
    return ns::trim(line.substr(lead));
}

bool onlyTags(const std::string& line)
{
    std::size_t at = 0;
    bool sawTag = false;
    while (at < line.size()) {
        while (at < line.size() && (line[at] == ' ' || line[at] == '\t'))
            ++at;
        if (at >= line.size())
            break;
        if (line[at] != '#')
            return false;
        sawTag = true;
        while (at < line.size() && line[at] != ' ' && line[at] != '\t')
            ++at;
    }
    return sawTag;
}

std::string markdownTitle(const std::string& content, const std::string& snippet)
{
    std::size_t at = 0;
    while (at <= content.size()) {
        const std::size_t end = content.find('\n', at);
        const std::string line = content.substr(at, end == std::string::npos ? std::string::npos : end - at);
        const std::string cleaned = cleanInline(stripLineLead(line));
        if (!cleaned.empty() && !onlyTags(cleaned))
            return ns::head(cleaned, 140);
        if (end == std::string::npos)
            break;
        at = end + 1;
    }
    const std::string fallback = ns::compact(snippet);
    return ns::head(fallback, 120);
}

std::string leafTags(const Json& tags)
{
    std::vector<std::string> all;
    for (const Json& tag : tags.toArray()) {
        const std::string text = ns::trim(tag.toString());
        if (!text.empty())
            all.push_back(text);
    }
    std::string out;
    for (const std::string& tag : all) {
        bool parent = false;
        for (const std::string& other : all) {
            if (other.size() > tag.size() + 1 && other.compare(0, tag.size(), tag) == 0 && other[tag.size()] == '/') {
                parent = true;
                break;
            }
        }
        if (parent)
            continue;
        if (!out.empty())
            out += " ";
        out += tag;
    }
    return out;
}

std::string messageOf(const Json& answer, const std::string& fallback)
{
    std::string message = ns::trim(answer["message"].toString());
    if (message.empty())
        message = fallback;
    return ns::head(ns::compact(message), 160);
}

} // namespace

std::string baseOf(const Json& settings)
{
    std::string base = ns::trim(ns::settingText(settings, "memosUrl"));
    if (base.empty())
        return {};
    if (base.rfind("http://", 0) != 0 && base.rfind("https://", 0) != 0)
        base = "https://" + base;
    while (!base.empty() && base.back() == '/')
        base.pop_back();
    return base;
}

std::string memoUrl(const std::string& base, const std::string& id)
{
    return base + "/memos/" + id;
}

Test test(const Json& settings)
{
    Test out;
    const std::string base = baseOf(settings);
    const std::string token = tokenOf(settings);
    if (base.empty()) {
        out.api.error = "还没有填 Memos 地址";
        return out;
    }
    if (token.empty()) {
        out.api.error = "还没有填 Memos 访问令牌";
        return out;
    }
    ns::HttpResponse response;
    std::string why;
    const auto t0 = std::chrono::steady_clock::now();
    const bool sent = ns::httpGet(base + "/api/v1/instance/profile", token, 1500, response, why);
    out.api.ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::steady_clock::now() - t0)
                     .count();
    if (!sent) {
        out.api.error = why;
        return out;
    }
    if (response.status == 401 || response.status == 403) {
        out.api.error = "HTTP " + std::to_string(response.status) + "：访问令牌不对";
        return out;
    }
    if (response.status < 200 || response.status >= 300) {
        out.api.error = "HTTP " + std::to_string(response.status);
        return out;
    }
    const auto parsed = Json::parse(response.body);
    if (!parsed || !parsed->isObject()) {
        out.api.error = "回应看不懂：" + response.body.substr(0, 80);
        return out;
    }
    std::string version = ns::trim((*parsed)["version"].toString());
    if (version.empty())
        version = ns::trim((*parsed)["commit"].toString());
    const std::string who = ns::compact((*parsed)["admin"]["displayName"].toString());
    out.api.ok = true;
    out.api.detail = version.empty() ? "Memos" : "v" + version;
    if (!who.empty())
        out.api.detail += " · " + ns::head(who, 40);
    return out;
}

ns::Outcome search(const Json& settings, const std::string& keyword, int limit, int timeoutMs)
{
    ns::Outcome out;
    out.source = ns::MEMOS;
    const auto started = std::chrono::steady_clock::now();
    auto finish = [&out, &started] {
        out.ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started)
                     .count();
        return out;
    };

    const std::string base = baseOf(settings);
    const std::string token = tokenOf(settings);
    if (base.empty()) {
        out.fail = {"还没有配置 Memos 地址", "设置 › 插件 › 笔记搜索 › Memos 里填实例地址和访问令牌"};
        return finish();
    }
    if (token.empty()) {
        out.fail = {"还没有填 Memos 访问令牌",
                    "在 Memos 的 设置 › 访问令牌 里生成一个（memos_pat_…），填进插件设置"};
        return finish();
    }

    std::string escaped;
    for (const char ch : keyword) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c < 0x20) {
            escaped.push_back(' ');
            continue;
        }
        if (ch == '\\' || ch == '"')
            escaped.push_back('\\');
        escaped.push_back(ch);
    }
    const std::string filter = "content.contains(\"" + escaped + "\") || tags.exists(t, t.contains(\"" + escaped
        + "\"))";
    const std::string url = base + "/api/v1/memos?pageSize=" + std::to_string(std::max(1, limit)) + "&filter="
        + urlEncode(filter);

    ns::HttpResponse response;
    std::string why;
    if (!ns::httpGet(url, token, timeoutMs, response, why)) {
        out.fail = {"连不上 Memos", base + "（" + why + "）"};
        return finish();
    }
    const auto parsed = Json::parse(response.body);
    if (response.status == 401 || response.status == 403) {
        out.fail = {"Memos 的访问令牌不对", "在插件设置里重新填 Memos 访问令牌"};
        return finish();
    }
    if (response.status == 404) {
        out.fail = {"Memos 接口返回 HTTP 404", base + " 可能不是 Memos 实例，或版本太旧（需要 v0.24+）"};
        return finish();
    }
    if (response.status < 200 || response.status >= 300) {
        out.fail = {"Memos 返回 HTTP " + std::to_string(response.status),
                    parsed && parsed->isObject() ? messageOf(*parsed, "") : ns::head(ns::compact(response.body), 160)};
        return finish();
    }
    if (!parsed || !parsed->isObject() || !(*parsed)["memos"].isArray()) {
        out.fail = {"Memos 的回应看不懂", ns::head(ns::compact(response.body), 160)};
        return finish();
    }

    out.ok = true;
    out.backend = "api";
    for (const Json& memo : (*parsed)["memos"].toArray()) {
        if (static_cast<int>(out.hits.size()) >= limit)
            break;
        std::string id = memo["name"].toString();
        const std::size_t slash = id.rfind('/');
        if (slash != std::string::npos)
            id = id.substr(slash + 1);
        if (id.empty())
            continue;
        const std::string content = ns::trim(memo["content"].toString());
        const std::string snippet = memo["snippet"].toString();
        std::string title = ns::head(ns::compact(memo["property"]["title"].toString()), 140);
        if (title.empty())
            title = markdownTitle(content, snippet);
        if (title.empty())
            title = id;

        ns::Hit hit;
        hit.source = ns::MEMOS;
        hit.id = id;
        hit.title = title;
        hit.doc = title;
        hit.where = leafTags(memo["tags"]);
        hit.updated = isoToLocal(memo["updateTime"].toString());
        if (hit.updated.empty())
            hit.updated = isoToLocal(memo["createTime"].toString());
        hit.sortKey = hit.updated;
        hit.text = content.empty() ? title : content;
        hit.detail = ns::head(hit.text, 4000);
        hit.ref = memoUrl(base, id);
        hit.backend = "api";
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

} // namespace mm
