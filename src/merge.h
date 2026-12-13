// merge.h — the three answers turned into one list.
#pragma once

#include <vector>

#include "common.h"

namespace ns {

// Sources keep the order they are given in (SiYuan → Obsidian → Dinox), which
// is the order the merged list shows: reading three groups beats interleaving
// them by time. Inside a group the newest hit comes first. A hit that shows up
// twice (same title, same path — rare, but the same note can live in two apps)
// is kept once. At most `maxResults` rows come back.
std::vector<Hit> merge(const std::vector<Outcome>& outcomes, int maxResults);

// The key two hits have to share to count as the same note: title + path, both
// lower-cased. Empty when the hit has no path to tell it apart by.
std::string duplicateKey(const Hit& hit);

} // namespace ns