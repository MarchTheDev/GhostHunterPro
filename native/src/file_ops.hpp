// file_ops.py: delete / open / backup leftovers.
#pragma once

#include "unified_search.hpp"

#include <shellapi.h>

#pragma comment(lib, "shell32.lib")

namespace fileops {

// Set by the window layer: shows a folder picker on the UI thread.
inline std::function<std::optional<std::string>(const std::string& title, const std::string& initial_dir)> pick_folder;

struct OsError : std::runtime_error {
    OsError(DWORD code, const std::string& path)
        : std::runtime_error("[WinError " + std::to_string(code) + "] " + util::last_error_message(code) + ": '" + path + "'"), code(code) {}
    DWORD code;
    bool permission() const { return code == ERROR_ACCESS_DENIED || code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION; }
};

inline const std::unordered_set<std::string>& blocked_names() {
    static const std::unordered_set<std::string> names = {"documents", "appdata", "local", "locallow", "windows", "system32",
                                                          "program files", "program files (x86)", "programdata", "users", "steam"};
    return names;
}

// shutil.rmtree semantics, but never follows a junction/symlink: a link found
// inside the tree is removed as a link, its target is left untouched.
inline void remove_tree(const std::string& dir) {
    std::vector<util::DirEntry> entries;
    if (!util::scandir_uncached(dir, entries)) {
        DWORD err = GetLastError();
        if (err != ERROR_FILE_NOT_FOUND && err != ERROR_NO_MORE_FILES) throw OsError(err, dir);
    }
    for (auto& e : entries) {
        std::string full = util::path_join(dir, e.name);
        if (e.is_dir && !e.is_reparse) {
            remove_tree(full);
        } else if (e.is_dir) {
            if (!RemoveDirectoryW(util::fs_path(full).c_str())) throw OsError(GetLastError(), full);
        } else {
            if (!DeleteFileW(util::fs_path(full).c_str())) throw OsError(GetLastError(), full);
        }
    }
    if (!RemoveDirectoryW(util::fs_path(dir).c_str())) throw OsError(GetLastError(), dir);
}

inline Value delete_paths(const std::vector<std::string>& paths) {
    auto collapsed = scan::collapse_selected_paths(paths);
    std::stable_sort(collapsed.begin(), collapsed.end(), [](const std::string& a, const std::string& b) {
        return util::to_u32(util::normpath(a)).size() > util::to_u32(util::normpath(b)).size();
    });
    int64_t deleted = 0;
    Array failed;
    auto fail = [&](const std::string& path, const std::string& message) { failed.push_back(Value(Object{{"path", path}, {"message", message}})); };
    for (auto& path : collapsed) {
        try {
            std::string normalized = util::normpath(path);
            std::string base = util::lower(util::basename(normalized));
            if (blocked_names().count(base)) {
                fail(path, "Protected system folder");
                continue;
            }
            DWORD a = util::attrs(normalized);
            if (a == INVALID_FILE_ATTRIBUTES) {
                fail(path, "Path not found");
                continue;
            }
            if (!(a & FILE_ATTRIBUTE_DIRECTORY)) {
                if (!DeleteFileW(util::fs_path(normalized).c_str())) throw OsError(GetLastError(), normalized);
            } else if (a & FILE_ATTRIBUTE_REPARSE_POINT) {
                fail(path, "Cannot call rmtree on a symbolic link");
                continue;
            } else {
                remove_tree(normalized);
            }
            ++deleted;
        } catch (const OsError& e) {
            fail(path, e.permission() ? "Permission denied. Try running as Administrator." : e.what());
        } catch (const std::exception& e) {
            fail(path, e.what());
        }
    }
    return Value(Object{{"ok", true}, {"deleted", deleted}, {"failed", Value(std::move(failed))}});
}

inline void shell_open(const std::string& target) {
    ShellExecuteW(nullptr, L"open", util::widen(target).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

inline Value open_path(const std::string& path) {
    try {
        std::string target = util::normpath(path);
        if (!util::exists(target)) return Value(Object{{"ok", false}, {"error", "Path not found"}});
        if (util::isfile(target)) {
            std::wstring args = L"/select," + util::widen(target);
            ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        } else {
            shell_open(target);
        }
        return Value(Object{{"ok", true}});
    } catch (const std::exception& e) {
        return Value(Object{{"ok", false}, {"error", e.what()}});
    }
}

inline std::string safe_component(const std::string& s) {
    std::string out;
    for (char c : s) out.push_back(std::string("<>:\"/\\|?*").find(c) != std::string::npos ? '_' : c);
    return out;
}

inline std::string size_label(uint64_t size) {
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double value = static_cast<double>(size);
    int index = 0;
    while (value >= 1024 && index < 4) {
        value /= 1024;
        ++index;
    }
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.1f %s", value, units[index]);
    return buf;
}

// shutil.copytree / copy2
inline void copy_tree(const std::string& src, const std::string& dst, int depth = 0) {
    if (depth > 128) return;
    if (!CreateDirectoryW(util::fs_path(dst).c_str(), nullptr)) throw OsError(GetLastError(), dst);
    std::vector<util::DirEntry> entries;
    util::scandir_uncached(src, entries);
    for (auto& e : entries) {
        std::string s = util::path_join(src, e.name), d = util::path_join(dst, e.name);
        if (e.is_dir) copy_tree(s, d, depth + 1);
        else if (!CopyFileW(util::fs_path(s).c_str(), util::fs_path(d).c_str(), TRUE)) throw OsError(GetLastError(), s);
    }
}

inline void copy_any(const std::string& src, const std::string& dst) {
    if (util::isdir(src)) copy_tree(src, dst);
    else if (!CopyFileW(util::fs_path(src).c_str(), util::fs_path(dst).c_str(), FALSE)) throw OsError(GetLastError(), src);
}

inline std::string crlf(const std::vector<std::string>& lines) { return util::join(lines, "\r\n"); }

inline std::string game_appid_or_unknown(const Value& game) { return game.contains("appid") ? util::py_str(game.get("appid")) : "Unknown"; }

inline std::optional<std::string> ask_destination(const std::string& title) {
    if (!pick_folder) return std::nullopt;
    return pick_folder(title, util::path_join(config::home_dir(), "Downloads"));
}

inline Value backup_path(const std::string& path, const Value& game_in) {
    if (!util::exists(path)) return Value(Object{{"ok", false}, {"error", "Path no longer exists."}});
    auto destination = ask_destination("Choose backup destination");
    if (!destination || destination->empty()) return Value(Object{{"ok", false}, {"cancelled", true}});
    Value game = game_in.is_object() ? game_in : Value(Object{});
    std::string safe_name = safe_component(util::sor(game.get("name"), "Game"));
    std::string stamp = util::now_stamp("%d-%m-%Y %H-%M-%S");
    std::string category = util::sor(game.get("backup_type"), "Game data");
    std::string folder_name = safe_name + " - " + game_appid_or_unknown(game) + " - " + safe_component(category) + " - " + stamp;
    std::string folder = util::path_join(*destination, folder_name);
    std::string source_name = util::basename(util::normpath(path));
    if (util::exists(folder)) return Value(Object{{"ok", false}, {"error", "A backup folder named '" + folder_name + "' already exists."}});
    std::string temp_folder;
    try {
        for (int attempt = 0; attempt < 100 && temp_folder.empty(); ++attempt) {
            std::string candidate = util::path_join(*destination, "GhostHunterBackup_" + std::to_string(GetTickCount64()) + "_" + std::to_string(attempt));
            if (CreateDirectoryW(util::fs_path(candidate).c_str(), nullptr)) temp_folder = candidate;
        }
        if (temp_folder.empty()) throw OsError(GetLastError(), *destination);
        copy_any(path, util::path_join(temp_folder, source_name));
        uint64_t size = util::path_size(path);
        std::vector<std::string> info = {"Ghost Hunter Pro Backup",
                                         "",
                                         "Game Name: " + util::py_str(util::get_or(game, "name", "")),
                                         "AppID: " + util::py_str(util::get_or(game, "appid", "")),
                                         "Backup Type: " + util::py_str(util::get_or(game, "backup_type", "Game data")),
                                         "Original Location: " + util::normpath(path),
                                         "Backup Size: " + size_label(size)};
        util::write_file(util::path_join(temp_folder, "Backup Info.txt"), crlf(info));
        if (!MoveFileExW(util::fs_path(temp_folder).c_str(), util::fs_path(folder).c_str(), MOVEFILE_COPY_ALLOWED)) throw OsError(GetLastError(), temp_folder);
        return Value(Object{{"ok", true}, {"destination", folder}});
    } catch (const std::exception& e) {
        if (!temp_folder.empty() && util::exists(temp_folder)) {
            try { remove_tree(temp_folder); } catch (...) {}
        }
        return Value(Object{{"ok", false}, {"error", std::string("Backup copy failed: ") + e.what()}});
    }
}

inline Value backup_game(const Value& game_in) {
    Value game = game_in.is_object() ? game_in : Value(Object{});
    std::vector<Value> paths;
    for (auto& item : game.get("paths").arr())
        if (util::exists(util::sor(item.get("path")))) paths.push_back(item);
    if (paths.empty()) return Value(Object{{"ok", false}, {"error", "No existing paths are available to back up."}});
    auto destination = ask_destination("Choose game backup destination");
    if (!destination || destination->empty()) return Value(Object{{"ok", false}, {"cancelled", true}});
    std::string safe_name = safe_component(util::sor(game.get("name"), "Game"));
    std::string stamp = util::now_stamp("%d-%m-%Y %H-%M-%S");
    std::string folder = util::path_join(*destination, safe_name + " - " + game_appid_or_unknown(game) + " - Full Backup - " + stamp);
    if (util::exists(folder)) return Value(Object{{"ok", false}, {"error", "That game backup folder already exists."}});
    try {
        if (!util::make_dirs(folder)) throw OsError(GetLastError(), folder);
        std::vector<std::string> lines = {"Ghost Hunter Pro Backup",
                                          "",
                                          "Game Name: " + util::py_str(util::get_or(game, "name", "")),
                                          "AppID: " + util::py_str(util::get_or(game, "appid", "")),
                                          "",
                                          "Backed Up Items:",
                                          ""};
        uint64_t total = 0;
        for (size_t i = 0; i < paths.size(); ++i) {
            const Value& item = paths[i];
            std::string source = util::sor(item.get("path"));
            char prefix[16];
            std::snprintf(prefix, sizeof prefix, "%02zu - ", i + 1);
            std::string target_name = prefix + util::basename(util::normpath(source));
            uint64_t size = item.get("size").truthy() ? static_cast<uint64_t>(item.get("size").as_int()) : util::path_size(source);
            total += size;
            copy_any(source, util::path_join(folder, target_name));
            std::string label = util::sor(item.get("description"), util::sor(item.get("category"), "Game data"));
            lines.push_back(std::to_string(i + 1) + ". " + label);
            lines.push_back("   Original Location: " + util::normpath(source));
            lines.push_back("   Backup Folder/File: " + target_name);
            lines.push_back("   Size: " + size_label(size));
            lines.push_back("");
        }
        lines.push_back("Total Size: " + size_label(total));
        util::write_file(util::path_join(folder, "Backup Info.txt"), crlf(lines));
        return Value(Object{{"ok", true}, {"destination", folder}});
    } catch (const std::exception& e) {
        return Value(Object{{"ok", false}, {"error", e.what()}});
    }
}

}  // namespace fileops
