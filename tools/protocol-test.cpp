// protocol-test.cpp — runs the plugin the way Win顺 runs it.
//
// Win顺 starts a resident plugin's exe and speaks JSON-RPC 2.0 over its
// stdin/stdout. This tool does the same (one process per scenario), so the
// plugin can be checked without the launcher: the manifest, the three sources,
// the merge, the error rows, actions, details and the settings window.
//
//     protocol-test.exe <plugin folder> [--offline] [<scenario> …]
//
// The three sources are reached through stub-cli.exe (siyuanCli / obsidianCli /
// dinoxCli settings), which answers with canned JSON, so `--offline` needs no
// note app at all and runs on CI. `real` is the only scenario that talks to
// this machine's SiYuan, Obsidian and Dinox, and `--offline` skips it.

#ifndef NOMINMAX
#define NOMINMAX
#endif

// common.h first: it pulls in <winsock2.h> before anything brings in the old
// <winsock.h> (which would collide).
#include "common.h"
#include "merge.h"
#include "sources/arcmd.h"
#include "sources/content.h"
#include "sources/dinox.h"
#include "sources/memos.h"
#include "sources/obsidian.h"
#include "sources/siyuan.h"
#include "version.h"
#include "winshun.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cwchar>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

using winshun::Json;

struct Host {
    PROCESS_INFORMATION process{};
    HANDLE toChild = nullptr;
    HANDLE fromChild = nullptr;
    HANDLE fromErr = nullptr;
    std::string buffer;
    std::string err;
    long long nextId = 1;
    Json::Array tools;
    Json::Array notifications;
    Json::Array partialRows; // items of every query/partial, oldest first

    ~Host() { kill(); }

    bool start(const std::wstring& exe)
    {
        SECURITY_ATTRIBUTES inherit{};
        inherit.nLength = sizeof inherit;
        inherit.bInheritHandle = TRUE;

        HANDLE inRead = nullptr, inWrite = nullptr, outRead = nullptr, outWrite = nullptr, errRead = nullptr,
               errWrite = nullptr;
        if (!::CreatePipe(&inRead, &inWrite, &inherit, 0) || !::CreatePipe(&outRead, &outWrite, &inherit, 0)
            || !::CreatePipe(&errRead, &errWrite, &inherit, 0))
            return false;
        ::SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
        ::SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW startup{};
        startup.cb = sizeof startup;
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = inRead;
        startup.hStdOutput = outWrite;
        startup.hStdError = errWrite;

        std::wstring command = L"\"" + exe + L"\"";
        std::vector<wchar_t> writable(command.begin(), command.end());
        writable.push_back(L'\0');
        const BOOL ok = ::CreateProcessW(exe.c_str(), writable.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                         nullptr, nullptr, &startup, &process);
        ::CloseHandle(inRead);
        ::CloseHandle(outWrite);
        ::CloseHandle(errWrite);
        if (!ok) {
            ::CloseHandle(inWrite);
            ::CloseHandle(outRead);
            ::CloseHandle(errRead);
            return false;
        }
        toChild = inWrite;
        fromChild = outRead;
        fromErr = errRead;
        return true;
    }

    void kill()
    {
        if (process.hProcess) {
            ::TerminateProcess(process.hProcess, 0);
            ::WaitForSingleObject(process.hProcess, 2000);
            ::CloseHandle(process.hProcess);
            ::CloseHandle(process.hThread);
            process = {};
        }
        for (HANDLE* handle : {&toChild, &fromChild, &fromErr}) {
            if (*handle) {
                ::CloseHandle(*handle);
                *handle = nullptr;
            }
        }
    }

    void pump()
    {
        for (auto [pipe, sink] : {std::pair<HANDLE, std::string*>{fromChild, &buffer},
                                  std::pair<HANDLE, std::string*>{fromErr, &err}}) {
            DWORD available = 0;
            while (pipe && ::PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) && available > 0) {
                char chunk[8192];
                DWORD got = 0;
                const DWORD want = available < sizeof chunk ? available : static_cast<DWORD>(sizeof chunk);
                if (!::ReadFile(pipe, chunk, want, &got, nullptr) || got == 0)
                    break;
                sink->append(chunk, got);
            }
        }
    }

    bool send(const std::string& line)
    {
        const std::string text = line + "\n";
        DWORD moved = 0;
        return ::WriteFile(toChild, text.data(), static_cast<DWORD>(text.size()), &moved, nullptr)
            && moved == text.size();
    }

    std::optional<std::string> readLine(int timeoutMs)
    {
        const auto started = std::chrono::steady_clock::now();
        for (;;) {
            if (const std::size_t nl = buffer.find('\n'); nl != std::string::npos) {
                std::string line = buffer.substr(0, nl);
                buffer.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                return line;
            }
            pump();
            if (::WaitForSingleObject(process.hProcess, 0) == WAIT_OBJECT_0) {
                pump();
                if (buffer.empty())
                    return std::nullopt;
            }
            const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - started)
                                    .count();
            if (waited > timeoutMs)
                return std::nullopt;
            ::Sleep(5);
        }
    }

    std::optional<Json> call(const std::string& method, const Json& params, int timeoutMs)
    {
        const long long id = nextId++;
        Json request(Json::Object {
            {"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}});
        if (!send(request.dump()))
            return std::nullopt;
        for (;;) {
            const auto line = readLine(timeoutMs);
            if (!line)
                return std::nullopt;
            const auto message = Json::parse(*line);
            if (!message || !message->isObject())
                continue;
            if (message->has("method")) {
                answerTool(*message);
                continue;
            }
            if ((*message)["id"].toInt(-1) != id)
                continue;
            if (message->has("error"))
                return Json(Json::Object {{"error", (*message)["error"]}});
            return (*message)["result"];
        }
    }

    void answerTool(const Json& message)
    {
        const std::string method = message["method"].toString();
        const Json& params = message["params"];
        if (method == "winshun/tool") {
            tools.push_back(Json(Json::Object {
                {"name", params["name"].toString()}, {"arguments", params["arguments"]}}));
            if (message.has("id")) {
                Json reply(Json::Object {
                    {"jsonrpc", "2.0"}, {"id", message["id"]}, {"result", Json(Json::Object {})}});
                send(reply.dump());
            }
            return;
        }
        notifications.push_back(Json(Json::Object {{"method", method}, {"params", params}}));
        if (method == "query/partial")
            partialRows.push_back(params["items"]);
    }

    bool waitTool(const std::string& name, Json& arguments, int timeoutMs, std::size_t from = 0)
    {
        const auto started = std::chrono::steady_clock::now();
        std::size_t seen = from;
        for (;;) {
            while (seen < tools.size()) {
                const Json& tool = tools[seen++];
                if (tool["name"].toString() == name) {
                    arguments = tool["arguments"];
                    return true;
                }
            }
            if (std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - started).count() > timeoutMs)
                return false;
            const auto line = readLine(200);
            if (!line)
                continue;
            const auto message = Json::parse(*line);
            if (message && message->isObject() && message->has("method"))
                answerTool(*message);
        }
    }

    bool waitNotification(const std::string& method, Json& params, int timeoutMs, std::size_t from = 0)
    {
        const auto started = std::chrono::steady_clock::now();
        std::size_t seen = from;
        for (;;) {
            while (seen < notifications.size()) {
                const Json& note = notifications[seen++];
                if (note["method"].toString() == method) {
                    params = note["params"];
                    return true;
                }
            }
            if (std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - started).count() > timeoutMs)
                return false;
            const auto line = readLine(200);
            if (!line)
                continue;
            const auto message = Json::parse(*line);
            if (message && message->isObject() && message->has("method"))
                answerTool(*message);
        }
    }

    void event(const std::string& type, const std::string& id, const Json& values)
    {
        Json::Object params;
        params["windowId"] = Json("main");
        params["type"] = Json(type);
        if (!id.empty())
            params["id"] = Json(id);
        if (values.isObject())
            params["values"] = values;
        send(Json(Json::Object {
            {"jsonrpc", "2.0"}, {"method", "ui/event"}, {"params", Json(std::move(params))}})
                 .dump());
    }
};

int failures = 0;

void check(bool ok, const std::string& what)
{
    if (ok)
        return;
    ++failures;
    std::printf("      · %s\n", what.c_str());
}

std::string itemText(const Json& item, const char* key)
{
    return item[key].toString();
}

bool anyTitle(const Json::Array& items, const std::string& needle)
{
    for (const Json& item : items) {
        if (itemText(item, "title").find(needle) != std::string::npos)
            return true;
    }
    return false;
}

bool anySubtitle(const Json::Array& items, const std::string& needle)
{
    for (const Json& item : items) {
        if (itemText(item, "subtitle").find(needle) != std::string::npos)
            return true;
    }
    return false;
}

int validRows(const Json::Array& items)
{
    int count = 0;
    for (const Json& item : items) {
        if (!item.has("valid") || item["valid"].toBool())
            ++count;
    }
    return count;
}

// Real hits: every hit's title starts with a source tag ("[思源] …").
int sourceRows(const Json::Array& items)
{
    int count = 0;
    for (const Json& item : items) {
        if (itemText(item, "title").rfind("[", 0) == 0)
            ++count;
    }
    return count;
}

// ---------------------------------------------------------------- the stub

std::wstring tempDir()
{
    wchar_t buffer[MAX_PATH] = {};
    const DWORD n = ::GetTempPathW(MAX_PATH, buffer);
    const std::wstring base = n > 0 ? std::wstring(buffer, n) : std::wstring(L"C:\\Windows\\Temp\\");
    std::wstring dir = base + L"winshun-note-search-test";
    ::CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring ownDir()
{
    wchar_t exe[MAX_PATH] = {};
    const DWORD n = ::GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const std::wstring path(exe, n > 0 ? n : 0);
    const std::size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1);
}

bool writeFile(const std::wstring& path, const std::string& text)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return out.good();
}

std::string readText(const std::wstring& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return {};
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::wstring stubExe()
{
    return ownDir() + L"stub-cli.exe";
}

std::wstring stubFile()
{
    return tempDir() + L"\\stub.json";
}

std::wstring stubLog()
{
    return stubFile() + L".args.txt";
}

// {"siyuan":"ok","obsidian":"ok","dinox":"ok","arcmd":"ok","content":"ok"}
void stubModes(const std::string& siyuan, const std::string& obsidian, const std::string& dinox,
               const std::string& arcmd = "ok", const std::string& content = "ok")
{
    const Json modes(Json::Object {{"siyuan", Json(siyuan)}, {"obsidian", Json(obsidian)}, {"dinox", Json(dinox)},
                                   {"arcmd", Json(arcmd)}, {"content", Json(content)}});
    writeFile(stubFile(), modes.dump());
    ::DeleteFileW(stubLog().c_str());
}

std::string stubArgs()
{
    return readText(stubLog());
}

// ---------------------------------------------------------------- a fake kernel

// SiYuan's HTTP side, for the one rule the CLI stub cannot show: when the kernel
// answers "no hits" for a Chinese keyword, the plugin asks siyuan.exe once
// before it believes the empty answer.
struct HttpStub {
    SOCKET listener = INVALID_SOCKET;
    int port = 0;
    std::atomic_bool stop{false};
    std::thread thread;
    bool withRows = false;

    ~HttpStub() { close(); }

    bool start(bool rows)
    {
        withRows = rows;
        WSADATA data{};
        if (::WSAStartup(MAKEWORD(2, 2), &data) != 0)
            return false;
        listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener == INVALID_SOCKET)
            return false;
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = 0;
        address.sin_addr.s_addr = ::htonl(0x7F000001); // 127.0.0.1
        if (::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0)
            return false;
        int length = sizeof address;
        ::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length);
        port = ::ntohs(address.sin_port);
        if (::listen(listener, 8) != 0)
            return false;
        thread = std::thread([this] { loop(); });
        return true;
    }

    void loop()
    {
        while (!stop.load()) {
            const SOCKET client = ::accept(listener, nullptr, nullptr);
            if (client == INVALID_SOCKET)
                continue;
            if (stop.load()) {
                ::closesocket(client);
                break;
            }
            serve(client);
            ::closesocket(client);
        }
    }

    void serve(SOCKET client)
    {
        std::string request;
        char chunk[4096];
        std::size_t bodyAt = std::string::npos;
        std::size_t want = 0;
        for (;;) {
            const int got = ::recv(client, chunk, sizeof chunk, 0);
            if (got <= 0)
                break;
            request.append(chunk, static_cast<std::size_t>(got));
            if (bodyAt == std::string::npos) {
                const std::size_t end = request.find("\r\n\r\n");
                if (end == std::string::npos)
                    continue;
                bodyAt = end + 4;
                const std::string head = request.substr(0, end);
                const std::size_t at = head.find("Content-Length:");
                if (at == std::string::npos) {
                    const std::size_t lower = head.find("content-length:");
                    if (lower != std::string::npos) {
                        try {
                            want = static_cast<std::size_t>(std::stoi(head.substr(lower + 15)));
                        } catch (...) {
                        }
                    }
                } else {
                    try {
                        want = static_cast<std::size_t>(std::stoi(head.substr(at + 15)));
                    } catch (...) {
                    }
                }
            }
            if (bodyAt != std::string::npos && request.size() >= bodyAt + want)
                break;
        }

        std::string body = "{\"code\":0,\"msg\":\"\",\"data\":null}";
        const bool version = request.find("POST /api/system/version") != std::string::npos;
        const bool notebooks = request.find("POST /api/notebook/lsNotebooks") != std::string::npos;
        const bool search = request.find("POST /api/search/fullTextSearchBlock") != std::string::npos;
        if (version) {
            body = "{\"code\":0,\"msg\":\"\",\"data\":\"3.8.12\"}";
        } else if (notebooks) {
            body = "{\"code\":0,\"msg\":\"\",\"data\":{\"notebooks\":[{\"id\":\"box-1\","
                   "\"name\":\"卡片盒\"}]}}";
        } else if (search) {
            body = withRows
                ? "{\"code\":0,\"msg\":\"\",\"data\":{\"blocks\":[{\"id\":\"20260101000000-ccc333\","
                  "\"box\":\"box-1\",\"hPath\":\"/内核/条目\",\"fcontent\":\"内核直接给的命中\","
                  "\"updated\":\"20261201080000\",\"ial\":{\"title\":\"内核文档\"}}],"
                  "\"matchedBlockCount\":1}}"
                : "{\"code\":0,\"msg\":\"\",\"data\":{\"blocks\":[],\"matchedBlockCount\":0}}";
        }
        const std::string response = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
            + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        ::send(client, response.data(), static_cast<int>(response.size()), 0);
    }

    void close()
    {
        stop.store(true);
        if (listener != INVALID_SOCKET) {
            ::closesocket(listener);
            listener = INVALID_SOCKET;
        }
        if (thread.joinable())
            thread.join();
    }

    std::string base() const { return "http://127.0.0.1:" + std::to_string(port); }
};

// ---------------------------------------------------------------- a fake Memos

// Memos' REST API: GET /api/v1/instance/profile and GET /api/v1/memos with a
// Bearer token. The mode decides what the search endpoint answers.
struct MemosStub {
    SOCKET listener = INVALID_SOCKET;
    int port = 0;
    std::atomic_bool stop{false};
    std::thread thread;
    int status = 200;
    bool rows = true;
    std::string lastRequest;

    ~MemosStub() { close(); }

    bool start()
    {
        WSADATA data{};
        if (::WSAStartup(MAKEWORD(2, 2), &data) != 0)
            return false;
        listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener == INVALID_SOCKET)
            return false;
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = 0;
        address.sin_addr.s_addr = ::htonl(0x7F000001);
        if (::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0)
            return false;
        int length = sizeof address;
        ::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length);
        port = ::ntohs(address.sin_port);
        if (::listen(listener, 8) != 0)
            return false;
        thread = std::thread([this] { loop(); });
        return true;
    }

    void loop()
    {
        while (!stop.load()) {
            const SOCKET client = ::accept(listener, nullptr, nullptr);
            if (client == INVALID_SOCKET)
                continue;
            if (stop.load()) {
                ::closesocket(client);
                break;
            }
            serve(client);
            ::closesocket(client);
        }
    }

    void serve(SOCKET client)
    {
        std::string request;
        char chunk[4096];
        for (;;) {
            const int got = ::recv(client, chunk, sizeof chunk, 0);
            if (got <= 0)
                break;
            request.append(chunk, static_cast<std::size_t>(got));
            if (request.find("\r\n\r\n") != std::string::npos)
                break;
        }
        const std::size_t lineEnd = request.find("\r\n");
        lastRequest = request.substr(0, lineEnd == std::string::npos ? request.size() : lineEnd) + "\n" + request;

        int code = 200;
        std::string body = "{\"memos\":[]}";
        if (request.find("GET /api/v1/instance/profile") != std::string::npos) {
            body = "{\"version\":\"0.31.0\",\"admin\":{\"displayName\":\"Tester\"}}";
        } else if (request.find("GET /api/v1/memos") != std::string::npos) {
            if (status == 401) {
                code = 401;
                body = "{\"code\":16,\"message\":\"authentication required\"}";
            } else if (rows) {
                body = "{\"memos\":[{\"name\":\"memos/uid-1\",\"state\":\"NORMAL\","
                       "\"createTime\":\"2026-12-09T01:00:00Z\",\"updateTime\":\"2026-12-11T03:30:00Z\","
                       "\"content\":\"# 项目管理备忘\\n\\n第一条 **Memos** 内容 #工作/项目\","
                       "\"snippet\":\"项目管理备忘 第一条\",\"tags\":[\"工作\",\"工作/项目\"],"
                       "\"property\":{\"title\":\"\"}}," 
                       "{\"name\":\"memos/uid-2\",\"state\":\"NORMAL\","
                       "\"createTime\":\"2026-12-08T01:00:00Z\",\"updateTime\":\"\","
                       "\"content\":\"旧的一条 项目管理\",\"snippet\":\"旧的一条\",\"tags\":[],"
                       "\"property\":{\"title\":\"\"}}],\"nextPageToken\":\"\"}";
            }
        }
        const std::string response = "HTTP/1.1 " + std::to_string(code)
            + (code == 200 ? " OK" : " Unauthorized") + "\r\nContent-Type: application/json\r\nContent-Length: "
            + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        ::send(client, response.data(), static_cast<int>(response.size()), 0);
    }

    void close()
    {
        stop.store(true);
        if (listener != INVALID_SOCKET) {
            ::closesocket(listener);
            listener = INVALID_SOCKET;
        }
        if (thread.joinable())
            thread.join();
    }

    std::string base() const { return "http://127.0.0.1:" + std::to_string(port); }
};

// ---------------------------------------------------------------- settings

Json settings(std::initializer_list<std::pair<std::string, Json>> overrides = {})
{
    const std::string stub = winshun::utf8(stubExe());
    Json value(Json::Object {
        {"siyuanOn", Json(true)},
        {"siyuanUrl", Json("http://127.0.0.1:1")}, // nothing listens there: the API path fails fast
        {"siyuanToken", Json("test-token")},
        {"siyuanWorkspace", Json(winshun::utf8(tempDir()))},
        {"siyuanCli", Json(stub)},
        {"obsidianOn", Json(true)},
        {"obsidianVault", Json("TestVault")},
        {"obsidianCli", Json(stub)},
        {"obsidianOutput", Json("auto")},
        {"dinoxOn", Json(true)},
        {"dinoxApp", Json("")},
        {"dinoxCli", Json(stub)},
        {"dinoxNode", Json("")},
        {"arcmdOn", Json(false)},
        {"arcmdCli", Json("")},
        {"arcmdSpace", Json("")},
        {"contentOn", Json(false)},
        {"contentCli", Json("")},
        {"memosOn", Json(false)},
        {"memosUrl", Json("")},
        {"memosToken", Json("")},
        {"maxResults", Json(20)},
        {"sourceTimeoutMs", Json(2500)},
    });
    for (const auto& [key, item] : overrides)
        value.set(key, item);
    return value;
}

// ---------------------------------------------------------------- one run

struct Run {
    Host host;
    Json result;

    bool up(const std::wstring& exe, const Json& settingsValue)
    {
        if (!host.start(exe)) {
            check(false, "起不来进程");
            return false;
        }
        Json params(Json::Object {
            {"protocolVersion", "1"},
            {"winshun", "0.90.0"},
            {"pluginDir", "."},
            {"dataDir", "."},
            {"locale", "zh"},
            {"theme", "light"},
            {"settings", settingsValue},
            {"capabilities", Json(Json::Object {{"details", true}, {"hostUi", true}})},
        });
        const auto answer = host.call("initialize", params, 8000);
        check(answer.has_value(), "initialize 没有回答");
        if (answer)
            result = *answer;
        return answer.has_value();
    }

    bool query(const std::string& text, const std::string& trigger = "keyword", const std::string& raw = {},
               int limit = 200, const std::string& kw = "bjss")
    {
        Json params(Json::Object {
            {"queryId", 1},
            {"command", "notes"},
            {"trigger", trigger},
            {"keyword", trigger == "keyword" ? kw : ""},
            {"text", text},
            {"raw", raw.empty() ? text : raw},
            {"limit", limit},
        });
        const auto started = std::chrono::steady_clock::now();
        const auto answer = host.call("query", params, 15000);
        const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - started)
                                 .count();
        if (!answer) {
            check(false, "query 没有回答");
            return false;
        }
        result = *answer;
        std::printf("      %.0f ms，%d 条\n", static_cast<double>(ms),
                    static_cast<int>(result["items"].toArray().size()));
        return true;
    }

    const Json::Array& items() const { return result["items"].toArray(); }

    Json action(const Json& item, const std::string& verb)
    {
        const auto answer = host.call("action",
                                      Json(Json::Object {
                                          {"command", "notes"}, {"action", verb}, {"text", "bjss 项目管理"},
                                          {"item", item}}),
                                      8000);
        check(answer.has_value(), "action 没有回答");
        return answer ? *answer : Json(Json::Object {});
    }

    bool close()
    {
        const auto answer = host.call("shutdown", Json(Json::Object {}), 3000);
        check(answer.has_value(), "shutdown 没有回答");
        const DWORD waited = ::WaitForSingleObject(host.process.hProcess, 3000);
        check(waited == WAIT_OBJECT_0, "shutdown 之后进程没有退出");
        DWORD code = 1;
        ::GetExitCodeProcess(host.process.hProcess, &code);
        check(code == 0, "退出码不是 0");
        return failures == 0;
    }
};

// The version Explorer and the task manager show, straight out of the exe's
// VS_VERSION_INFO — the one thing the settings window and plugin.json can drift
// away from without anyone noticing.
std::string exeFileVersion(const std::wstring& exe)
{
    DWORD ignored = 0;
    const DWORD size = ::GetFileVersionInfoSizeW(exe.c_str(), &ignored);
    if (size == 0)
        return {};
    std::vector<unsigned char> block(size);
    if (!::GetFileVersionInfoW(exe.c_str(), 0, size, block.data()))
        return {};
    struct Translation {
        WORD language;
        WORD codePage;
    };
    Translation* translation = nullptr;
    UINT length = 0;
    if (!::VerQueryValueW(block.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translation), &length)
        || length < sizeof(Translation))
        return {};
    wchar_t key[64] = {};
    std::swprintf(key, 64, L"\\StringFileInfo\\%04x%04x\\FileVersion", translation[0].language,
                  translation[0].codePage);
    wchar_t* text = nullptr;
    if (!::VerQueryValueW(block.data(), key, reinterpret_cast<void**>(&text), &length) || !text)
        return {};
    return winshun::utf8(std::wstring(text));
}

Json manifestOf(const std::wstring& exe)
{
    const std::wstring folder = exe.substr(0, exe.find_last_of(L"\\/"));
    const auto manifest = Json::parse(readText(folder + L"\\plugin.json"));
    check(manifest.has_value(), "plugin.json 读不到或不是 JSON");
    return manifest ? *manifest : Json(Json::Object {});
}

bool hasPermission(const Json& manifest, const char* name)
{
    for (const Json& permission : manifest["permissions"].toArray()) {
        if (permission.isString() && permission.toString() == name)
            return true;
    }
    return false;
}

bool hasFileReads(const Json& manifest)
{
    for (const Json& permission : manifest["permissions"].toArray()) {
        if (permission.isObject() && permission.has("files:read"))
            return true;
    }
    return false;
}

Json settingValue(const Json& manifest, const char* key)
{
    for (const Json& setting : manifest["settings"].toArray()) {
        if (setting["key"].toString() == key)
            return setting;
    }
    return Json();
}

} // namespace

// ---------------------------------------------------------------- scenarios

static void scenarioManifest(const std::wstring& exe)
{
    const Json manifest = manifestOf(exe);
    if (!manifest.isObject())
        return;
    check(manifest["id"].toString() == "tabortao.note-search", "id 不是 tabortao.note-search");
    check(manifest["version"].toString() == NS_VERSION,
          std::string("plugin.json 的 version 是 ") + manifest["version"].toString() + "，代码里是 " NS_VERSION);
    check(exeFileVersion(exe) == NS_VERSION,
          "exe 的版本资源是 \"" + exeFileVersion(exe) + "\"，应该是 \"" NS_VERSION "\"（src/version.rc）");
    check(manifest["author"].toString() == "tabortao", "author 不是 tabortao");
    check(manifest["license"].toString() == "MIT", "license 不是 MIT");
    check(manifest["homepage"].toString() == "https://github.com/tabortao/winshun-note-search", "homepage 不对");
    check(manifest["settingsWindow"].toBool(), "没有开 settingsWindow");
    check(manifest["runtime"]["mode"].toString() == "resident", "runtime.mode 不是 resident");
    check(manifest["runtime"]["program"].toString() == "note-search.exe", "runtime.program 不对");
    check(manifest["runtime"]["sandbox"].toString() == "normal", "sandbox 不是 normal");
    check(!manifest["runtime"].has("qt"), "写了 runtime.qt（这个插件不共享宿主 Qt）");

    const std::wstring folder = exe.substr(0, exe.find_last_of(L"\\/"));
    const std::string icon = manifest["icon"].toString();
    check(!icon.empty() && icon.find(".svg") == std::string::npos, "icon 缺失或者是 SVG");
    check(::GetFileAttributesW((folder + L"\\" + winshun::wide(icon)).c_str()) != INVALID_FILE_ATTRIBUTES,
          "icon 文件不在插件文件夹里");
    check(::GetFileAttributesW((folder + L"\\README.md").c_str()) != INVALID_FILE_ATTRIBUTES,
          "插件文件夹里没有 README.md（官方 check 要求）");
    check(::GetFileAttributesW((folder + L"\\note-search.exe").c_str()) != INVALID_FILE_ATTRIBUTES,
          "插件文件夹里没有 note-search.exe");

    check(hasPermission(manifest, "network"), "权限里没有 network（思源内核 API 是本机 HTTP）");
    check(hasPermission(manifest, "processes"), "权限里没有 processes（三条 CLI、打开三家的链接都要它）");
    check(hasPermission(manifest, "ui"), "权限里没有 ui（设置窗口要它）");
    check(hasFileReads(manifest), "权限里没有 files:read");

    const Json::Array declared = manifest["settings"].toArray();
    check(declared.size() == 23, "设置项不是 23 个");
    const char* wantedKeys[] = {"siyuanOn", "siyuanUrl", "siyuanToken", "siyuanWorkspace", "siyuanCli",
                                "obsidianOn", "obsidianVault", "obsidianCli", "obsidianOutput",
                                "dinoxOn", "dinoxApp", "dinoxCli", "dinoxNode",
                                "arcmdOn", "arcmdCli", "arcmdSpace", "contentOn", "contentCli",
                                "memosOn", "memosUrl", "memosToken", "maxResults",
                                "sourceTimeoutMs"};
    for (const char* key : wantedKeys) {
        const Json setting = settingValue(manifest, key);
        check(setting.isObject(), std::string("设置里没有 ") + key);
        if (setting.isObject())
            check(setting["type"].toString() != "password",
                  std::string(key) + " 是 password，宿主不会把值写回");
    }
    check(settingValue(manifest, "maxResults")["default"].toInt(0) == 20, "maxResults 默认不是 20");
    check(settingValue(manifest, "sourceTimeoutMs")["default"].toInt(0) == 2500, "单源超时默认不是 2500");
    for (const char* key : {"siyuanOn", "obsidianOn", "dinoxOn", "arcmdOn", "contentOn", "memosOn"})
        check(settingValue(manifest, key)["default"].toBool(false), std::string(key) + " 默认不是开");

    const Json::Array commands = manifest["commands"].toArray();
    check(commands.size() == 1, "命令不是 1 个");
    if (commands.empty())
        return;
    const Json& command = commands.front();
    check(command["id"].toString() == "notes", "命令 id 不是 notes");
    std::vector<std::string> keywords;
    for (const Json& keyword : command["keyword"].toArray())
        keywords.push_back(keyword.toString());
    check(std::find(keywords.begin(), keywords.end(), "bjss") != keywords.end(), "关键字里没有 bjss");
    check(std::find(keywords.begin(), keywords.end(), "biji") != keywords.end(), "关键字里没有 biji");
    check(std::find(keywords.begin(), keywords.end(), "notes") != keywords.end(), "关键字里没有 notes");
    check(std::find(keywords.begin(), keywords.end(), "note") == keywords.end(),
          "关键字里有 note（和 888bik.obsidian-quicknote 撞了）");
    bool open = false, copy = false, copyref = false, gear = false;
    for (const Json& action : command["actions"].toArray()) {
        const std::string id = action["id"].toString();
        if (id == "open")
            open = true;
        else if (id == "copy")
            copy = true;
        else if (id == "copyref")
            copyref = true;
        else if (id == "settings")
            gear = true;
    }
    check(open && copy && copyref, "清单缺 open / copy / copyref 动作");
    check(gear, "清单缺 settings 动作");
    check(!command["ai"]["description"].toString().empty(), "命令没有 ai.description");
    check(command["cache"]["seconds"].toInt(0) > 0, "没有 cache.seconds");
}

// 触发词：bjss / biji / notes 三种写法；notebook、notes、note 等不该触发。
static void scenarioTriggers(const std::wstring& exe)
{
    const Json manifest = manifestOf(exe);
    if (!manifest.isObject() || manifest["commands"].toArray().empty())
        return;
    struct Rule {
        std::wregex regex;
        int min;
        int max;
    };
    std::vector<Rule> rules;
    for (const Json& trigger : manifest["commands"].toArray().front()["triggers"].toArray()) {
        const std::string source = trigger["regex"].toString();
        if (source.empty())
            continue;
        try {
            rules.push_back({std::wregex(winshun::wide(source)), static_cast<int>(trigger["minLength"].toInt(0)),
                             static_cast<int>(trigger["maxLength"].toInt(1000))});
        } catch (const std::regex_error&) {
            check(false, "正则编译不了：" + source);
        }
    }
    check(rules.size() == 3, "正则触发不是三条（bjss / biji / notes 各一条）");
    auto hits = [&rules](const std::wstring& text) {
        for (const Rule& rule : rules) {
            const int length = static_cast<int>(text.size());
            if (length < rule.min || length > rule.max)
                continue;
            if (std::regex_match(text, rule.regex))
                return true;
        }
        return false;
    };
    // 正例：空格、冒号、紧跟中文三种写法
    check(hits(L"bjss 项目管理"), "bjss 项目管理 不触发");
    check(hits(L"bjss项目管理"), "bjss项目管理 不触发");
    check(hits(L"bjss:项目管理"), "bjss:项目管理 不触发");
    check(hits(L"biji 项目管理"), "biji 项目管理 不触发");
    check(hits(L"biji项目管理"), "biji项目管理 不触发");
    check(hits(L"notes 项目管理"), "notes 项目管理 不触发");
    check(hits(L"notes项目管理"), "notes项目管理 不触发");
    check(hits(L"notes:项目管理"), "notes:项目管理 不触发");
    check(hits(L"bjss PM plan"), "bjss PM plan 不触发");
    // 反例：长的、紧贴字母的、单独的
    check(!hits(L"notebook"), "notebook 误触发");
    check(!hits(L"notes"), "单独的 notes 触发了（应该只给提示行）");
    check(!hits(L"notepad"), "notepad 误触发");
    check(!hits(L"notenote"), "notenote 误触发");
    check(!hits(L"note"), "note 误触发（那是别的插件的关键字）");
    check(!hits(L"noteapi"), "noteapi 误触发");
    check(!hits(L"noteapi项目管理"), "noteapi项目管理 误触发");
    check(!hits(L"notesapi"), "notesapi 误触发");
    check(!hits(L"notesx"), "notesx 误触发");
    check(!hits(L"bjss"), "单独的 bjss 触发了（应该只给提示行）");
    check(!hits(L"bjssx"), "bjssx 误触发");
    check(!hits(L"bjssx项目管理"), "bjssx项目管理 误触发");
    check(!hits(L"bijix"), "bijix 误触发");
    check(!hits(L"notebook项目管理"), "notebook项目管理 误触发");
    check(!hits(L"x bjss 项目管理"), "x bjss 项目管理 误触发");
}

// 文本处理：plain（去标记/实体）/ head（按字符边界截断）/ when / utcToLocal / hasCjk。
static void scenarioText(const std::wstring&)
{
    check(ns::trim("  a  ") == "a", "trim 不对");
    check(ns::compact("a" "\n" "\n" " b" "\t" "c") == "a b c", "compact 没有把换行和连续空格并成一个空格");
    check(ns::plain("项目<mark>管理</mark> 第一步") == "项目管理 第一步", "plain 没有去掉 <mark>");
    check(ns::plain("A &amp; B &#20320;") == "A & B 你", "plain 没有还原实体");
    check(ns::head("中文字符串", 2) == "中文…", "head 没有按字符边界截断");
    check(ns::head("abc", 10) == "abc", "head 把短字符串截了");
    check(ns::when("20261210093000") == "2026-12-10 09:30", "when 没把思源的时间串转成日期");
    check(ns::when("nope").empty(), "when 把认不出的时间串显示坏了");
    const std::string local = ns::utcToLocal("2026-07-14 05:19:33.919Z");
    check(local.size() == 16 && local[4] == '-' && local[10] == ' ' && local[13] == ':',
          "utcToLocal 的格式不是 YYYY-MM-DD HH:MM");
    check(ns::utcToLocal("").empty(), "utcToLocal 把空串变成了时间");
    check(ns::hasCjk("项目管理") && !ns::hasCjk("project"), "hasCjk 认错了");
    check(ns::fileTimeLocal(0).empty() || true, "fileTimeLocal 崩了");
}

// 合并：按来源分组（思源 → Obsidian → Dinox）、组内按时间倒序、标题+路径去重、最后按条数裁剪。
static void scenarioMerge(const std::wstring&)
{
    auto hit = [](const char* source, const char* title, const char* path, const char* time) {
        ns::Hit value;
        value.source = source;
        value.id = std::string(source) + ":" + title;
        value.title = title;
        value.path = path;
        value.sortKey = time;
        value.updated = time;
        return value;
    };
    ns::Outcome siyuan;
    siyuan.source = ns::SIYUAN;
    siyuan.ok = true;
    siyuan.hits = {hit(ns::SIYUAN, "共享标题", "/工作/共享", "2026-12-10 09:30"),
                   hit(ns::SIYUAN, "旧笔记", "/读书/旧", "2025-01-01 08:00")};
    ns::Outcome obsidian;
    obsidian.source = ns::OBSIDIAN;
    obsidian.ok = true;
    obsidian.hits = {hit(ns::OBSIDIAN, "共享标题", "/工作/共享", "2026-12-11 10:00"),
                     hit(ns::OBSIDIAN, "计划", "notes/Plan.md", "2026-12-12 11:00"),
                     hit(ns::OBSIDIAN, "没有时间", "notes/NoTime.md", "")};
    ns::Outcome dinox;
    dinox.source = ns::DINOX;
    dinox.ok = true;
    dinox.hits = {hit(ns::DINOX, "Dinox 笔记", "Projects", "2026-12-09 08:00")};

    const std::vector<ns::Hit> rows = ns::merge({siyuan, obsidian, dinox}, 100);
    check(rows.size() == 5, "去重后不是 5 条（期望 2+3+1 里去掉 1 条重复）");
    if (rows.size() >= 5) {
        check(rows[0].source == ns::SIYUAN && rows[1].source == ns::SIYUAN, "思源没有排在前面");
        check(rows[0].title == "共享标题" && rows[1].title == "旧笔记", "思源组内没有按时间倒序");
        check(rows[2].source == ns::OBSIDIAN && rows[2].title == "计划", "Obsidian 组内没按时间倒序");
        check(rows[3].source == ns::OBSIDIAN && rows[3].title == "没有时间", "没有时间的条目没有排在组内最后");
        check(rows[4].source == ns::DINOX, "Dinox 没有排在最后");
    }
    const std::vector<ns::Hit> cut = ns::merge({siyuan, obsidian, dinox}, 3);
    check(cut.size() == 3, "maxResults 没有裁到 3 条");

    // 同一来源里的重复不是重复：同一篇文档里两段一模一样的文字、Dinox 同一个文件夹里
    // 两个同名笔记，都要各占一行。
    ns::Outcome repeats;
    repeats.source = ns::SIYUAN;
    repeats.ok = true;
    repeats.hits = {hit(ns::SIYUAN, "同样的一句话", "/同一篇文档", "2026-12-10 09:30"),
                    hit(ns::SIYUAN, "同样的一句话", "/同一篇文档", "2026-12-10 09:30")};
    check(ns::merge({repeats}, 100).size() == 2, "同一来源里的两条一样的命中被当成重复去掉了");
    ns::Outcome sameTitles;
    sameTitles.source = ns::DINOX;
    sameTitles.ok = true;
    sameTitles.hits = {hit(ns::DINOX, "同名笔记", "Projects", "2026-12-10 09:30"),
                       hit(ns::DINOX, "同名笔记", "Projects", "2026-12-09 09:30")};
    check(ns::merge({sameTitles}, 100).size() == 2, "Dinox 同一个文件夹里的同名笔记被去重了");

    // 关掉的来源不出现
    obsidian.enabled = false;
    const std::vector<ns::Hit> noObsidian = ns::merge({siyuan, obsidian, dinox}, 100);
    for (const ns::Hit& row : noObsidian)
        check(row.source != ns::OBSIDIAN, "关掉 Obsidian 之后还有它的行");
}

static void scenarioProtocol(const std::wstring& exe)
{
    Run run;
    if (!run.up(exe, settings()))
        return;
    check(run.result["protocolVersion"].toString() == "1", "initialize 没有回报 protocolVersion 1");
    check(run.result["name"].toString() == "笔记搜索", "initialize 的 name 不对");
    run.close();
}

static void scenarioHint(const std::wstring& exe)
{
    Run run;
    if (!run.up(exe, settings()))
        return;
    if (!run.query("", "keyword", "", 200, "bjss"))
        return;
    check(run.items().size() == 1, "空关键词不该有多行");
    if (!run.items().empty()) {
        check(run.items().front()["valid"].toBool(true) == false, "空关键词的提示行不是 valid:false");
        check(anyTitle(run.items(), "先打关键词"), "没有「先打关键词」的提示");
    }
    run.close();
}

// 三个来源都正常：六条结果，按 思源 → Obsidian → Dinox 分组，参数传对了。
static void scenarioSources(const std::wstring& exe)
{
    stubModes("ok", "ok", "ok");
    Run run;
    if (!run.up(exe, settings()))
        return;
    const std::string keyword = "项目管理";
    if (!run.query(keyword, "keyword"))
        return;
    const Json::Array& items = run.items();
    for (const Json& item : items)
        std::printf("      %s | %s\n", itemText(item, "title").c_str(), itemText(item, "subtitle").c_str());
    check(sourceRows(items) == 6, "结果不是 6 条（每源 2 条）");
    check(items.size() == 10, "末尾没有设置行");
    if (items.size() >= 10) {
        check(itemText(items.front(), "title").rfind("[思源] ", 0) == 0, "第一条不是 [思源]");
        check(itemText(items[2], "title").rfind("[Obsidian] ", 0) == 0, "第三条不是 [Obsidian]");
        check(itemText(items[4], "title").rfind("[Dinox] ", 0) == 0, "第五条不是 [Dinox]");
        check(itemText(items[1], "title").rfind("[思源] ", 0) == 0, "思源没有占前两条");
        check(itemText(items[5], "title").rfind("[Dinox] ", 0) == 0, "Dinox 没有占后两条");
        check(itemText(items[9], "title").find("设置") != std::string::npos, "最后一行不是设置入口");
    }
    // 思源：<mark> 去掉；组内按时间倒序（2026-12-10 在 2025-01-01 之前）
    check(anyTitle(items, "[思源] 项目管理 的第一步"), "思源的命中文本里还留着 <mark>");
    check(anySubtitle(items, "项目管理手册"), "思源的副标题里没有文档名");
    check(anySubtitle(items, "2026-12-10 09:30"), "思源的副标题里没有更新时间");
    // Obsidian：副标题有仓库，标题是笔记名
    check(anyTitle(items, "[Obsidian] Plan"), "Obsidian 的标题不是笔记名");
    check(anySubtitle(items, "TestVault"), "Obsidian 的副标题里没有仓库名");
    // Dinox：UTC 换算成本机时间，标题是笔记标题
    check(anyTitle(items, "[Dinox] Project plan"), "Dinox 的标题不对");
    check(anySubtitle(items, "Projects"), "Dinox 的副标题里没有文件夹");

    const std::string args = stubArgs();
    std::printf("      stub 收到的参数：\n%s", args.c_str());
    check(args.find("siyuan: search -w ") != std::string::npos && args.find("-f json -s ") != std::string::npos
              && args.find("-- 项目管理") != std::string::npos,
          "思源命令行的参数不对（选项在前、关键词在 -- 之后）");
    check(args.find("obsidian: vault=TestVault search:context query=项目管理 format=json limit=") != std::string::npos,
          "Obsidian 的参数不对（vault= 要在最前、format=json 在命令名之后）");
    check(args.find("dinox: note search --format json --limit ") != std::string::npos
              && args.find("-- 项目管理") != std::string::npos,
          "dino 的参数不对（选项在前、关键词在 -- 之后）");
    check(args.find("--select") == std::string::npos, "给 dino 传了 --select（3.5.2 会把字段滤掉）");

    // 详情面板：带着来源与正文
    const auto details = run.host.call("details",
                                       Json(Json::Object {{"item", items.front()}, {"text", keyword}}), 5000);
    check(details.has_value(), "details 没有回答");
    if (details) {
        const std::string text = (*details)["text"].toString();
        check(text.find("来源：思源") != std::string::npos, "详情里没有来源");
        check(text.find("项目管理") != std::string::npos, "详情里没有正文");
    }
    run.close();
}

// 文件内容：Win顺 自带的内容索引搜索（ws.exe grep --json），复用假的 ws。
static void scenarioContent(const std::wstring& exe)
{
    const Json value = settings({{"contentOn", Json(true)}, {"contentCli", Json(winshun::utf8(stubExe()))},
                                 {"siyuanOn", Json(false)}, {"obsidianOn", Json(false)},
                                 {"dinoxOn", Json(false)}, {"memosOn", Json(false)}});
    const fc::Test probe = fc::test(value);
    check(probe.api.ok, "文件内容 测试连接失败：" + probe.api.error);
    check(probe.api.detail.find("0.99.14") != std::string::npos, "文件内容 测试连接没读到 Win顺 版本");
    check(probe.api.detail.find("1 个文件") != std::string::npos, "文件内容 测试连接没读到内容索引文件数");

    stubModes("ok", "ok", "ok", "ok", "ok");
    Run run;
    if (!run.up(exe, value))
        return;
    if (run.query("项目管理")) {
        const Json::Array& items = run.items();
        check(sourceRows(items) == 2, "文件内容结果不是 2 条");
        check(anyTitle(items, "[文件内容] 项目计划"), "文件内容标题没有用文件名");
        check(anyTitle(items, "[文件内容] 报告"), "文件内容第二条标题不对");
        check(anySubtitle(items, "第 12 行"), "文件内容副标题里没有行号");
        check(anySubtitle(items, "第 3 页"), "文件内容副标题里没有页码");
        const std::string args = stubArgs();
        std::printf("      stub 收到的参数：\n%s", args.c_str());
        check(args.find("content: grep --json -n 4 -- 项目管理") != std::string::npos,
              "ws grep 的参数不对（每源上限应为 4）");
        const Json* plan = nullptr;
        for (const Json& item : items) {
            if (itemText(item, "title") == "[文件内容] 项目计划")
                plan = &item;
        }
        check(plan != nullptr, "找不到 项目计划.md 的结果");
        if (plan) {
            Json effects = run.action(*plan, "copy");
            const std::string copied = effects["effects"].toArray().empty()
                ? std::string()
                : effects["effects"].toArray().front()["text"].toString();
            check(copied.find("项目管理的第一步") != std::string::npos, "Ctrl+Enter 没有复制文件内容");
            effects = run.action(*plan, "copyref");
            const std::string reference = effects["effects"].toArray().empty()
                ? std::string()
                : effects["effects"].toArray().front()["text"].toString();
            check(reference == "C:\\Temp\\docs\\项目计划.md", "Shift+Enter 没有复制文件路径");
            effects = run.action(*plan, "open");
            bool opened = false;
            for (const Json& effect : effects["effects"].toArray())
                opened = opened || (effect["type"].toString() == "open"
                                    && effect["path"].toString() == "C:\\Temp\\docs\\项目计划.md");
            check(opened, "Enter 没有打开本地文件");
        }
    }
    run.close();

    stubModes("ok", "ok", "ok", "ok", "fail");
    Run bad;
    if (bad.up(exe, value) && bad.query("项目管理")) {
        const Json::Array& items = bad.items();
        check(sourceRows(items) == 0, "文件内容失败时还有结果行");
        check(anyTitle(items, "文件内容 这次没搜成"), "文件内容失败时没有失败提示");
    }
    bad.close();
}

// 渐进式：思源答得快、Dinox 故意慢。慢源还没回来时先推的行里就该有思源，
// 用户不必等最慢的那一处才看到东西。
static void scenarioProgressive(const std::wstring& exe)
{
    const Json value = settings({{"sourceTimeoutMs", Json(700)}, {"siyuanOn", Json(true)},
                                 {"obsidianOn", Json(false)}, {"dinoxOn", Json(true)},
                                 {"memosOn", Json(false)}});
    stubModes("ok", "ok", "slow");
    Run run;
    if (!run.up(exe, value))
        return;
    if (run.query("项目管理")) {
        check(!run.host.partialRows.empty(), "没有 query/partial：慢源把快源一起拖住了");
        int withSiyuan = 0;
        for (const Json& rows : run.host.partialRows) {
            for (const Json& item : rows.toArray()) {
                if (itemText(item, "title").rfind("[思源] ", 0) == 0)
                    ++withSiyuan;
            }
        }
        check(withSiyuan > 0, "先推出来的行里没有思源的结果");
        const Json::Array& items = run.items();
        check(sourceRows(items) == 2, "最终结果不是思源的 2 条");
        check(anyTitle(items, "Dinox 这次没搜成"), "慢源超时后没有失败提示");
    }
    run.close();
}

// Obsidian 没启动：命令行回「unable to find Obsidian」，这一源到此为止——
// 不换命令、不换 Obsidian.exe、不再重试。
static void scenarioObsidianClosed(const std::wstring& exe)
{
    const Json value = settings({{"siyuanOn", Json(false)}, {"dinoxOn", Json(false)},
                                 {"memosOn", Json(false)}, {"obsidianOn", Json(true)}});
    stubModes("ok", "closed", "ok");
    Run run;
    if (!run.up(exe, value))
        return;
    if (run.query("项目管理")) {
        check(anyTitle(run.items(), "Obsidian 这次没搜成：Obsidian 没有启动"),
              "没有「Obsidian 没有启动」的失败行");
        const std::string args = stubArgs();
        int calls = 0;
        for (std::size_t at = args.find("obsidian: "); at != std::string::npos; at = args.find("obsidian: ", at + 1))
            ++calls;
        check(calls == 1, "Obsidian 没启动时还在重试命令行（调用了 " + std::to_string(calls) + " 次）");
    }
    run.close();
}

// ArcMD：走 arcmd 命令行（stub-cli 假 CLI），覆盖全空间、指定空间、打开/复制与失败。
static void scenarioArcmd(const std::wstring& exe)
{
    const Json value = settings({{"arcmdOn", Json(true)}, {"arcmdCli", Json(winshun::utf8(stubExe()))},
                                 {"arcmdSpace", Json("")}, {"siyuanOn", Json(false)},
                                 {"obsidianOn", Json(false)}, {"dinoxOn", Json(false)}, {"memosOn", Json(false)}});

    const ac::Test probe = ac::test(value);
    check(probe.api.ok, "ArcMD 测试连接失败：" + probe.api.error);
    check(probe.api.detail.find("0.9.5") != std::string::npos, "ArcMD 测试连接没读到版本");
    check(probe.api.detail.find("2 个空间") != std::string::npos, "ArcMD 测试连接没读到空间数");

    stubModes("ok", "ok", "ok", "ok");
    Run run;
    if (!run.up(exe, value))
        return;
    if (run.query("项目管理")) {
        const Json::Array& items = run.items();
        check(sourceRows(items) == 4, "ArcMD 结果不是 4 条（两个空间各 2 篇）");
        check(anyTitle(items, "[ArcMD] 项目计划"), "ArcMD 的标题没有取到括号里的标题");
        check(anyTitle(items, "[ArcMD] 旧项目"), "ArcMD 第二篇的标题不对");
        check(anySubtitle(items, "Personal"), "ArcMD 的副标题里没有 Personal 空间");
        check(anySubtitle(items, "外部空间"), "ArcMD 的副标题里没有外部空间");
        const std::string args = stubArgs();
        std::printf("      stub 收到的参数：\n%s", args.c_str());
        check(args.find("arcmd: space=Personal search query=项目管理 limit=4 -json") != std::string::npos,
              "ArcMD 在 Personal 空间的参数不对（或每源上限不是 4）");
        check(args.find("arcmd: space=外部空间 search query=项目管理 limit=4 -json") != std::string::npos,
              "ArcMD 没有搜外部空间");

        const Json* plan = nullptr;
        for (const Json& item : items) {
            if (itemText(item, "title") == "[ArcMD] 项目计划"
                && itemText(item, "subtitle").find("Personal") != std::string::npos)
                plan = &item;
        }
        check(plan != nullptr, "找不到 Personal 空间的 ArcMD 结果");
        if (plan) {
            Json effects = run.action(*plan, "copy");
            const std::string copied = effects["effects"].toArray().empty()
                ? std::string()
                : effects["effects"].toArray().front()["text"].toString();
            check(copied.find("项目管理的第一步") != std::string::npos, "Ctrl+Enter 没有复制 ArcMD 命中的正文");
            effects = run.action(*plan, "copyref");
            const std::string reference = effects["effects"].toArray().empty()
                ? std::string()
                : effects["effects"].toArray().front()["text"].toString();
            check(reference == "[[项目计划]]", "Shift+Enter 没有复制 ArcMD 的双链引用");
            effects = run.action(*plan, "open");
            bool hid = false;
            for (const Json& effect : effects["effects"].toArray())
                hid = hid || effect["type"].toString() == "hide";
            check(hid, "ArcMD 的 Enter 没有走 arcmd open");
            check(stubArgs().find("arcmd: space=Personal open file=笔记/计划.md") != std::string::npos,
                  "ArcMD 的 open 参数不对");
        }

        // 同一进程里再搜一次：空间列表该来自两分钟的缓存，不再起一次 arcmd。
        if (run.query("项目管理")) {
            const std::string secondArgs = stubArgs();
            int spacesCalls = 0;
            for (std::size_t at = secondArgs.find("arcmd: spaces"); at != std::string::npos;
                 at = secondArgs.find("arcmd: spaces", at + 1))
                ++spacesCalls;
            check(spacesCalls == 1, "第二次搜索又读了 ArcMD 空间列表（" + std::to_string(spacesCalls) + " 次）");
        }
    }
    run.close();

    const Json oneValue = settings({{"arcmdOn", Json(true)}, {"arcmdCli", Json(winshun::utf8(stubExe()))},
                                     {"arcmdSpace", Json("外部空间")}, {"siyuanOn", Json(false)},
                                     {"obsidianOn", Json(false)}, {"dinoxOn", Json(false)},
                                     {"memosOn", Json(false)}});
    stubModes("ok", "ok", "ok", "ok");
    Run one;
    if (one.up(exe, oneValue) && one.query("项目管理")) {
        const Json::Array& items = one.items();
        check(sourceRows(items) == 2, "指定 ArcMD 空间后结果不是 2 条");
        check(anySubtitle(items, "外部空间"), "指定空间的结果里没有外部空间");
        check(!anySubtitle(items, "Personal"), "指定空间后还搜了 Personal");
        if (anySubtitle(items, "外部空间"))
            check(anySubtitle(items, "外部空间") && stubArgs().find("space=Personal search") == std::string::npos,
                  "指定空间后仍调用了 Personal 的搜索");
    }
    one.close();

    stubModes("ok", "ok", "ok", "fail");
    Run bad;
    if (bad.up(exe, value) && bad.query("项目管理")) {
        const Json::Array& items = bad.items();
        check(sourceRows(items) == 0, "ArcMD 失败时还有结果行");
        check(anyTitle(items, "ArcMD 这次没搜成"), "ArcMD 失败时没有失败提示");
    }
    bad.close();
}

// Memos：REST API（Bearer 令牌 + CEL filter），假的 Memos 在 127.0.0.1 上。
static void scenarioMemos(const std::wstring& exe)
{
    MemosStub memos;
    if (!memos.start()) {
        check(false, "假 Memos 起不来");
        return;
    }
    const Json value = settings({{"memosOn", Json(true)}, {"memosUrl", Json(memos.base() + "/")},
                                 {"memosToken", Json("memos_pat_test")}, {"siyuanOn", Json(false)},
                                 {"obsidianOn", Json(false)}, {"dinoxOn", Json(false)}});

    const mm::Test probe = mm::test(value);
    check(probe.api.ok, "Memos 测试连接失败：" + probe.api.error);
    check(probe.api.detail.find("0.31.0") != std::string::npos, "Memos 测试连接没读到版本");
    check(probe.api.detail.find("Tester") != std::string::npos, "Memos 测试连接没读到实例管理员名");

    Run run;
    if (!run.up(exe, value)) {
        memos.close();
        return;
    }
    if (run.query("项目管理")) {
        const Json::Array& items = run.items();
        check(sourceRows(items) == 2, "Memos 结果不是 2 条");
        check(anyTitle(items, "[Memos] 项目管理备忘"), "Memos 的标题没有取正文首行/去掉 #");
        check(anyTitle(items, "[Memos] 旧的一条 项目管理"), "Memos 第二条的标题不对");
        check(anySubtitle(items, "工作/项目"), "Memos 的副标题里没有叶子标签");
        const std::string req = memos.lastRequest;
        check(req.find("Authorization: Bearer memos_pat_test") != std::string::npos,
              "Memos 请求没有带 Bearer 令牌");
        check(req.find("GET /api/v1/memos?pageSize=4&filter=") != std::string::npos,
              "Memos 的请求路径或 pageSize 不对（每源上限应为 4）");
        check(req.find("content.contains") != std::string::npos, "Memos 的 filter 里没有 content.contains");
        check(req.find("%E9%A1%B9%E7%9B%AE%E7%AE%A1%E7%90%86") != std::string::npos,
              "Memos 的 filter 里没有 URL 编码后的关键词");

        if (!items.empty()) {
            const Json& hit = items.front();
            Json effects = run.action(hit, "open");
            bool opened = false;
            for (const Json& effect : effects["effects"].toArray())
                opened = opened || effect["url"].toString() == memos.base() + "/memos/uid-1";
            check(opened, "Memos 的 Enter 没有打开 <地址>/memos/<uid>");
            effects = run.action(hit, "copyref");
            const std::string link = effects["effects"].toArray().empty()
                ? std::string()
                : effects["effects"].toArray().front()["text"].toString();
            check(link == memos.base() + "/memos/uid-1", "Shift+Enter 没有复制 Memos 链接");
            effects = run.action(hit, "copy");
            const std::string copied = effects["effects"].toArray().empty()
                ? std::string()
                : effects["effects"].toArray().front()["text"].toString();
            check(copied.find("第一条") != std::string::npos, "Ctrl+Enter 没有复制 Memos 正文");
        }
    }

    memos.status = 401;
    if (run.query("项目管理")) {
        const Json::Array& items = run.items();
        check(sourceRows(items) == 0, "Memos 令牌错时还有结果行");
        check(anyTitle(items, "Memos 的访问令牌不对"), "Memos 令牌错时没有说清原因");
    }
    run.close();
    memos.close();
}

// 内核直接给出命中：走 API，笔记本名来自 lsNotebooks。
static void scenarioKernel(const std::wstring& exe)
{
    stubModes("ok", "ok", "ok");
    HttpStub kernel;
    if (!kernel.start(true)) {
        check(false, "假内核起不来");
        return;
    }
    Run run;
    if (!run.up(exe, settings({{"siyuanUrl", Json(kernel.base())}, {"obsidianOn", Json(false)},
                               {"dinoxOn", Json(false)}}))) {
        kernel.close();
        return;
    }
    if (run.query("项目管理")) {
        const Json::Array& items = run.items();
        check(sourceRows(items) == 1, "内核命中没有变成 1 条结果");
        if (!items.empty()) {
            check(items.front()["data"]["backend"].toString() == "api", "内核命中不是走 API");
            check(itemText(items.front(), "title") == "[思源] 内核直接给的命中", "内核命中的标题不对");
            check(itemText(items.front(), "subtitle").find("卡片盒") != std::string::npos,
                  "内核命中的副标题里没有笔记本名（lsNotebooks 没用上）");
            check(itemText(items.front(), "subtitle").find("2026-12-01 08:00") != std::string::npos,
                  "内核命中的副标题里没有时间");
        }
    }
    run.close();
    kernel.close();
}

// 内核说 0 条、关键词是中文：再用 siyuan.exe 确认一次，不轻信空结果。
static void scenarioKernelZero(const std::wstring& exe)
{
    stubModes("ok", "ok", "ok");
    HttpStub kernel;
    if (!kernel.start(false)) {
        check(false, "假内核起不来");
        return;
    }
    Run run;
    if (!run.up(exe, settings({{"siyuanUrl", Json(kernel.base())}, {"obsidianOn", Json(false)},
                               {"dinoxOn", Json(false)}}))) {
        kernel.close();
        return;
    }
    if (run.query("项目管理")) {
        const Json::Array& items = run.items();
        check(sourceRows(items) == 2, "内核空结果之后没有再用命令行确认");
        for (const Json& item : items) {
            if (itemText(item, "title").rfind("[", 0) != 0)
                continue;
            check(item["data"]["backend"].toString() == "cli", "命令行确认的结果没有标成 cli");
        }
    }
    run.close();
    kernel.close();
}

// 关键词以 - 开头：三条命令行都要把它当「参数」，不是「选项」。
static void scenarioDashKeyword(const std::wstring& exe)
{
    stubModes("ok", "ok", "ok");
    Run run;
    if (!run.up(exe, settings()))
        return;
    if (!run.query("-卡片", "keyword")) {
        run.close();
        return;
    }
    const Json::Array& items = run.items();
    check(sourceRows(items) == 6, "-卡片 的结果不是 6 条（某个来源把它当成了选项）");
    check(!anyTitle(items, "这次没搜成"), "前导减号的关键词被当成了命令行选项");
    const std::string args = stubArgs();
    std::printf("      stub 收到的参数：\n%s", args.c_str());
    check(args.find("siyuan: search -w ") != std::string::npos && args.find("-- -卡片") != std::string::npos,
          "思源的搜索词没有放在 -- 之后");
    check(args.find("dinox: note search --format json --limit ") != std::string::npos
              && args.find("--limit 4 -- -卡片") != std::string::npos,
          "dino 的搜索词没有放在 -- 之后");
    check(args.find("query=-卡片") != std::string::npos,
          "Obsidian 的搜索词不是 query=… 形式（那边用 kv，本来就不会被当成选项）");
    run.close();
}

// 从本机 conf.json 读到的 token 只能发给本机内核；远程地址要用户自己填。
static void scenarioLocalToken(const std::wstring&)
{
    struct Case {
        const char* base;
        bool allowed;
    };
    const Case cases[] = {
        {"http://127.0.0.1:6806", true},      {"http://127.0.0.2:6806", true},
        {"http://localhost:6806", true},      {"http://[::1]:6806", true},
        {"http://192.168.1.20:6806", false},  {"http://10.0.0.5:6806", false},
        {"http://notes.example.com", false},  {"https://notes.example.com", false},
        {"http://127.evil.example:6806", false}, // 名字，不是地址
    };
    for (const Case& c : cases)
        check(sy::tokenAllowedFor(c.base) == c.allowed, std::string("token 该不该发弄错了：") + c.base);

    // 端到端：测试用的工作空间里放一份 conf.json，看 build() 怎么处理。
    const std::wstring confDir = tempDir() + L"\\conf";
    ::CreateDirectoryW(confDir.c_str(), nullptr);
    writeFile(confDir + L"\\conf.json", "{\"api\":{\"token\":\"local-secret\"}}");

    const sy::Test onLocal = sy::test(settings({{"siyuanUrl", Json("http://127.0.0.1:1")}, {"siyuanToken", Json("")}}));
    check(onLocal.conn.token == "local-secret", "本机地址没有拿到 conf.json 里的 token");
    check(!onLocal.conn.localTokenWithheld, "本机地址不该标记成「没有发送」");

    const sy::Test onRemote =
        sy::test(settings({{"siyuanUrl", Json("http://10.255.255.1:6806")}, {"siyuanToken", Json("")}}));
    check(onRemote.conn.token.empty(), "本机 conf.json 的 token 被发给了别的地址");
    check(onRemote.conn.localTokenWithheld, "远程地址没有标记「本机 token 未发送」");
    check(onRemote.api.error.find("没有发送") != std::string::npos, "这时的错误没说明 token 为什么没发");

    const sy::Test onTyped =
        sy::test(settings({{"siyuanUrl", Json("http://10.255.255.1:6806")}, {"siyuanToken", Json("remote-token")}}));
    check(onTyped.conn.token == "remote-token", "手填的 token 没有保留");
}

// 设置窗口的线程和搜索线程共用三个连接缓存：这里真的并发读一遍。
static void scenarioCacheThreads(const std::wstring&)
{
    stubModes("ok", "ok", "ok");
    const Json value = settings();
    std::atomic_int bad{0};
    std::vector<std::thread> workers;
    for (int t = 0; t < 4; ++t) {
        workers.emplace_back([&value, &bad, t] {
            for (int i = 0; i < 8; ++i) {
                const bool refresh = i == 0; // 每个线程一定要撞一次「重建」
                if (sy::connection(value, refresh).cli.empty())
                    ++bad;
                if (!ob::connection(value, refresh).hasCli())
                    ++bad;
                if (!dx::locate(value, refresh).ok())
                    ++bad;
                (void)t;
            }
        });
    }
    for (std::thread& worker : workers)
        worker.join();
    check(bad.load() == 0, "并发取缓存时有的线程拿到了空结果");
    std::printf("      4 个线程 × 8 轮，三个缓存都没有拿到空结果\n");
}

// 一个来源失败：其余照常，末尾有可执行的提示；全部失败：只有提示行。
static void scenarioPartial(const std::wstring& exe)
{
    stubModes("ok", "fail", "ok");
    Run run;
    if (!run.up(exe, settings()))
        return;
    if (!run.query("项目管理")) {
        run.close();
        return;
    }
    const Json::Array& items = run.items();
    check(sourceRows(items) == 4, "一个来源失败时结果不是 4 条（思源 2 + Dinox 2）");
    check(anyTitle(items, "Obsidian 这次没搜成"), "没有 Obsidian 的失败提示行");
    check(anyTitle(items, "已关闭 Obsidian") == false, "没有关掉的来源却出现了「已关闭」");
    bool failInvalid = false;
    for (const Json& item : items) {
        if (itemText(item, "title").find("Obsidian 这次没搜成") != std::string::npos)
            failInvalid = item["valid"].toBool(true) == false;
    }
    check(failInvalid, "失败行不是 valid:false");
    if (!items.empty())
        check(itemText(items.back(), "title").find("设置") != std::string::npos, "失败之后末尾没有设置入口");

    stubModes("fail", "fail", "fail");
    Run all;
    if (all.up(exe, settings()) && all.query("项目管理")) {
        const Json::Array& rows = all.items();
        check(sourceRows(rows) == 0, "全部失败时还有结果行");
        check(anyTitle(rows, "思源 这次没搜成") && anyTitle(rows, "Obsidian 这次没搜成")
                  && anyTitle(rows, "Dinox 这次没搜成"),
              "全部失败时没有分别说明三个来源");
        check(itemText(rows.back(), "title").find("设置") != std::string::npos, "全部失败之后末尾没有设置入口");
    }
    all.close();
    run.close();
}

// Obsidian 说「没有匹配」：这是 0 条，不是失败。CLI 的原话是 `No matches found.`
// （纯文本、退出码 0），以前会被当成坏输出，列表里多一行「Obsidian 这次没搜成」。
static void scenarioObsidianNoMatch(const std::wstring& exe)
{
    stubModes("ok", "nomatch", "ok");
    Run run;
    if (!run.up(exe, settings()))
        return;
    if (!run.query("项目管理")) {
        run.close();
        return;
    }
    const Json::Array& items = run.items();
    int obsidian = 0, siyuan = 0, dinox = 0;
    for (const Json& item : items) {
        const std::string title = itemText(item, "title");
        if (title.rfind("[思源] ", 0) == 0)
            ++siyuan;
        else if (title.rfind("[Obsidian] ", 0) == 0)
            ++obsidian;
        else if (title.rfind("[Dinox] ", 0) == 0)
            ++dinox;
    }
    check(obsidian == 0, "Obsidian 无匹配时不该有结果行");
    check(siyuan == 2 && dinox == 2, "其余两源的结果被 Obsidian 的无匹配影响了");
    check(!anyTitle(items, "Obsidian 这次没搜成"), "无匹配被当成了失败");
    check(!anyTitle(items, "已关闭 Obsidian"), "无匹配不该显示成「已关闭」");
    const std::string args = stubArgs();
    int calls = 0;
    for (std::size_t at = 0; (at = args.find("obsidian: ", at)) != std::string::npos; at += 10)
        ++calls;
    check(calls == 1, "无匹配时又用 search 重试了一次");
    run.close();
}

// 关掉一个来源：只剩另两源，末尾说清「已关闭」。
static void scenarioDisabled(const std::wstring& exe)
{
    stubModes("ok", "ok", "ok");
    Run run;
    if (!run.up(exe, settings({{"obsidianOn", Json(false)}})))
        return;
    if (!run.query("项目管理")) {
        run.close();
        return;
    }
    const Json::Array& items = run.items();
    check(sourceRows(items) == 4, "关掉 Obsidian 之后结果不是 4 条");
    for (const Json& item : items)
        check(itemText(item, "title").find("[Obsidian] ") != 0, "关掉 Obsidian 之后还有它的结果");
    check(anyTitle(items, "已关闭 Obsidian 这一源"), "没有「已关闭 Obsidian」的提示行");
    check(itemText(items.back(), "title").find("设置") != std::string::npos, "末尾没有设置入口");
    run.close();
}

static void scenarioEmpty(const std::wstring& exe)
{
    stubModes("empty", "empty", "empty");
    Run run;
    if (!run.up(exe, settings()))
        return;
    if (!run.query("项目管理")) {
        run.close();
        return;
    }
    const Json::Array& items = run.items();
    check(sourceRows(items) == 0, "全都空的时候还有结果行");
    check(anyTitle(items, "六处都没有找到"), "没有「六处都没有找到」的提示");
    run.close();
}

// 某个来源慢：按 sourceTimeoutMs 掐掉它，别的照常。
static void scenarioTimeout(const std::wstring& exe)
{
    stubModes("ok", "ok", "slow");
    Run run;
    if (!run.up(exe, settings({{"sourceTimeoutMs", Json(600)}})))
        return;
    const auto started = std::chrono::steady_clock::now();
    if (!run.query("项目管理")) {
        run.close();
        return;
    }
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - started)
                             .count();
    check(ms < 4000, "超时没有把慢来源掐掉（查询花了 " + std::to_string(ms) + " ms）");
    const Json::Array& items = run.items();
    check(sourceRows(items) == 4, "慢来源超时后不是 4 条结果");
    check(anyTitle(items, "Dinox 这次没搜成"), "没有 Dinox 超时的提示行");
    run.close();
}

// 动作：打开 / 复制正文 / 复制引用，各按来源来。
static void scenarioActions(const std::wstring& exe)
{
    stubModes("ok", "ok", "ok");
    Run run;
    if (!run.up(exe, settings()))
        return;
    if (!run.query("项目管理")) {
        run.close();
        return;
    }
    const Json::Array items = run.items();
    if (items.size() < 7) {
        check(false, "结果不够，动作测不了");
        run.close();
        return;
    }
    const Json& siyuan = items[0];
    Json effects = run.action(siyuan, "open");
    bool opened = false;
    for (const Json& effect : effects["effects"].toArray())
        opened = opened || effect["url"].toString().rfind("siyuan://blocks/", 0) == 0;
    check(opened, "思源的 Enter 没有打开 siyuan://blocks/…");

    effects = run.action(siyuan, "copy");
    const std::string copied = effects["effects"].toArray().empty()
        ? std::string()
        : effects["effects"].toArray().front()["text"].toString();
    check(copied.find("项目管理") != std::string::npos, "Ctrl+Enter 没有复制思源正文");

    effects = run.action(siyuan, "copyref");
    const std::string reference = effects["effects"].toArray().empty()
        ? std::string()
        : effects["effects"].toArray().front()["text"].toString();
    check(reference.find("((") == 0 && reference.find("20260101000000-aaa111") != std::string::npos,
          "Shift+Enter 没有复制块引用");

    const Json& obsidian = items[2];
    effects = run.action(obsidian, "copy");
    const std::string note = effects["effects"].toArray().empty()
        ? std::string()
        : effects["effects"].toArray().front()["text"].toString();
    check(note.find("body text from the note") != std::string::npos,
          "Ctrl+Enter 没有用 Obsidian 读整篇正文");
    effects = run.action(obsidian, "copyref");
    const std::string wiki = effects["effects"].toArray().empty()
        ? std::string()
        : effects["effects"].toArray().front()["text"].toString();
    check(wiki == "[[Plan]]", "Shift+Enter 复制的不是 [[文件名]]（实际：" + wiki + "）");
    effects = run.action(obsidian, "open");
    bool hid = false;
    for (const Json& effect : effects["effects"].toArray())
        hid = hid || effect["type"].toString() == "hide";
    check(hid, "Obsidian 的 Enter 没有走 obsidian open");

    const Json& dinox = items[4];
    effects = run.action(dinox, "copyref");
    const std::string link = effects["effects"].toArray().empty()
        ? std::string()
        : effects["effects"].toArray().front()["text"].toString();
    check(link == "dinoxapp://note/details/note-1", "Shift+Enter 没有复制 dinoxapp 链接");
    effects = run.action(dinox, "copy");
    const std::string summary = effects["effects"].toArray().empty()
        ? std::string()
        : effects["effects"].toArray().front()["text"].toString();
    check(summary.find("First note body line one") != std::string::npos, "Ctrl+Enter 没有复制 Dinox 摘要");

    // 设置动作：任何一行右键都能开设置窗口
    const std::size_t before = run.host.tools.size();
    run.action(siyuan, "settings");
    Json arguments;
    check(run.host.waitTool("ui_open", arguments, 4000, before), "设置动作没有调 ui_open");
    run.close();
}

// 设置窗口：打开、保存、重置、测试连接。
// 宿主的界面树校验：每个节点都要有 type，且只认那 27 种控件；树深 <= 12、节点 <= 500、
// id 唯一（ui_update 的 patch 靠 id 找回节点）。只检查“调了 ui_open”是不够的 —— 树被拒绝时
// 窗口一个都不会开，也不报错 —— 所以这里把整棵树走一遍。
static bool checkUiTree(const Json& spec, std::string& why)
{
    static const char* kTypes[] = {"column", "row", "card", "section", "split", "tabs", "spacer",
                                   "divider", "text", "code", "badge", "banner", "progress", "kv",
                                   "image", "empty", "button", "input", "textarea", "toggle",
                                   "checkbox", "choice", "slider", "file", "folder", "settingRow",
                                   "list"};
    std::set<std::string> ids;
    int nodes = 0;

    std::function<bool(const Json&, int)> walk = [&](const Json& node, int depth) {
        if (depth > 12) {
            why = "节点树超过 12 层";
            return false;
        }
        if (!node.isObject()) {
            why = "body 里有不是对象的节点";
            return false;
        }
        const std::string type = node["type"].toString();
        if (type.empty()) {
            why = "有节点没有 type：" + node.dump().substr(0, 80);
            return false;
        }
        bool known = false;
        for (const char* t : kTypes)
            known = known || type == t;
        if (!known) {
            why = "不认识的控件 type：" + type;
            return false;
        }
        if (++nodes > 500) {
            why = "节点超过 500 个";
            return false;
        }
        const std::string id = node["id"].toString();
        if (!id.empty() && !ids.insert(id).second) {
            why = "控件 id 重复：" + id;
            return false;
        }
        if (type == "kv" && node["items"].toArray().size() > 100) {
            why = "kv 超过 100 行";
            return false;
        }
        if (type == "choice" && node["options"].toArray().size() > 200) {
            why = "choice 超过 200 个选项";
            return false;
        }
        for (const Json& child : node["children"].toArray()) {
            if (!walk(child, depth + 1))
                return false;
        }
        if (type == "tabs") {
            const Json::Array& tabs = node["tabs"].toArray();
            if (tabs.empty() || tabs.size() > 12) {
                why = "tabs 的页签数不在 1–12";
                return false;
            }
            for (const Json& tab : tabs) {
                if (!tab.isObject() || !tab["id"].isString() || !tab["title"].isString()
                    || !tab["body"].isArray()) {
                    why = "页签少了 id / title / body";
                    return false;
                }
                for (const Json& child : tab["body"].toArray()) {
                    if (!walk(child, depth + 1))
                        return false;
                }
            }
        }
        return true;
    };

    if (!spec["id"].isString() || !spec["title"].isString() || !spec["body"].isArray()) {
        why = "ui_open 少了 id / title / body";
        return false;
    }
    for (const Json& node : spec["body"].toArray()) {
        if (!walk(node, 1))
            return false;
    }
    return true;
}

static const Json* findUiNode(const Json& node, const std::string& id)
{
    if (node.isArray()) {
        for (const Json& child : node.toArray()) {
            if (const Json* found = findUiNode(child, id))
                return found;
        }
        return nullptr;
    }
    if (!node.isObject())
        return nullptr;
    if (node["id"].toString() == id)
        return &node;
    for (const Json& child : node["children"].toArray()) {
        if (const Json* found = findUiNode(child, id))
            return found;
    }
    for (const Json& child : node["body"].toArray()) {
        if (const Json* found = findUiNode(child, id))
            return found;
    }
    for (const Json& tab : node["tabs"].toArray()) {
        for (const Json& child : tab["body"].toArray()) {
            if (const Json* found = findUiNode(child, id))
                return found;
        }
    }
    return nullptr;
}

static bool waitUiPatch(Run& run, std::size_t from, const std::string& key, Json& patch, int timeoutMs = 15000)
{
    const auto started = std::chrono::steady_clock::now();
    for (std::size_t cursor = from;;) {
        for (; cursor < run.host.tools.size(); ++cursor) {
            const Json& tool = run.host.tools[cursor];
            if (tool["name"].toString() == "ui_update" && tool["arguments"]["patch"][key].isObject()) {
                patch = tool["arguments"]["patch"];
                return true;
            }
        }
        if (std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started)
                .count()
            > timeoutMs)
            return false;
        const auto line = run.host.readLine(200);
        if (!line)
            continue;
        const auto message = Json::parse(*line);
        if (message && message->isObject() && message->has("method"))
            run.host.answerTool(*message);
    }
}

static bool waitUiBody(Run& run, std::size_t from, Json& body, int timeoutMs = 15000)
{
    const auto started = std::chrono::steady_clock::now();
    for (std::size_t cursor = from;;) {
        for (; cursor < run.host.tools.size(); ++cursor) {
            const Json& tool = run.host.tools[cursor];
            if (tool["name"].toString() == "ui_update" && tool["arguments"]["body"].isArray()) {
                body = tool["arguments"]["body"];
                return true;
            }
        }
        if (std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started)
                .count()
            > timeoutMs)
            return false;
        const auto line = run.host.readLine(200);
        if (!line)
            continue;
        const auto message = Json::parse(*line);
        if (message && message->isObject() && message->has("method"))
            run.host.answerTool(*message);
    }
}

static void scenarioSettingsWindow(const std::wstring& exe)
{
    stubModes("ok", "ok", "ok");
    Run run;
    if (!run.up(exe, settings()))
        return;
    const auto open = run.host.call("showSettings", Json(Json::Object {}), 4000);
    check(open.has_value(), "showSettings 没有回答");
    Json arguments;
    check(run.host.waitTool("ui_open", arguments, 5000), "没有调 ui_open");
    std::string why;
    check(checkUiTree(arguments, why), "界面树没通过宿主校验：" + why);
    check(arguments.dump().find(std::string("tabortao.note-search ") + NS_VERSION) != std::string::npos,
          "设置窗口标题下面写的不是 " NS_VERSION "（应该来自 src/version.h）");

    const std::string body = arguments.dump();
    for (const char* id : {"siyuanOn", "siyuanUrl", "siyuanToken", "obsidianVault", "obsidianCli",
                           "dinoxApp", "dinoxCli", "arcmdOn", "arcmdCli", "arcmdSpace",
                           "contentOn", "contentCli",
                           "memosOn", "memosUrl", "memosToken", "maxResults",
                           "sourceTimeoutMs", "testout"})
        check(body.find(std::string("\"") + id + "\"") != std::string::npos,
              std::string("设置窗口里没有 ") + id);

    // 设置页用页签分段：当前生效默认只给摘要，详细探测结果收在「详情」按钮后面。
    const Json* tabs = findUiNode(arguments, "mainTabs");
    check(tabs != nullptr && (*tabs)["type"].toString() == "tabs", "设置窗口里没有 mainTabs 页签");
    if (tabs) {
        check((*tabs)["current"].toString() == "overview", "设置窗口默认页签不是「当前生效」");
        std::string titles;
        for (const Json& tab : (*tabs)["tabs"].toArray())
            titles += tab["title"].toString() + "|";
        for (const char* title : {"当前生效", "思源笔记", "Obsidian", "Dinox", "ArcMD", "文件内容", "Memos", "通用", "测试连接"})
            check(titles.find(std::string(title) + "|") != std::string::npos,
                  std::string("页签里少了 ") + title);
    }
    const Json* summary = findUiNode(arguments, "effectiveSummary");
    check(summary != nullptr, "当前生效页没有简单摘要 effectiveSummary");
    check(findUiNode(arguments, "effective") == nullptr, "详细探测结果一开始就出现在页面里了");

    const std::size_t beforeToggle = run.host.tools.size();
    run.host.event("click", "toggleEffective", Json::Object {});
    Json expandedBody;
    check(waitUiBody(run, beforeToggle, expandedBody), "点「详情」没有用 ui_update 重新渲染页面");
    const Json* detail = findUiNode(expandedBody, "effective");
    check(detail != nullptr && !detail->dump().empty(), "点「详情」后没有出现详细探测结果 effective");
    if (detail)
        check(detail->dump().find("思源内核") != std::string::npos, "展开后的详情里没有实际探测结果");
    const Json* collapse = findUiNode(expandedBody, "toggleEffective");
    check(collapse != nullptr && (*collapse)["text"].toString() == "收起", "展开后按钮文字没有变成「收起」");

    const std::size_t beforeCollapse = run.host.tools.size();
    run.host.event("click", "toggleEffective", Json::Object {});
    Json collapsedBody;
    check(waitUiBody(run, beforeCollapse, collapsedBody), "点「收起」没有用 ui_update 重新渲染页面");
    check(findUiNode(collapsedBody, "effective") == nullptr, "点「收起」后详细探测结果还在页面里");

    // 改一个开关，点保存
    Json values(Json::Object {
        {"siyuanOn", Json(false)}, {"siyuanUrl", Json("")}, {"siyuanToken", Json("")},
        {"siyuanWorkspace", Json("")}, {"siyuanCli", Json("")}, {"obsidianOn", Json(true)},
        {"obsidianVault", Json("TestVault")}, {"obsidianCli", Json("")}, {"obsidianOutput", Json("com")},
        {"dinoxOn", Json(true)}, {"dinoxApp", Json("")}, {"dinoxCli", Json("")}, {"dinoxNode", Json("")},
        {"arcmdOn", Json(true)}, {"arcmdCli", Json("")}, {"arcmdSpace", Json("Personal")},
        {"contentOn", Json(true)}, {"contentCli", Json("")},
        {"memosOn", Json(true)}, {"memosUrl", Json("http://127.0.0.1:1")}, {"memosToken", Json("memos_pat_x")},
        {"maxResults", Json(24)}, {"sourceTimeoutMs", Json(3000)},
    });
    run.host.event("click", "save", values);
    Json update;
    const bool saved = run.host.waitNotification("winshun/settings/update", update, 5000);
    check(saved, "保存没有发 winshun/settings/update");
    if (saved) {
        const Json sent = update["settings"];
        check(sent["siyuanOn"].isBool() && !sent["siyuanOn"].toBool(), "保存没有把 siyuanOn=false 送出去");
        check(sent["maxResults"].isNumber() && sent["maxResults"].toInt() == 24, "maxResults 不是数字 24");
        check(sent["sourceTimeoutMs"].toInt() == 3000, "sourceTimeoutMs 不是 3000");
        check(sent["obsidianOutput"].toString() == "com", "obsidianOutput 不是 com");
        int keys = 0;
        for (const auto& [key, value] : sent.toObject()) {
            (void)value;
            ++keys;
        }
        check(keys == 23, "保存送回去的不是 23 个键");
        std::printf("      保存送出：%s\n", sent.dump().c_str());
    }

    // 重置为自动
    run.host.event("click", "reset", values);
    Json reset;
    check(run.host.waitNotification("winshun/settings/update", reset, 5000, 1), "重置没有发 settings/update");
    const Json after = reset["settings"];
    check(after["siyuanOn"].toBool(false), "重置后 siyuanOn 不是 true");
    check(after["obsidianOutput"].toString() == "auto", "重置后 obsidianOutput 不是 auto");
    check(after["maxResults"].toInt(0) == 20, "重置后 maxResults 不是 20");
    check(after["sourceTimeoutMs"].toInt(0) == 2500, "重置后单源超时不是 2500");

    // 测试连接：三个来源各两行
    // The probes must hit the stub too, not this machine's real apps.
    Json probeValues = values;
    probeValues.set("siyuanUrl", Json("http://127.0.0.1:1"));
    probeValues.set("siyuanCli", Json(winshun::utf8(stubExe())));
    probeValues.set("siyuanWorkspace", Json(winshun::utf8(tempDir())));
    probeValues.set("obsidianCli", Json(winshun::utf8(stubExe())));
    probeValues.set("dinoxCli", Json(winshun::utf8(stubExe())));
    probeValues.set("arcmdCli", Json(winshun::utf8(stubExe())));
    probeValues.set("contentCli", Json(winshun::utf8(stubExe())));
    const std::size_t before = run.host.tools.size();
    run.host.event("click", "test", probeValues);
    Json patch;
    check(waitUiPatch(run, before, "testout", patch), "测试连接没有用 ui_update 补丁回填");
    check(patch["mainTabs"]["current"].toString() == "test", "测试连接没有切到「测试连接」页签");
    if (patch["testout"].isObject()) {
        const std::string text = patch["testout"]["text"].toString();
        std::printf("      测试连接：\n%s\n", text.c_str());
        check(text.find("思源 · 内核 API") != std::string::npos, "测试里没有思源的 API 一行");
        check(text.find("Obsidian · CLI") != std::string::npos, "测试里没有 Obsidian 的一行");
        check(text.find("Dinox · dino") != std::string::npos, "测试里没有 Dinox 的一行");
        check(text.find("ArcMD · CLI") != std::string::npos, "测试里没有 ArcMD 的一行");
        check(text.find("文件内容 · ws") != std::string::npos, "测试里没有 文件内容 的一行");
        check(text.find("0.99.14") != std::string::npos, "测试没有读到 stub 的 Win顺 版本");
        check(text.find("Memos · API") != std::string::npos, "测试里没有 Memos 的一行");
        check(text.find("0.9.5") != std::string::npos, "测试没有读到 stub 的 ArcMD 版本");
        check(text.find("3.5.2") != std::string::npos, "测试没有读到 stub 的 dino 版本");
        check(text.find("1.12.7 (stub)") != std::string::npos, "测试没有读到 stub 的 Obsidian 版本");
        check(text.find("仓库 TestVault") != std::string::npos, "测试没有读到 stub 的仓库名");
    }
    run.close();
}

// 真机：siyuan.exe 的自动定位。装在本机任何位置都行，但必须落在固定盘上
// （以前会扫 C:..H:，U 盘上的 \Program Files\SiYuan 也会被跑到）。
static void scenarioRealDiscover(const std::wstring&)
{
    const Json value = settings({{"siyuanUrl", Json("")}, {"siyuanToken", Json("")},
                                  {"siyuanWorkspace", Json(winshun::utf8(tempDir() + L"\\nothing-here"))},
                                  {"siyuanCli", Json("")}});
    const sy::Test test = sy::test(value);
    if (test.conn.cli.empty()) {
        std::printf("      本机没装思源，跳过\n");
        return;
    }
    const std::wstring cli = winshun::wide(test.conn.cli);
    std::printf("      siyuan.exe = %s\n", test.conn.cli.c_str());
    const std::wstring drive = cli.size() > 1 && cli[1] == L':' ? cli.substr(0, 2) : std::wstring();
    const UINT kind = drive.empty() ? DRIVE_UNKNOWN : ::GetDriveTypeW(drive.c_str());
    check(kind == DRIVE_FIXED, "siyuan.exe 落在了可移动盘或未知盘上（不该扫盘符）");
}

// 本机真机：三个真实来源。--offline 会跳过。
//
// 跑三种写法（keyword 模式的「项目管理」、keyword 模式的「学习」、regex 模式的
// 「notes学习」），把每个来源的条数与耗时（插件写到 stderr 的那一行）打出来，
// 这组数字就是 docs/开发说明.md 里记的那一份。
static Json realSettings(std::initializer_list<std::pair<std::string, Json>> overrides = {})
{
    Json value(Json::Object {
        {"siyuanOn", Json(true)}, {"siyuanUrl", Json("")}, {"siyuanToken", Json("")},
        {"siyuanWorkspace", Json("")}, {"siyuanCli", Json("")}, {"obsidianOn", Json(true)},
        {"obsidianVault", Json("")}, {"obsidianCli", Json("")}, {"obsidianOutput", Json("auto")},
        {"dinoxOn", Json(true)}, {"dinoxApp", Json("")}, {"dinoxCli", Json("")}, {"dinoxNode", Json("")},
        {"arcmdOn", Json(false)}, {"arcmdCli", Json("")}, {"arcmdSpace", Json("")},
        {"contentOn", Json(false)}, {"contentCli", Json("")},
        {"memosOn", Json(false)}, {"memosUrl", Json("")}, {"memosToken", Json("")},
        {"maxResults", Json(20)}, {"sourceTimeoutMs", Json(2500)},
    });
    for (const auto& [key, item] : overrides)
        value.set(key, item);
    return value;
}

static void countRows(const Json::Array& items, int& siyuan, int& obsidian, int& dinox)
{
    siyuan = obsidian = dinox = 0;
    for (const Json& item : items) {
        const std::string title = itemText(item, "title");
        if (title.rfind("[思源] ", 0) == 0)
            ++siyuan;
        else if (title.rfind("[Obsidian] ", 0) == 0)
            ++obsidian;
        else if (title.rfind("[Dinox] ", 0) == 0)
            ++dinox;
    }
}

static std::string lastTiming(const std::string& log)
{
    std::string line;
    std::size_t at = 0;
    while (at < log.size()) {
        const std::size_t end = log.find('\n', at);
        const std::string current = log.substr(at, end == std::string::npos ? std::string::npos : end - at);
        if (current.rfind("note-search:", 0) == 0)
            line = current;
        if (end == std::string::npos)
            break;
        at = end + 1;
    }
    return line;
}

static void realQuery(const std::wstring& exe, const char* label, const char* text, const char* trigger,
                      const char* raw, const Json& settingsValue, const std::string& expectTag)
{
    Run run;
    if (!run.up(exe, settingsValue)) {
        std::printf("    %s：进程起不来\n", label);
        return;
    }
    if (!run.query(text, trigger, raw)) {
        run.close();
        return;
    }
    const Json::Array& items = run.items();
    int siyuan = 0, obsidian = 0, dinox = 0;
    countRows(items, siyuan, obsidian, dinox);
    const std::string timing = lastTiming(run.host.err);
    for (const Json& item : items) {
        const std::string backend = item["data"]["backend"].toString();
        if (!backend.empty() && itemText(item, "title").rfind("[", 0) == 0)
            std::printf("      %s  ← %s\n", itemText(item, "title").c_str(), backend.c_str());
    }
    std::printf("    %s：思源 %d 条 · Obsidian %d 条 · Dinox %d 条%s%s%s", label, siyuan, obsidian, dinox,
                timing.empty() ? "" : ("；" + timing).c_str(), "", "\n");
    for (const Json& item : items) {
        const std::string title = itemText(item, "title");
        if (title.find("这次没搜成") != std::string::npos || title.find("已关闭") != std::string::npos
            || title.find("都没有找到") != std::string::npos || title.find("先打关键词") != std::string::npos)
            std::printf("      %s | %s\n", title.c_str(), itemText(item, "subtitle").c_str());
    }
    if (!expectTag.empty()) {
        bool found = false;
        for (const Json& item : items)
            found = found || itemText(item, "title").rfind(expectTag, 0) == 0;
        check(found, std::string(label) + "：没有出现 " + expectTag);
    }
    run.close();
}

static void scenarioReal(const std::wstring& exe)
{
    std::printf("    真机三源，maxResults=20、单源超时 2500 ms\n");
    realQuery(exe, "notes 项目管理", "项目管理", "keyword", "", realSettings(), "[思源] ");
    realQuery(exe, "bjss 学习", "学习", "keyword", "", realSettings(), "[思源] ");
    realQuery(exe, "notes学习", "notes学习", "regex", "notes学习", realSettings(), "[Obsidian] ");
}

// 真机：一个肯定不存在的词。Obsidian CLI 会回 `No matches found.`，那是 0 条，
// 列表里不该出现「Obsidian 这次没搜成」。
static void scenarioRealNoMatch(const std::wstring& exe)
{
    std::printf("    真机：不存在的词，Obsidian 应报 0 条而不是失败\n");
    Run run;
    if (!run.up(exe, realSettings()))
        return;
    if (!run.query("qwz笔记不存在xyz")) {
        run.close();
        return;
    }
    const Json::Array& items = run.items();
    check(!anyTitle(items, "Obsidian 这次没搜成"), "Obsidian 无匹配时还报了失败");
    std::printf("      行数 %zu\n", items.size());

    run.close();
}

// 分别单独关掉三个来源：只剩另两源，末尾有「已关闭」的提示行。
static void scenarioRealOff(const std::wstring& exe)
{
    struct Case {
        const char* label;
        const char* offKey;
        const char* tag;
        const char* label2;
    };
    const Case cases[] = {
        {"关掉思源", "siyuanOn", "[思源] ", "思源"},
        {"关掉 Obsidian", "obsidianOn", "[Obsidian] ", "Obsidian"},
        {"关掉 Dinox", "dinoxOn", "[Dinox] ", "Dinox"},
    };
    for (const Case& one : cases) {
        Run run;
        Json settingsValue = realSettings();
        settingsValue.set(one.offKey, Json(false));
        if (!run.up(exe, settingsValue))
            continue;
        if (run.query("项目管理", "keyword", "")) {
            const Json::Array& items = run.items();
            bool stillThere = false;
            bool toldOff = false;
            for (const Json& item : items) {
                const std::string title = itemText(item, "title");
                stillThere = stillThere || title.rfind(one.tag, 0) == 0;
                toldOff = toldOff || title.find(std::string("已关闭 ") + one.label2) != std::string::npos;
            }
            check(!stillThere, std::string(one.label) + " 之后还有它的结果");
            check(toldOff, std::string(one.label) + " 之后没有「已关闭」的提示行");
            int siyuan = 0, obsidian = 0, dinox = 0;
            countRows(items, siyuan, obsidian, dinox);
            std::printf("    %s：思源 %d 条 · Obsidian %d 条 · Dinox %d 条%s", one.label, siyuan, obsidian,
                        dinox, "\n");
        }
        run.close();
    }
}

// 真机 Memos：地址和令牌从环境变量 NOTESEARCH_MEMOS_URL /
// NOTESEARCH_MEMOS_TOKEN 读（不写进仓库），--offline 跳过。
static void scenarioMemosReal(const std::wstring& exe)
{
    const std::string base = winshun::utf8(ns::envDir(L"NOTESEARCH_MEMOS_URL"));
    const std::string token = winshun::utf8(ns::envDir(L"NOTESEARCH_MEMOS_TOKEN"));
    if (base.empty() || token.empty()) {
        std::printf("      没有设置 NOTESEARCH_MEMOS_URL / NOTESEARCH_MEMOS_TOKEN，跳过\n");
        return;
    }
    std::string keyword = winshun::utf8(ns::envDir(L"NOTESEARCH_MEMOS_KEYWORD"));
    if (keyword.empty())
        keyword = "截图";
    const Json value = settings({{"memosOn", Json(true)}, {"memosUrl", Json(base)}, {"memosToken", Json(token)},
                                 {"siyuanOn", Json(false)}, {"obsidianOn", Json(false)},
                                 {"dinoxOn", Json(false)}});
    const mm::Test probe = mm::test(value);
    std::printf("      Memos 测试连接：%s %s（%lld ms）\n", probe.api.ok ? "✓" : "✗", probe.api.ok ? probe.api.detail.c_str()
                                                                                     : probe.api.error.c_str(),
                probe.api.ms);
    check(probe.api.ok, "真机 Memos 测试连接失败：" + probe.api.error);

    Run run;
    if (!run.up(exe, value))
        return;
    if (run.query(keyword)) {
        const Json::Array& items = run.items();
        for (const Json& item : items) {
            if (itemText(item, "title").rfind("[Memos] ", 0) == 0)
                std::printf("      %s | %s\n", itemText(item, "title").c_str(), itemText(item, "subtitle").c_str());
        }
        check(sourceRows(items) > 0, "真机 Memos 没有搜到任何结果");
        check(!anyTitle(items, "Memos 这次没搜成"), "真机 Memos 报了失败");
    }
    run.close();
}

// 真机 ArcMD：用本机装好的 arcmd（自动探测）搜一次，关键词可由
// NOTESEARCH_ARCMD_KEYWORD 覆盖（默认 ArcMD），--offline 跳过。
static void scenarioArcmdReal(const std::wstring& exe)
{
    std::string keyword = winshun::utf8(ns::envDir(L"NOTESEARCH_ARCMD_KEYWORD"));
    if (keyword.empty())
        keyword = "ArcMD";
    const Json value = settings({{"arcmdOn", Json(true)}, {"arcmdCli", Json("")}, {"arcmdSpace", Json("")},
                                 {"siyuanOn", Json(false)}, {"obsidianOn", Json(false)},
                                 {"dinoxOn", Json(false)}, {"memosOn", Json(false)}});
    const ac::Test probe = ac::test(value);
    std::printf("      ArcMD 测试连接：%s %s（%lld ms）\n", probe.api.ok ? "✓" : "✗",
                probe.api.ok ? probe.api.detail.c_str() : probe.api.error.c_str(), probe.api.ms);
    check(probe.api.ok, "真机 ArcMD 测试连接失败：" + probe.api.error);

    Run run;
    if (!run.up(exe, value))
        return;
    if (run.query(keyword)) {
        const Json::Array& items = run.items();
        for (const Json& item : items) {
            if (itemText(item, "title").rfind("[ArcMD] ", 0) == 0)
                std::printf("      %s | %s\n", itemText(item, "title").c_str(), itemText(item, "subtitle").c_str());
        }
        check(sourceRows(items) > 0, "真机 ArcMD 没有搜到任何结果");
        check(!anyTitle(items, "ArcMD 这次没搜成"), "真机 ArcMD 报了失败");
    }
    run.close();
}

// 真机 文件内容：用本机 Win顺 的 bin\ws.exe 自动探测搜一次，关键词可由
// NOTESEARCH_CONTENT_KEYWORD 覆盖（默认 箭头），--offline 跳过。
static void scenarioContentReal(const std::wstring& exe)
{
    std::string keyword = winshun::utf8(ns::envDir(L"NOTESEARCH_CONTENT_KEYWORD"));
    if (keyword.empty())
        keyword = "箭头";
    const Json value = settings({{"contentOn", Json(true)}, {"contentCli", Json("")},
                                 {"siyuanOn", Json(false)}, {"obsidianOn", Json(false)},
                                 {"dinoxOn", Json(false)}, {"memosOn", Json(false)}});
    const fc::Test probe = fc::test(value);
    std::printf("      文件内容 测试连接：%s %s（%lld ms）\n", probe.api.ok ? "✓" : "✗",
                probe.api.ok ? probe.api.detail.c_str() : probe.api.error.c_str(), probe.api.ms);
    check(probe.api.ok, "真机 文件内容 测试连接失败：" + probe.api.error);

    Run run;
    if (!run.up(exe, value))
        return;
    if (run.query(keyword)) {
        const Json::Array& items = run.items();
        for (const Json& item : items) {
            if (itemText(item, "title").rfind("[文件内容] ", 0) == 0)
                std::printf("      %s | %s\n", itemText(item, "title").c_str(), itemText(item, "subtitle").c_str());
        }
        check(sourceRows(items) > 0, "真机 文件内容 没有搜到任何结果");
        check(!anyTitle(items, "文件内容 这次没搜成"), "真机 文件内容 报了失败");
    }
    run.close();
}

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::printf("用法：protocol-test.exe <插件文件夹> [--offline] [<scenario> …]\n");
        return 2;
    }
    const std::wstring folder = winshun::wide(argv[1]);
    const std::wstring exe = folder + L"\\note-search.exe";
    if (::GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::printf("找不到 %s\n", winshun::utf8(exe).c_str());
        return 2;
    }

    bool offline = false;
    std::vector<std::string> wanted;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--offline")
            offline = true;
        else
            wanted.push_back(arg);
    }

    // The stub finds its mode file through this; the plugin and the stub it
    // starts both inherit it.
    const std::wstring stub = stubFile();
    ::SetEnvironmentVariableW(L"NOTESEARCH_TEST_STUB", stub.c_str());
    stubModes("ok", "ok", "ok");

    auto run = [&wanted](const std::string& name, void (*scenario)(const std::wstring&), const std::wstring& exe) {
        if (!wanted.empty() && std::find(wanted.begin(), wanted.end(), name) == wanted.end())
            return;
        std::printf("  %s\n", name.c_str());
        const int before = failures;
        scenario(exe);
        std::printf("    %s\n", failures == before ? "PASS" : "FAIL");
    };

    const auto started = std::chrono::steady_clock::now();
    run("manifest", scenarioManifest, exe);
    run("triggers", scenarioTriggers, exe);
    run("text", scenarioText, exe);
    run("merge", scenarioMerge, exe);
    run("protocol", scenarioProtocol, exe);
    run("hint", scenarioHint, exe);
    run("sources", scenarioSources, exe);
    run("dash-keyword", scenarioDashKeyword, exe);
    run("local-token", scenarioLocalToken, exe);
    run("cache-threads", scenarioCacheThreads, exe);
    run("arcmd", scenarioArcmd, exe);
    run("content", scenarioContent, exe);
    run("progressive", scenarioProgressive, exe);
    run("obsidian-closed", scenarioObsidianClosed, exe);
    run("memos", scenarioMemos, exe);
    run("kernel", scenarioKernel, exe);
    run("kernel-zero", scenarioKernelZero, exe);
    run("obsidian-nomatch", scenarioObsidianNoMatch, exe);
    run("partial", scenarioPartial, exe);
    run("disabled", scenarioDisabled, exe);
    run("empty", scenarioEmpty, exe);
    run("timeout", scenarioTimeout, exe);
    run("actions", scenarioActions, exe);
    run("settings-window", scenarioSettingsWindow, exe);
    if (!offline) {
        run("real-discover", scenarioRealDiscover, exe);
        run("real", scenarioReal, exe);
        run("real-nomatch", scenarioRealNoMatch, exe);
        run("real-off", scenarioRealOff, exe);
        run("memos-real", scenarioMemosReal, exe);
        run("arcmd-real", scenarioArcmdReal, exe);
        run("content-real", scenarioContentReal, exe);
    } else {
        std::printf("  real（本机三源）跳过：--offline\n");
    }
    const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - started)
                             .count();
    std::printf("\n%d 个失败，%lld ms%s\n", failures, ms, offline ? "（--offline）" : "");
    return failures == 0 ? 0 : 1;
}