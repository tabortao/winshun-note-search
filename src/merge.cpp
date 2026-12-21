#include "merge.h"

#include <algorithm>
#include <cctype>
#include <map>

namespace ns {
namespace {

std::string lower(std::string text)
{
    for (char& ch : text)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return text;
}

} // namespace

std::string duplicateKey(const Hit& hit)
{
    // Dinox has no file path (its "where" is a folder name), and Memos has
    // none either; two notes with the same title there are two notes.
    if (hit.source == DINOX || hit.source == MEMOS)
        return {};
    const std::string title = lower(trim(hit.title));
    const std::string path = lower(trim(hit.path));
    if (title.empty() || path.empty())
        return {};
    return title + "\n" + path;
}

std::vector<Hit> merge(const std::vector<Outcome>& outcomes, int maxResults)
{
    std::map<std::string, std::string> seen; // key -> the source that had it first
    std::vector<Hit> rows;
    for (const Outcome& outcome : outcomes) {
        if (!outcome.enabled || !outcome.ok)
            continue;
        std::vector<Hit> group = outcome.hits;
        std::stable_sort(group.begin(), group.end(), [](const Hit& a, const Hit& b) {
            if (a.sortKey.empty() != b.sortKey.empty())
                return b.sortKey.empty(); // hits with a time before hits without
            return a.sortKey > b.sortKey;
        });
        for (Hit& hit : group) {
            const std::string key = duplicateKey(hit);
            if (!key.empty()) {
                const auto found = seen.find(key);
                // Only a hit from another source counts as the same note: two
                // blocks with the same text in one document stay two rows.
                if (found != seen.end() && found->second != hit.source)
                    continue;
                seen.emplace(key, hit.source);
            }
            rows.push_back(std::move(hit));
        }
    }
    if (maxResults > 0 && static_cast<int>(rows.size()) > maxResults)
        rows.resize(static_cast<std::size_t>(maxResults));
    return rows;
}

} // namespace ns