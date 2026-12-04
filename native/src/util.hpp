// String, path, filesystem and regex helpers that mirror the Python
// standard-library behaviour the original app relied on (ntpath, glob,
// os.walk, str methods).
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <ctime>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "json.hpp"

namespace util {

// ------------------------------------------------------------ UTF conversion

inline std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

inline std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

inline std::u32string to_u32(const std::string& s) {
    std::u32string out;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = c;
        int extra = 0;
        if (c >= 0xF0) { cp = c & 0x07; extra = 3; }
        else if (c >= 0xE0) { cp = c & 0x0F; extra = 2; }
        else if (c >= 0xC0) { cp = c & 0x1F; extra = 1; }
        ++i;
        for (int k = 0; k < extra && i < s.size(); ++k, ++i) cp = (cp << 6) | (static_cast<unsigned char>(s[i]) & 0x3F);
        out.push_back(static_cast<char32_t>(cp));
    }
    return out;
}

// ------------------------------------------------------------ string basics

inline std::string lower(const std::string& s) {
    bool ascii = std::all_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; });
    if (ascii) {
        std::string out = s;
        for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    }
    std::wstring w = widen(s);
    if (!w.empty()) {
        int n = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr, 0);
        std::wstring out(static_cast<size_t>(n), L'\0');
        LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr, 0);
        return narrow(out);
    }
    return s;
}

inline bool is_space(unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

inline std::string strip(const std::string& s, const std::string& chars = "") {
    auto is_strip = [&](char c) {
        return chars.empty() ? is_space(static_cast<unsigned char>(c)) : chars.find(c) != std::string::npos;
    };
    size_t b = 0, e = s.size();
    while (b < e && is_strip(s[b])) ++b;
    while (e > b && is_strip(s[e - 1])) --e;
    return s.substr(b, e - b);
}

inline bool starts_with(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
inline bool ends_with(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0; }
inline bool contains(const std::string& s, const std::string& p) { return s.find(p) != std::string::npos; }

inline bool isdigit_str(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

inline std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

// Case-insensitive (ASCII) literal replace, used for {{p|...}} / %VAR% tokens.
inline std::string replace_all_icase(const std::string& s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    std::string ls = lower(s), lf = lower(from);
    if (ls.size() != s.size()) {  // non-ASCII lowercase changed length: fall back to byte-wise ASCII fold
        ls = s;
        for (char& c : ls) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    std::string out;
    size_t pos = 0;
    while (true) {
        size_t hit = ls.find(lf, pos);
        if (hit == std::string::npos) break;
        out.append(s, pos, hit - pos);
        out += to;
        pos = hit + from.size();
    }
    out.append(s, pos, std::string::npos);
    return out;
}

inline std::vector<std::string> split_ws(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (is_space(static_cast<unsigned char>(c))) {
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
        } else cur.push_back(c);
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

inline std::vector<std::string> splitlines(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '\n' || c == '\r') {
            out.push_back(cur);
            cur.clear();
            if (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n') ++i;
        } else cur.push_back(c);
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

inline std::string join(const std::vector<std::string>& parts, const std::string& sep) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += sep;
        out += parts[i];
    }
    return out;
}

inline std::string truncate_chars(const std::string& s, size_t n) {
    std::u32string u = to_u32(s);
    if (u.size() <= n) return s;
    size_t i = 0, count = 0;
    while (i < s.size() && count < n) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        i += c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        ++count;
    }
    return s.substr(0, i);
}

// Python str(value or default)
inline std::string py_str(const Value& v) {
    if (v.is_string()) return v.str();
    if (v.is_int()) return std::to_string(v.as_int());
    if (v.is_double()) {
        double d = v.as_double();
        if (d == static_cast<double>(static_cast<int64_t>(d))) return std::to_string(static_cast<int64_t>(d)) + ".0";
        return Value(d).dump();
    }
    if (v.is_bool()) return v.truthy() ? "True" : "False";
    if (v.is_null()) return "None";
    return v.dump();
}
inline std::string sor(const Value& v, const std::string& def = "") { return v.truthy() ? py_str(v) : def; }

// dict.get(key, default): default only when the key is missing.
inline Value get_or(const Value& obj, const std::string& key, Value def) {
    return obj.contains(key) ? obj.get(key) : def;
}

// ------------------------------------------------------------------- regex

inline std::regex re(const std::string& pattern, bool icase = false) {
    auto flags = std::regex::ECMAScript | std::regex::optimize;
    if (icase) flags |= std::regex::icase;
    return std::regex(pattern, flags);
}

inline std::string re_sub(const std::string& s, const std::regex& rx, const std::string& fmt) {
    return std::regex_replace(s, rx, fmt);
}

inline std::vector<std::string> re_findall_group(const std::string& s, const std::regex& rx, int group) {
    std::vector<std::string> out;
    for (std::sregex_iterator it(s.begin(), s.end(), rx), end; it != end; ++it) out.push_back((*it)[group].str());
    return out;
}

// ------------------------------------------------------- utils.py equivalents

inline std::string normalize_name(const std::string& text) {
    std::string low = lower(text);
    std::string out;
    out.reserve(low.size());
    for (char c : low)
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out.push_back(c);
    return out;
}

inline std::vector<std::string> get_name_variations(const std::string& text) {
    if (text.empty()) return {};
    std::string s = strip(lower(text));
    std::string clean;
    for (char c : s) {
        unsigned char u = static_cast<unsigned char>(c);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || is_space(u)) clean.push_back(c);
    }
    std::vector<std::string> values = {
        text, s, clean,
        replace_all(clean, " ", "_"), replace_all(clean, " ", "-"), replace_all(clean, " ", ""),
        replace_all(s, " ", "_"), replace_all(s, " ", "-"),
    };
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (auto& v : values)
        if (!v.empty() && seen.insert(v).second) out.push_back(v);
    return out;
}

inline std::string url_quote(const std::string& s, const std::string& safe = "/") {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-' || c == '~' ||
            safe.find(static_cast<char>(c)) != std::string::npos) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

inline std::string url_quote_plus(const std::string& s) {
    std::string q = url_quote(s, " ");
    return replace_all(q, " ", "+");
}

inline std::string urlencode(const std::vector<std::pair<std::string, std::string>>& params) {
    std::vector<std::string> parts;
    for (auto& [k, v] : params) parts.push_back(url_quote_plus(k) + "=" + url_quote_plus(v));
    return join(parts, "&");
}

inline std::string html_escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#x27;"; break;
            default: out.push_back(c);
        }
    }
    return out;
}

// --------------------------------------------------------- environment

inline std::string getenv_str(const std::string& name, const std::string& def = "") {
    std::wstring wname = widen(name);
    DWORD n = GetEnvironmentVariableW(wname.c_str(), nullptr, 0);
    if (n == 0) return def;
    std::wstring buf(n, L'\0');
    DWORD got = GetEnvironmentVariableW(wname.c_str(), buf.data(), n);
    buf.resize(got);
    return narrow(buf);
}
inline bool has_env(const std::string& name) { return GetEnvironmentVariableW(widen(name).c_str(), nullptr, 0) != 0; }

// ntpath.expandvars: %VAR%, $VAR and ${VAR}; unknown names stay as-is.
inline std::string expandvars(const std::string& path) {
    if (path.find('%') == std::string::npos && path.find('$') == std::string::npos) return path;
    std::string out;
    size_t i = 0, n = path.size();
    auto is_var_char = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-'; };
    while (i < n) {
        char c = path[i];
        if (c == '\'') {  // quoted section is copied verbatim
            size_t end = path.find('\'', i + 1);
            if (end == std::string::npos) { out.append(path, i, std::string::npos); break; }
            out.append(path, i, end - i + 1);
            i = end + 1;
        } else if (c == '%') {
            if (i + 1 < n && path[i + 1] == '%') { out.push_back('%'); i += 2; continue; }
            size_t end = path.find('%', i + 1);
            if (end == std::string::npos) { out.append(path, i, std::string::npos); break; }
            std::string var = path.substr(i + 1, end - i - 1);
            if (has_env(var)) out += getenv_str(var);
            else out += "%" + var + "%";
            i = end + 1;
        } else if (c == '$') {
            if (i + 1 < n && path[i + 1] == '$') { out.push_back('$'); i += 2; continue; }
            if (i + 1 < n && path[i + 1] == '{') {
                size_t end = path.find('}', i + 2);
                if (end == std::string::npos) { out.append(path, i, std::string::npos); break; }
                std::string var = path.substr(i + 2, end - i - 2);
                if (has_env(var)) out += getenv_str(var);
                else out += "${" + var + "}";
                i = end + 1;
            } else {
                size_t j = i + 1;
                while (j < n && is_var_char(path[j])) ++j;
                std::string var = path.substr(i + 1, j - i - 1);
                if (!var.empty() && has_env(var)) out += getenv_str(var);
                else out += "$" + var;
                i = j;
            }
        } else {
            out.push_back(c);
            ++i;
        }
    }
    return out;
}

// ------------------------------------------------------------- ntpath

inline bool is_sep(char c) { return c == '\\' || c == '/'; }

inline std::pair<std::string, std::string> splitdrive(const std::string& p) {
    if (p.size() >= 2 && p[1] == ':' && std::isalpha(static_cast<unsigned char>(p[0]))) return {p.substr(0, 2), p.substr(2)};
    if (p.size() >= 2 && is_sep(p[0]) && is_sep(p[1])) {
        // UNC: \\server\share
        size_t a = 2;
        while (a < p.size() && !is_sep(p[a])) ++a;
        if (a >= p.size()) return {p, ""};
        size_t b = a + 1;
        while (b < p.size() && !is_sep(p[b])) ++b;
        return {p.substr(0, b), p.substr(b)};
    }
    return {"", p};
}

inline std::string normpath(const std::string& path) {
    if (path.empty()) return ".";
    std::string p = replace_all(path, "/", "\\");
    if (starts_with(p, "\\\\?\\") || starts_with(p, "\\\\.\\")) return p;
    auto [drive, rest] = splitdrive(p);
    std::string prefix = drive;
    size_t i = 0;
    if (!rest.empty() && rest[0] == '\\') {
        prefix += "\\";
        while (i < rest.size() && rest[i] == '\\') ++i;
    }
    std::vector<std::string> comps;
    std::string cur;
    for (; i <= rest.size(); ++i) {
        if (i == rest.size() || rest[i] == '\\') {
            if (cur.empty() || cur == ".") {
            } else if (cur == "..") {
                if (!comps.empty() && comps.back() != "..") comps.pop_back();
                else if (prefix.empty() || prefix.back() != '\\') comps.push_back("..");
            } else comps.push_back(cur);
            cur.clear();
        } else cur.push_back(rest[i]);
    }
    std::string out = prefix + join(comps, "\\");
    return out.empty() ? "." : out;
}

inline std::string normcase(const std::string& p) { return lower(replace_all(p, "/", "\\")); }
inline std::string norm_key(const std::string& p) { return normcase(normpath(p)); }

inline std::pair<std::string, std::string> split(const std::string& p) {
    auto [d, rest] = splitdrive(p);
    size_t i = rest.size();
    while (i > 0 && !is_sep(rest[i - 1])) --i;
    std::string head = rest.substr(0, i), tail = rest.substr(i);
    std::string stripped = head;
    while (!stripped.empty() && is_sep(stripped.back())) stripped.pop_back();
    if (stripped.empty()) stripped = head;  // keep root separators
    return {d + stripped, tail};
}
inline std::string basename(const std::string& p) { return split(p).second; }
inline std::string dirname(const std::string& p) { return split(p).first; }

inline bool isabs_component(const std::string& p) {
    return (!p.empty() && is_sep(p[0])) || (p.size() >= 2 && p[1] == ':');
}

inline std::string path_join(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return is_sep(a.back()) || a.back() == ':' ? a : a + "\\";
    auto [bd, brest] = splitdrive(b);
    if (!bd.empty()) return b;
    if (is_sep(b[0])) return splitdrive(a).first + b;
    if (is_sep(a.back()) || (a.size() == 2 && a[1] == ':')) return a + b;
    return a + "\\" + b;
}
template <class... Rest>
inline std::string path_join(const std::string& a, const std::string& b, const Rest&... rest) {
    return path_join(path_join(a, b), rest...);
}

// pathlib.Path(p).parts
inline std::vector<std::string> path_parts(const std::string& p) {
    std::vector<std::string> parts;
    auto [d, rest] = splitdrive(replace_all(p, "/", "\\"));
    std::string root;
    if (!rest.empty() && rest[0] == '\\') root = "\\";
    if (!d.empty() || !root.empty()) parts.push_back(d + root);
    std::string cur;
    for (char c : rest) {
        if (c == '\\') {
            if (!cur.empty() && cur != ".") parts.push_back(cur);
            cur.clear();
        } else cur.push_back(c);
    }
    if (!cur.empty() && cur != ".") parts.push_back(cur);
    return parts;
}
inline std::string parts_join(const std::vector<std::string>& parts, size_t count) {
    std::string out;
    for (size_t i = 0; i < count && i < parts.size(); ++i) out = i == 0 ? parts[0] : path_join(out, parts[i]);
    return out;
}

inline std::string path_stem(const std::string& name) {
    size_t dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0) return name;
    return name.substr(0, dot);
}

// ------------------------------------------------------------- filesystem

inline std::wstring fs_path(const std::string& p) {
    std::wstring w = widen(p);
    for (auto& c : w)
        if (c == L'/') c = L'\\';
    if (w.size() >= 240 && w.size() >= 3 && w[1] == L':' && w[2] == L'\\' && w.rfind(L"\\\\?\\", 0) != 0)
        return L"\\\\?\\" + w;
    return w;
}

// Characters Windows rejects in names (and which some Win32 APIs would treat
// as DOS wildcards). Python's os.stat fails on them, so they never "exist".
inline bool has_invalid_path_chars(const std::string& p) {
    size_t start = starts_with(p, "\\\\?\\") ? 4 : 0;
    return p.find_first_of("<>\"|", start) != std::string::npos;
}

inline DWORD attrs(const std::string& p) {
    if (p.empty() || has_invalid_path_chars(p) || p.find_first_of("*?") != std::string::npos) return INVALID_FILE_ATTRIBUTES;
    return GetFileAttributesW(fs_path(p).c_str());
}
inline bool exists(const std::string& p) { return attrs(p) != INVALID_FILE_ATTRIBUTES; }
inline bool isdir(const std::string& p) {
    DWORD a = attrs(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
inline bool isfile(const std::string& p) {
    DWORD a = attrs(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

struct DirEntry {
    std::string name;
    bool is_dir = false;
    bool is_reparse = false;
    uint64_t size = 0;
};

// Optional per-thread memo of directory listings, enabled with ListingCacheScope
// around bulk glob passes (the Ludusavi manifest has ~28k patterns that share
// parent folders).
struct CachedListing {
    bool ok = false;
    std::vector<DirEntry> entries;
};
inline thread_local std::unordered_map<std::string, CachedListing>* g_listing_cache = nullptr;

struct ListingCacheScope {
    ListingCacheScope() : previous(g_listing_cache) {
        if (!previous) g_listing_cache = &cache;
    }
    ~ListingCacheScope() { g_listing_cache = previous; }
    std::unordered_map<std::string, CachedListing> cache;
    std::unordered_map<std::string, CachedListing>* previous;
};

inline bool scandir_uncached(const std::string& dir, std::vector<DirEntry>& out);

inline bool scandir(const std::string& dir, std::vector<DirEntry>& out) {
    if (!g_listing_cache) return scandir_uncached(dir, out);
    std::string key = normcase(dir);
    auto it = g_listing_cache->find(key);
    if (it == g_listing_cache->end()) {
        CachedListing listing;
        listing.ok = scandir_uncached(dir, listing.entries);
        it = g_listing_cache->emplace(key, std::move(listing)).first;
    }
    out = it->second.entries;
    return it->second.ok;
}

inline bool scandir_uncached(const std::string& dir, std::vector<DirEntry>& out) {
    out.clear();
    if (dir.empty() || has_invalid_path_chars(dir) || dir.find_first_of("*?") != std::string::npos) return false;
    std::wstring pattern = fs_path(path_join(dir, "*"));
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        DirEntry e;
        e.name = narrow(fd.cFileName);
        e.is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        e.is_reparse = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        e.size = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        out.push_back(std::move(e));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return true;
}

// os.listdir (raises -> returns false)
inline bool listdir(const std::string& dir, std::vector<std::string>& names) {
    std::vector<DirEntry> entries;
    names.clear();
    if (!scandir(dir, entries)) return false;
    for (auto& e : entries) names.push_back(e.name);
    return true;
}
inline std::vector<std::string> listdir(const std::string& dir) {
    std::vector<std::string> names;
    listdir(dir, names);
    return names;
}

inline uint64_t file_size(const std::string& p) {
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(fs_path(p).c_str(), GetFileExInfoStandard, &data)) return 0;
    return (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
}

// os.walk(top) callback form. fn(current_dir, dirnames&, filenames) may prune
// dirnames. Symlinked/junction directories are not descended (followlinks=False).
// walk_until: like os.walk, but the callback returns false to stop the whole walk
// (the Python code's `break` out of the os.walk loop).
using WalkFn = std::function<bool(const std::string&, std::vector<std::string>&, const std::vector<std::string>&)>;

inline bool walk_until(const std::string& top, const WalkFn& fn) {
    std::vector<DirEntry> entries;
    if (!scandir(top, entries)) return true;
    std::vector<std::string> dirs, files;
    std::unordered_set<std::string> link_dirs;
    for (auto& e : entries) {
        if (e.is_dir) {
            dirs.push_back(e.name);
            if (e.is_reparse) link_dirs.insert(e.name);
        } else {
            files.push_back(e.name);
        }
    }
    if (!fn(top, dirs, files)) return false;
    for (auto& d : dirs) {
        if (link_dirs.count(d)) continue;
        if (!walk_until(path_join(top, d), fn)) return false;
    }
    return true;
}

inline void walk(const std::string& top, const std::function<void(const std::string&, std::vector<std::string>&, const std::vector<std::string>&)>& fn) {
    walk_until(top, [&](const std::string& root, std::vector<std::string>& dirs, const std::vector<std::string>& files) {
        fn(root, dirs, files);
        return true;
    });
}

inline uint64_t dir_size(const std::string& dir, int depth = 0) {
    if (depth > 256) return 0;
    std::vector<DirEntry> entries;
    if (!scandir_uncached(dir, entries)) return 0;
    uint64_t total = 0;
    for (auto& e : entries) {
        if (e.is_dir) {
            if (!e.is_reparse) total += dir_size(path_join(dir, e.name), depth + 1);
        } else {
            total += e.size;
        }
    }
    return total;
}

// utils.path_size
inline uint64_t path_size(const std::string& p) {
    if (isfile(p)) return file_size(p);
    if (isdir(p)) return dir_size(p);
    return 0;
}

// ------------------------------------------------------------------- glob

inline bool has_magic(const std::string& s) { return s.find_first_of("*?[") != std::string::npos; }

// fnmatch with Windows case folding (both sides lowered by caller).
inline bool fnmatch_lower(const std::string& name, const std::string& pat, size_t ni = 0, size_t pi = 0) {
    while (pi < pat.size()) {
        char pc = pat[pi];
        if (pc == '*') {
            while (pi < pat.size() && pat[pi] == '*') ++pi;
            if (pi == pat.size()) return true;
            for (size_t k = ni; k <= name.size(); ++k)
                if (fnmatch_lower(name, pat, k, pi)) return true;
            return false;
        }
        if (ni >= name.size()) return false;
        if (pc == '?') {
            // '?' matches one character (UTF-8 aware).
            unsigned char c = static_cast<unsigned char>(name[ni]);
            ni += c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
            ++pi;
            continue;
        }
        if (pc == '[') {
            size_t end = pat.find(']', pi + 2);
            if (end != std::string::npos) {
                std::string set = pat.substr(pi + 1, end - pi - 1);
                bool negate = !set.empty() && set[0] == '!';
                if (negate) set = set.substr(1);
                bool matched = false;
                char c = name[ni];
                for (size_t k = 0; k < set.size(); ++k) {
                    if (k + 2 < set.size() && set[k + 1] == '-') {
                        if (c >= set[k] && c <= set[k + 2]) matched = true;
                        k += 2;
                    } else if (set[k] == c) matched = true;
                }
                if (matched == negate) return false;
                ++ni;
                pi = end + 1;
                continue;
            }
        }
        if (name[ni] != pc) return false;
        ++ni;
        ++pi;
    }
    return ni == name.size();
}

namespace detail {
inline void glob_impl(const std::string& pathname, bool dironly, std::vector<std::string>& out) {
    auto [dir, base] = split(pathname);
    if (!has_magic(pathname)) {
        if (base.empty()) {
            if (isdir(dir)) out.push_back(pathname);
        } else if (exists(pathname)) {
            out.push_back(pathname);
        }
        return;
    }
    std::vector<std::string> dirs;
    if (dir.empty()) dirs.push_back("");
    else if (dir != pathname && has_magic(dir)) glob_impl(dir, true, dirs);
    else dirs.push_back(dir);

    for (const auto& d : dirs) {
        if (has_magic(base)) {
            std::vector<DirEntry> entries;
            if (!scandir(d.empty() ? "." : d, entries)) continue;
            std::string lpat = lower(base);
            for (auto& e : entries) {
                if (dironly && !e.is_dir) continue;
                if (!e.name.empty() && e.name[0] == '.' && (base.empty() || base[0] != '.')) continue;
                if (fnmatch_lower(lower(e.name), lpat)) out.push_back(d.empty() ? e.name : path_join(d, e.name));
            }
        } else {
            std::string full = d.empty() ? base : path_join(d, base);
            if (base.empty()) {
                if (isdir(d)) out.push_back(full);
            } else if (exists(full) && (!dironly || isdir(full))) {
                out.push_back(full);
            }
        }
    }
}
}  // namespace detail

inline std::vector<std::string> glob(const std::string& pattern) {
    std::vector<std::string> out;
    try {
        detail::glob_impl(pattern, false, out);
    } catch (...) {
        out.clear();
    }
    return out;
}

// "glob if wildcard else [p] if exists" — the idiom used everywhere in the app.
inline std::vector<std::string> glob_or_exists(const std::string& pattern) {
    if (pattern.find_first_of("*?") != std::string::npos) return glob(pattern);
    if (exists(pattern)) return {pattern};
    return {};
}

// --------------------------------------------------------------- file I/O

inline std::optional<std::string> read_file(const std::string& p) {
    HANDLE h = CreateFileW(fs_path(p).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    std::string data;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (1LL << 31)) data.reserve(static_cast<size_t>(size.QuadPart));
    char buf[65536];
    DWORD got = 0;
    while (ReadFile(h, buf, sizeof buf, &got, nullptr) && got > 0) data.append(buf, got);
    CloseHandle(h);
    return data;
}

// First max_bytes characters of a text file (errors="ignore").
inline std::string read_text_prefix(const std::string& p, size_t max_bytes) {
    HANDLE h = CreateFileW(fs_path(p).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::string data(max_bytes, '\0');
    DWORD total = 0, got = 0;
    while (total < max_bytes && ReadFile(h, data.data() + total, static_cast<DWORD>(max_bytes - total), &got, nullptr) && got > 0) total += got;
    CloseHandle(h);
    data.resize(total);
    return data;
}

inline bool write_file(const std::string& p, const std::string& data) {
    std::string tmp = p + ".tmp";
    HANDLE h = CreateFileW(fs_path(tmp).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
    CloseHandle(h);
    if (!ok || written != data.size()) {
        DeleteFileW(fs_path(tmp).c_str());
        return false;
    }
    return MoveFileExW(fs_path(tmp).c_str(), fs_path(p).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

inline Value safe_read_json(const std::string& path, Value def) {
    try {
        if (exists(path)) {
            auto text = read_file(path);
            if (text) return json::parse(*text);
        }
    } catch (...) {
    }
    return def;
}

inline void safe_write_json(const std::string& path, const Value& data) {
    try {
        write_file(path, data.dump(2));
    } catch (...) {
    }
}

inline bool make_dirs(const std::string& p) {
    if (p.empty() || isdir(p)) return true;
    std::string parent = dirname(p);
    if (!parent.empty() && parent != p) make_dirs(parent);
    return CreateDirectoryW(fs_path(p).c_str(), nullptr) != 0 || isdir(p);
}

// ------------------------------------------------------------- misc helpers

inline std::string last_error_message(DWORD err = GetLastError()) {
    wchar_t* buf = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, err, 0,
                   reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::wstring msg = buf ? buf : L"Unknown error";
    if (buf) LocalFree(buf);
    while (!msg.empty() && (msg.back() == L'\n' || msg.back() == L'\r' || msg.back() == L'.')) msg.pop_back();
    return narrow(msg);
}

inline std::string now_stamp(const char* fmt) {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_s(&tm, &t);
    char buf[64];
    std::strftime(buf, sizeof buf, fmt, &tm);
    return buf;
}

// Ordered string set (insertion order), mirrors dict.fromkeys dedupe.
inline std::vector<std::string> dedupe(const std::vector<std::string>& values) {
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (auto& v : values)
        if (seen.insert(v).second) out.push_back(v);
    return out;
}

// ThreadPoolExecutor.map with bounded workers; results keep input order.
template <class T, class R>
std::vector<R> parallel_map(const std::vector<T>& items, size_t max_workers, const std::function<R(const T&)>& fn) {
    std::vector<R> results(items.size());
    if (items.empty()) return results;
    std::atomic<size_t> next{0};
    size_t workers = std::max<size_t>(1, std::min(max_workers, items.size()));
    std::vector<std::thread> threads;
    for (size_t w = 0; w < workers; ++w) {
        threads.emplace_back([&]() {
            while (true) {
                size_t i = next.fetch_add(1);
                if (i >= items.size()) break;
                try {
                    results[i] = fn(items[i]);
                } catch (...) {
                }
            }
        });
    }
    for (auto& t : threads) t.join();
    return results;
}

// difflib.SequenceMatcher(None, a, b).ratio()
inline double sequence_ratio(const std::string& a8, const std::string& b8) {
    std::u32string a = to_u32(a8), b = to_u32(b8);
    size_t la = a.size(), lb = b.size();
    if (la + lb == 0) return 1.0;
    std::unordered_map<char32_t, std::vector<size_t>> b2j;
    for (size_t j = 0; j < lb; ++j) b2j[b[j]].push_back(j);
    if (lb >= 200) {
        size_t ntest = lb / 100 + 1;
        for (auto it = b2j.begin(); it != b2j.end();) {
            if (it->second.size() > ntest) it = b2j.erase(it);
            else ++it;
        }
    }
    auto longest = [&](size_t alo, size_t ahi, size_t blo, size_t bhi) {
        size_t besti = alo, bestj = blo, bestsize = 0;
        std::unordered_map<size_t, size_t> j2len;
        for (size_t i = alo; i < ahi; ++i) {
            std::unordered_map<size_t, size_t> newj2len;
            auto it = b2j.find(a[i]);
            if (it != b2j.end()) {
                for (size_t j : it->second) {
                    if (j < blo) continue;
                    if (j >= bhi) break;
                    size_t k = (j > 0 && j2len.count(j - 1) ? j2len[j - 1] : 0) + 1;
                    newj2len[j] = k;
                    if (k > bestsize) {
                        besti = i - k + 1;
                        bestj = j - k + 1;
                        bestsize = k;
                    }
                }
            }
            j2len.swap(newj2len);
        }
        // Junk-free extension (no isjunk function, but popular elements may be junked).
        auto isbjunk = [&](char32_t c) { return lb >= 200 && b2j.find(c) == b2j.end(); };
        while (besti > alo && bestj > blo && !isbjunk(b[bestj - 1]) && a[besti - 1] == b[bestj - 1]) { --besti; --bestj; ++bestsize; }
        while (besti + bestsize < ahi && bestj + bestsize < bhi && !isbjunk(b[bestj + bestsize]) && a[besti + bestsize] == b[bestj + bestsize]) ++bestsize;
        while (besti > alo && bestj > blo && isbjunk(b[bestj - 1]) && a[besti - 1] == b[bestj - 1]) { --besti; --bestj; ++bestsize; }
        while (besti + bestsize < ahi && bestj + bestsize < bhi && isbjunk(b[bestj + bestsize]) && a[besti + bestsize] == b[bestj + bestsize]) ++bestsize;
        return std::tuple<size_t, size_t, size_t>{besti, bestj, bestsize};
    };
    size_t matches = 0;
    std::vector<std::tuple<size_t, size_t, size_t, size_t>> queue{{0, la, 0, lb}};
    while (!queue.empty()) {
        auto [alo, ahi, blo, bhi] = queue.back();
        queue.pop_back();
        auto [i, j, k] = longest(alo, ahi, blo, bhi);
        if (k) {
            matches += k;
            if (alo < i && blo < j) queue.emplace_back(alo, i, blo, j);
            if (i + k < ahi && j + k < bhi) queue.emplace_back(i + k, ahi, j + k, bhi);
        }
    }
    return 2.0 * static_cast<double>(matches) / static_cast<double>(la + lb);
}

}  // namespace util
