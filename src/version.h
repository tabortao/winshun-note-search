// version.h — the one place the version is written for the C++ code.
//
// plugin.json, src/version.rc, ChangeLog.md and the settings window all have to
// say the same thing; tools/protocol-test.cpp compares them and fails when they
// drift (that is how a stale "0.3.0" in the window would have been caught).
#pragma once

#define NS_VERSION "0.4.0"