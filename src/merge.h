// merge.h — the five answers turned into one list.
#pragma once

#include <vector>

#include "common.h"

namespace ns {

// Sources keep the order they are given in (SiYuan → Obsidian → Dinox → ArcMD → Memos), which
// is the order the merged list shows: reading three groups beats interleaving
// them by time. Inside a group the newest hit comes first. A hit that the same
// note produces in two sources (same title, same path) is kept once, from the
// earlier source; repeats inside one source stay, they are different blocks.
// At most `maxResults` rows come back.
std::vector<Hit> merge(const std::vector<Outcome>& outcomes, int maxResults);

// The key two hits from different sources have to share to count as the same
// note: title + path, both lower-cased. Empty when the hit has no path to tell
// it apart by (Dinox and Memos, which have ids but no file path).
std::string duplicateKey(const Hit& hit);

} // namespace ns