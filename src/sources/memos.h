// memos.h — Memos (https://github.com/usememos/memos) as one of the sources.
//
// Talk to a Memos instance's REST API (v0.24+): `GET /api/v1/memos` with
// `Authorization: Bearer <access token>` and a CEL `filter`
// (`content.contains("…") || tags.exists(t, t.contains("…"))`). The instance
// address and the token come from the settings window; nothing is probed from
// this machine.
#pragma once

#include <string>

#include "common.h"

namespace mm {

struct Probe {
    bool ok = false;
    long long ms = 0;
    std::string detail;
    std::string error;
};

struct Test {
    Probe api; // GET /api/v1/instance/profile
};

Test test(const winshun::Json& settings);

ns::Outcome search(const winshun::Json& settings, const std::string& keyword, int limit, int timeoutMs);

// Scheme + host (+ optional path), no trailing slash. Empty when not configured.
std::string baseOf(const winshun::Json& settings);

// <base>/memos/<uid> — the web page of one memo.
std::string memoUrl(const std::string& base, const std::string& id);

} // namespace mm
