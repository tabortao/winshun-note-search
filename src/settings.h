// settings.h — the window Win顺 renders for this plugin, on its own thread.
//
// tool() (ui_open / ui_update / ui_close) must not be called on the protocol
// thread: the answer is delivered by serve()'s read loop, which is busy inside
// showSettings(). So showSettings() and uiEvent() only post a command to the
// queue below; every tool() call happens on the worker thread.
//
// shutdown only sets a cancel flag, clears the queue and detaches the thread —
// joining would deadlock, because the last tool() answer can only arrive after
// serve() returns.
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#include "common.h"

namespace ui {

class Panel {
public:
    explicit Panel(winshun::Plugin& plugin);
    ~Panel();

    void open(const winshun::Json& settings);
    void event(const winshun::Json& event);
    void settingsChanged(const winshun::Json& settings);
    void stop();

private:
    void post(winshun::Json command);
    void uiLoop();
    void showWindow(const winshun::Json& settings);
    void handleEvent(const winshun::Json& event);
    void refreshEffective(const winshun::Json& settings);
    void notice(const std::string& text, const char* tone);
    winshun::Json windowSpec();
    std::string testText();

    winshun::Plugin& m_plugin;

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<winshun::Json> m_queue;
    std::thread m_thread;
    bool m_stopped = false;
    bool m_open = false;
    bool m_effectiveExpanded = false;
    std::atomic_bool m_cancel{false};
    winshun::Json m_settings;
    winshun::Json m_values;
};

} // namespace ui