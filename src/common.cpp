#include "common.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <string>
#include <vector>

using winshun::Json;

namespace ns {
namespace {

void appendUtf8(std::string& out, unsigned cp)
{
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

// &amp; &quot; &#123; &#x1f600; and friends, once.
std::string unescape(const std::string& s)
{
    if (s.find('&') == std::string::npos)
        return s;
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] != '&') {
            out.push_back(s[i++]);
            continue;
        }
        const std::size_t stop = s.find(';', i + 1);
        if (stop == std::string::npos || stop - i > 10) {
            out.push_back(s[i++]);
            continue;
        }
        const std::string name = s.substr(i + 1, stop - i - 1);
        bool ok = true;
        if (name == "amp") out += '&';
        else if (name == "lt") out += '<';
        else if (name == "gt") out += '>';
        else if (name == "quot") out += '"';
        else if (name == "apos") out += '\'';
        else if (name == "nbsp") out += ' ';
        else if (name.size() > 1 && name[0] == '#') {
            unsigned cp = 0;
            const bool hex = name.size() > 2 && (name[1] == 'x' || name[1] == 'X');
            try {
                cp = static_cast<unsigned>(std::stoul(name.substr(hex ? 2 : 1), nullptr, hex ? 16 : 10));
            } catch (...) {
                ok = false;
            }
            if (ok && cp > 0 && cp <= 0x10FFFF)
                appendUtf8(out, cp);
            else
                ok = false;
        } else {
            ok = false;
        }
        if (!ok) {
            out += '&'; // an entity we do not know: keep it as typed
            ++i;
        } else {
            i = stop + 1;
        }
    }
    return out;
}

bool isSpaceByte(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

} // namespace

// ---------------------------------------------------------------- text

std::string trim(const std::string& s)
{
    std::size_t a = 0, b = s.size();
    while (a < b && isSpaceByte(static_cast<unsigned char>(s[a])))
        ++a;
    while (b > a && isSpaceByte(static_cast<unsigned char>(s[b - 1])))
        --b;
    return s.substr(a, b - a);
}

std::string compact(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    bool space = false;
    for (const char ch : s) {
        if (isSpaceByte(static_cast<unsigned char>(ch))) {
            space = !out.empty();
            continue;
        }
        if (space) {
            out.push_back(' ');
            space = false;
        }
        out.push_back(ch);
    }
    return out;
}

std::string plain(const std::string& raw)
{
    if (raw.empty())
        return {};
    const std::string text = unescape(raw);
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == '<') { // <mark>, </mark>, <br> … anything short enough to be a tag
            const std::size_t close = text.find('>', i + 1);
            if (close != std::string::npos && close - i <= 60 && text.find('<', i + 1) > close) {
                std::string tag = text.substr(i + 1, close - i - 1);
                for (char& ch : tag)
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (tag != "mark" && tag != "/mark")
                    out.push_back(' '); // a highlight wraps words; it does not split them
                i = close + 1;
                continue;
            }
        }
        if (c == 0xE2 && i + 2 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0x80
            && static_cast<unsigned char>(text[i + 2]) == 0x8B) { // U+200B
            i += 3;
            continue;
        }
        if (c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xA0) { // NBSP
            out.push_back(' ');
            i += 2;
            continue;
        }
        if (c == 0xE3 && i + 2 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0x80
            && static_cast<unsigned char>(text[i + 2]) == 0x80) { // U+3000
            out.push_back(' ');
            i += 3;
            continue;
        }
        out.push_back(text[i]);
        ++i;
    }
    return compact(out);
}

std::string head(const std::string& s, std::size_t limit)
{
    std::size_t chars = 0;
    for (std::size_t i = 0; i < s.size();) {
        if (chars == limit)
            return s.substr(0, i) + "…";
        const unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t step = 1;
        if ((c & 0xE0) == 0xC0) step = 2;
        else if ((c & 0xF0) == 0xE0) step = 3;
        else if ((c & 0xF8) == 0xF0) step = 4;
        if (i + step > s.size())
            break;
        i += step;
        ++chars;
    }
    return s;
}

std::string when(const std::string& stamp)
{
    if (stamp.size() < 12)
        return {};
    for (int i = 0; i < 12; ++i) {
        const unsigned char c = static_cast<unsigned char>(stamp[static_cast<std::size_t>(i)]);
        if (c < '0' || c > '9')
            return {};
    }
    return stamp.substr(0, 4) + "-" + stamp.substr(4, 2) + "-" + stamp.substr(6, 2) + " "
        + stamp.substr(8, 2) + ":" + stamp.substr(10, 2);
}

std::string utcToLocal(const std::string& stamp)
{
    // "2026-07-14 05:19:33.919Z": the Dinox CLI writes UTC.
    if (stamp.size() < 19 || stamp[4] != '-' || stamp[7] != '-' || stamp[10] != ' ' || stamp[13] != ':')
        return {};
    auto number = [&stamp](std::size_t at, std::size_t len) {
        int value = 0;
        for (std::size_t i = 0; i < len; ++i) {
            const char ch = stamp[at + i];
            if (ch < '0' || ch > '9')
                return -1;
            value = value * 10 + (ch - '0');
        }
        return value;
    };
    SYSTEMTIME utc{};
    utc.wYear = static_cast<WORD>(number(0, 4));
    utc.wMonth = static_cast<WORD>(number(5, 2));
    utc.wDay = static_cast<WORD>(number(8, 2));
    utc.wHour = static_cast<WORD>(number(11, 2));
    utc.wMinute = static_cast<WORD>(number(14, 2));
    utc.wSecond = static_cast<WORD>(number(17, 2));
    if (utc.wYear < 1970 || utc.wMonth == 0 || utc.wDay == 0)
        return {};
    FILETIME from{};
    if (!::SystemTimeToFileTime(&utc, &from))
        return {};
    SYSTEMTIME local = utc;
    if (stamp.back() == 'Z') {
        FILETIME to{};
        if (!::FileTimeToLocalFileTime(&from, &to) || !::FileTimeToSystemTime(&to, &local))
            return {};
    }
    char text[32] = {};
    std::snprintf(text, sizeof text, "%04u-%02u-%02u %02u:%02u", static_cast<unsigned>(local.wYear),
                  static_cast<unsigned>(local.wMonth), static_cast<unsigned>(local.wDay),
                  static_cast<unsigned>(local.wHour), static_cast<unsigned>(local.wMinute));
    return text;
}

std::string fileTimeLocal(long long fileTime)
{
    ULARGE_INTEGER value{};
    value.QuadPart = static_cast<unsigned long long>(fileTime);
    FILETIME utc{value.LowPart, value.HighPart};
    FILETIME local{};
    SYSTEMTIME time{};
    if (!::FileTimeToLocalFileTime(&utc, &local) || !::FileTimeToSystemTime(&local, &time))
        return {};
    char text[32] = {};
    std::snprintf(text, sizeof text, "%04u-%02u-%02u %02u:%02u", static_cast<unsigned>(time.wYear),
                  static_cast<unsigned>(time.wMonth), static_cast<unsigned>(time.wDay),
                  static_cast<unsigned>(time.wHour), static_cast<unsigned>(time.wMinute));
    return text;
}

bool hasCjk(const std::string& s)
{
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            ++i;
            continue;
        }
        unsigned cp = 0;
        std::size_t width = 1;
        if ((c & 0xE0) == 0xC0) {
            cp = c & 0x1F;
            width = 2;
        } else if ((c & 0xF0) == 0xE0) {
            cp = c & 0x0F;
            width = 3;
        } else if ((c & 0xF8) == 0xF0) {
            cp = c & 0x07;
            width = 4;
        }
        if (i + width > s.size())
            break;
        for (std::size_t k = 1; k < width; ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        if ((cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF)
            || (cp >= 0xFF00 && cp <= 0xFFEF))
            return true;
        i += width;
    }
    return false;
}

// ---------------------------------------------------------------- settings

std::string settingText(const Json& settings, const char* key)
{
    const Json& value = settings[key];
    if (value.isString())
        return trim(value.toString());
    if (value.isNumber())
        return std::to_string(static_cast<long long>(value.toNumber()));
    if (value.isBool())
        return value.toBool() ? "true" : "false";
    return {};
}

int settingInt(const Json& settings, const char* key, int fallback)
{
    const Json& value = settings[key];
    if (value.isNumber())
        return static_cast<int>(value.toNumber());
    if (value.isString()) {
        try {
            return std::stoi(trim(value.toString()));
        } catch (...) {
            return fallback;
        }
    }
    return fallback;
}

bool settingBool(const Json& settings, const char* key, bool fallback)
{
    const Json& value = settings[key];
    if (value.isBool())
        return value.toBool();
    if (value.isString()) {
        const std::string text = trim(value.toString());
        if (text == "true" || text == "1")
            return true;
        if (text == "false" || text == "0")
            return false;
    }
    if (value.isNumber())
        return value.toNumber() != 0;
    return fallback;
}

// ---------------------------------------------------------------- files

std::optional<std::string> readTextFile(const std::wstring& path)
{
    const HANDLE file = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return std::nullopt;
    std::string data;
    char chunk[16 * 1024];
    DWORD got = 0;
    for (;;) {
        if (!::ReadFile(file, chunk, sizeof chunk, &got, nullptr) || got == 0)
            break;
        data.append(chunk, got);
        if (data.size() > 16u * 1024u * 1024u)
            break;
    }
    ::CloseHandle(file);
    if (data.size() >= 3 && static_cast<unsigned char>(data[0]) == 0xEF
        && static_cast<unsigned char>(data[1]) == 0xBB && static_cast<unsigned char>(data[2]) == 0xBF)
        data.erase(0, 3);
    return data;
}

std::optional<Json> readJsonFile(const std::wstring& path)
{
    const auto text = readTextFile(path);
    if (!text)
        return std::nullopt;
    const auto parsed = Json::parse(*text);
    if (!parsed)
        return std::nullopt;
    return *parsed;
}

bool isFile(const std::wstring& path)
{
    if (path.empty())
        return false;
    const DWORD attr = ::GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool isDirectory(const std::wstring& path)
{
    if (path.empty())
        return false;
    const DWORD attr = ::GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring envDir(const wchar_t* name)
{
    const DWORD n = ::GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0)
        return {};
    std::vector<wchar_t> buffer(n);
    if (::GetEnvironmentVariableW(name, buffer.data(), n) == 0)
        return {};
    return std::wstring(buffer.data());
}

std::wstring appData()
{
    const std::wstring direct = envDir(L"APPDATA");
    if (!direct.empty())
        return direct;
    const std::wstring home = envDir(L"USERPROFILE");
    return home.empty() ? std::wstring() : home + L"\\AppData\\Roaming";
}

std::wstring localAppData()
{
    const std::wstring direct = envDir(L"LOCALAPPDATA");
    if (!direct.empty())
        return direct;
    const std::wstring home = envDir(L"USERPROFILE");
    return home.empty() ? std::wstring() : home + L"\\AppData\\Local";
}

std::wstring findIn(const std::wstring& dir, std::initializer_list<const wchar_t*> names)
{
    if (dir.empty())
        return {};
    for (const wchar_t* name : names) {
        std::wstring path = dir;
        if (path.back() != L'\\' && path.back() != L'/')
            path.push_back(L'\\');
        path += name;
        if (isFile(path))
            return path;
    }
    return {};
}

std::wstring findOnPath(std::initializer_list<const wchar_t*> names)
{
    const std::wstring all = envDir(L"PATH");
    std::size_t at = 0;
    while (at <= all.size()) {
        const std::size_t semi = all.find(L';', at);
        std::wstring dir = all.substr(at, semi == std::wstring::npos ? std::wstring::npos : semi - at);
        if (dir.size() >= 2 && dir.front() == L'"' && dir.back() == L'"')
            dir = dir.substr(1, dir.size() - 2);
        if (const std::wstring found = findIn(dir, names); !found.empty())
            return found;
        if (semi == std::wstring::npos)
            break;
        at = semi + 1;
    }
    return {};
}

std::wstring iconPath(const std::wstring& raw)
{
    std::wstring text = raw;
    while (!text.empty() && (text.front() == L' ' || text.front() == L'\t'))
        text.erase(text.begin());
    if (!text.empty() && text.front() == L'"') {
        const std::size_t close = text.find(L'"', 1);
        text = close == std::wstring::npos ? std::wstring() : text.substr(1, close - 1);
    } else {
        const std::size_t comma = text.rfind(L',');
        if (comma != std::wstring::npos && comma + 1 < text.size()) {
            bool digits = true;
            for (std::size_t i = comma + 1; i < text.size() && digits; ++i)
                digits = text[i] >= L'0' && text[i] <= L'9';
            if (digits)
                text.erase(comma);
        }
    }
    return text;
}

// ---------------------------------------------------------------- processes

std::wstring quoteArg(const std::wstring& arg)
{
    if (arg.find_first_of(L" \t\n\v\"") == std::wstring::npos)
        return arg;
    std::wstring out = L"\"";
    for (std::size_t i = 0;; ++i) {
        std::size_t backslashes = 0;
        while (i < arg.size() && arg[i] == L'\\') {
            ++i;
            ++backslashes;
        }
        if (i == arg.size()) {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (arg[i] == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(arg[i]);
        }
    }
    out.push_back(L'"');
    return out;
}

bool runCapture(const std::wstring& exe, const std::vector<std::wstring>& args, int timeoutMs,
                std::string& stdoutText, std::string& stderrText, DWORD& exitCode, std::string& why)
{
    SECURITY_ATTRIBUTES inherit{};
    inherit.nLength = sizeof inherit;
    inherit.bInheritHandle = TRUE;

    HANDLE outRead = nullptr, outWrite = nullptr, errRead = nullptr, errWrite = nullptr;
    if (!::CreatePipe(&outRead, &outWrite, &inherit, 0) || !::CreatePipe(&errRead, &errWrite, &inherit, 0)) {
        why = "CreatePipe failed";
        return false;
    }
    ::SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);

    std::wstring command = quoteArg(exe);
    for (const std::wstring& arg : args)
        command += L" " + quoteArg(arg);

    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = outWrite;
    startup.hStdError = errWrite;
    startup.hStdInput = nullptr;

    PROCESS_INFORMATION process{};
    std::vector<wchar_t> writable(command.begin(), command.end());
    writable.push_back(L'\0');

    const BOOL started = ::CreateProcessW(exe.c_str(), writable.data(), nullptr, nullptr, TRUE,
                                          CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
    ::CloseHandle(outWrite);
    ::CloseHandle(errWrite);
    if (!started) {
        why = "CreateProcess failed " + std::to_string(::GetLastError());
        ::CloseHandle(outRead);
        ::CloseHandle(errRead);
        return false;
    }

    const auto startedAt = std::chrono::steady_clock::now();
    bool finished = false;
    for (;;) {
        for (auto [pipe, sink] : {std::pair<HANDLE, std::string*>{outRead, &stdoutText},
                                  std::pair<HANDLE, std::string*>{errRead, &stderrText}}) {
            DWORD available = 0;
            while (::PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) && available > 0) {
                char chunk[8192];
                DWORD got = 0;
                const DWORD want = available < sizeof chunk ? available : static_cast<DWORD>(sizeof chunk);
                if (!::ReadFile(pipe, chunk, want, &got, nullptr) || got == 0)
                    break;
                sink->append(chunk, got);
            }
        }
        if (::WaitForSingleObject(process.hProcess, 0) == WAIT_OBJECT_0) {
            finished = true;
            // drain what is still in the pipes
            for (auto [pipe, sink] : {std::pair<HANDLE, std::string*>{outRead, &stdoutText},
                                      std::pair<HANDLE, std::string*>{errRead, &stderrText}}) {
                char chunk[8192];
                DWORD got = 0;
                while (::ReadFile(pipe, chunk, sizeof chunk, &got, nullptr) && got > 0)
                    sink->append(chunk, got);
            }
            break;
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - startedAt)
                                 .count();
        if (elapsed > timeoutMs) {
            ::TerminateProcess(process.hProcess, 1);
            ::WaitForSingleObject(process.hProcess, 2000);
            why = "timeout";
            break;
        }
        ::Sleep(5);
    }
    ::GetExitCodeProcess(process.hProcess, &exitCode);
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    ::CloseHandle(outRead);
    ::CloseHandle(errRead);
    return finished;
}

// ---------------------------------------------------------------- HTTP

namespace {

HINTERNET session()
{
    static HINTERNET handle = [] {
        HINTERNET h = ::WinHttpOpen(L"WinShun-Note-Search/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (h)
            ::WinHttpSetTimeouts(h, 800, 300, 600, 3000); // a dead port must not cost seconds
        return h;
    }();
    return handle;
}

} // namespace

bool splitBase(const std::string& base, std::string& host, int& port)
{
    std::string rest = base;
    bool secure = false;
    if (rest.rfind("http://", 0) == 0) {
        rest = rest.substr(7);
    } else if (rest.rfind("https://", 0) == 0) {
        secure = true;
        rest = rest.substr(8);
    }
    const std::size_t slash = rest.find('/');
    const std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    host = authority;
    port = secure ? 443 : 80;
    const std::size_t colon = authority.rfind(':');
    if (colon != std::string::npos) {
        host = authority.substr(0, colon);
        try {
            port = std::stoi(authority.substr(colon + 1));
        } catch (...) {
            return false;
        }
    }
    return !host.empty();
}

bool tcpAccept(const std::string& host, int port, int timeoutMs)
{
    static const bool started = [] {
        WSADATA data{};
        return ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    if (!started)
        return true;
    in_addr address{};
    if (::InetPtonA(AF_INET, host.c_str(), &address) != 1)
        return true; // a name: let WinHTTP resolve it
    const SOCKET socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket == INVALID_SOCKET)
        return true;
    sockaddr_in target{};
    target.sin_family = AF_INET;
    target.sin_port = ::htons(static_cast<unsigned short>(port));
    target.sin_addr = address;
    u_long nonBlocking = 1;
    ::ioctlsocket(socket, FIONBIO, &nonBlocking);
    bool open = false;
    if (::connect(socket, reinterpret_cast<sockaddr*>(&target), sizeof target) == 0) {
        open = true;
    } else if (::WSAGetLastError() == WSAEWOULDBLOCK) {
        fd_set writable;
        FD_ZERO(&writable);
        FD_SET(socket, &writable);
        timeval wait{0, timeoutMs * 1000};
        if (::select(0, nullptr, &writable, nullptr, &wait) > 0) {
            int error = 0;
            int length = sizeof error;
            ::getsockopt(socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length);
            open = error == 0;
        }
    }
    ::closesocket(socket);
    return open;
}

bool isLoopbackHost(const std::string& host)
{
    std::string name = host;
    if (name.size() >= 2 && name.front() == '[' && name.back() == ']')
        name = name.substr(1, name.size() - 2); // [::1]
    for (char& ch : name)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (name.empty())
        return false;
    if (name == "localhost")
        return true;
    // Only a literal address counts: "127.evil.example" is a host name.
    in_addr v4{};
    if (::InetPtonA(AF_INET, name.c_str(), &v4) == 1) {
        const unsigned char* octets = reinterpret_cast<const unsigned char*>(&v4);
        return octets[0] == 127;
    }
    in6_addr v6{};
    if (::InetPtonA(AF_INET6, name.c_str(), &v6) == 1) {
        static const unsigned char loopback[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
        static const unsigned char mapped[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 127, 0, 0, 1};
        const unsigned char* bytes = reinterpret_cast<const unsigned char*>(&v6);
        return std::equal(bytes, bytes + 16, loopback) || std::equal(bytes, bytes + 16, mapped);
    }
    return false;
}

bool onFixedDrive(const std::wstring& path)
{
    if (path.size() < 3 || path[1] != L':')
        return false; // UNC, device paths: not a local fixed disk
    const std::wstring root = path.substr(0, 2);
    return ::GetDriveTypeW(root.c_str()) == DRIVE_FIXED;
}

namespace {

bool httpRequest(const wchar_t* method, const std::string& url, const std::string* payload,
                 const std::wstring& authorization, int timeoutMs, HttpResponse& out, std::string& why)
{
    HINTERNET sessionHandle = session();
    if (!sessionHandle) {
        why = "WinHttpOpen failed";
        return false;
    }
    std::string host;
    int port = 0;
    if (!splitBase(url, host, port)) {
        why = "bad address " + url;
        return false;
    }
    const std::size_t slash = url.find('/', url.find("//") + 2);
    const std::string path = slash == std::string::npos ? "/" : url.substr(slash);
    const bool secure = url.rfind("https://", 0) == 0;

    HINTERNET connect = ::WinHttpConnect(sessionHandle, winshun::wide(host).c_str(),
                                         static_cast<INTERNET_PORT>(port), 0);
    if (!connect) {
        why = "connect failed";
        return false;
    }
    HINTERNET request = ::WinHttpOpenRequest(connect, method, winshun::wide(path).c_str(), nullptr,
                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request) {
        ::WinHttpCloseHandle(connect);
        why = "open request failed";
        return false;
    }
    ::WinHttpSetTimeouts(request, 1200, 600, timeoutMs, timeoutMs);

    std::wstring headers = L"Accept: application/json\r\n";
    if (payload)
        headers += L"Content-Type: application/json\r\n";
    if (!authorization.empty())
        headers += authorization + L"\r\n";

    const DWORD bodySize = payload ? static_cast<DWORD>(payload->size()) : 0;
    const BOOL sent = ::WinHttpSendRequest(request, headers.c_str(), static_cast<DWORD>(headers.size()),
                                           payload ? const_cast<char*>(payload->data()) : nullptr, bodySize,
                                           bodySize, 0);
    if (!sent || !::WinHttpReceiveResponse(request, nullptr)) {
        why = "network error " + std::to_string(::GetLastError());
        ::WinHttpCloseHandle(request);
        ::WinHttpCloseHandle(connect);
        return false;
    }

    DWORD status = 0;
    DWORD size = sizeof status;
    ::WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                          WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    out.status = static_cast<int>(status);

    std::string body;
    char chunk[8192];
    DWORD got = 0;
    for (;;) {
        if (!::WinHttpReadData(request, chunk, sizeof chunk, &got) || got == 0)
            break;
        body.append(chunk, got);
        if (body.size() > 32u * 1024u * 1024u)
            break;
    }
    out.body = std::move(body);

    ::WinHttpCloseHandle(request);
    ::WinHttpCloseHandle(connect);
    return true;
}

} // namespace

bool httpPost(const std::string& url, const std::string& payload, const std::string& token, int timeoutMs,
              HttpResponse& out, std::string& why)
{
    const std::wstring auth = token.empty() ? std::wstring() : L"Authorization: Token " + winshun::wide(token);
    return httpRequest(L"POST", url, &payload, auth, timeoutMs, out, why);
}

bool httpGet(const std::string& url, const std::string& token, int timeoutMs, HttpResponse& out,
             std::string& why)
{
    const std::wstring auth = token.empty() ? std::wstring() : L"Authorization: Bearer " + winshun::wide(token);
    return httpRequest(L"GET", url, nullptr, auth, timeoutMs, out, why);
}

} // namespace ns