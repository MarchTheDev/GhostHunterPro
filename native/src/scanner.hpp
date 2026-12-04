// scanner.py (ScanEngine): installed-game discovery and AppID leftover index.
#pragma once

#include "steam_api.hpp"

namespace scan {

inline const std::vector<std::string> CRACK_EMU_NAMES = {
    "Steam\\CODEX", "Steam\\RUNE", "OnlineFix", "EMPRESS", "GSE Saves", "SmartSteamEmu", "Goldberg SteamEmu Saves",
    "Goldberg UplayEmu Saves", "SKIDROW", "STEAMRIP", "anadius\\LSX emu\\achievement_watcher", "ALI213", "STAR",
};

inline std::vector<std::pair<std::string, std::string>> env_map() {
    std::string user = util::has_env("USERPROFILE") ? util::getenv_str("USERPROFILE") : "%USERPROFILE%";
    std::string local = util::has_env("LOCALAPPDATA") ? util::getenv_str("LOCALAPPDATA") : "%LOCALAPPDATA%";
    return {
        {"{APPDATA}", util::has_env("APPDATA") ? util::getenv_str("APPDATA") : "%APPDATA%"},
        {"{LOCAL}", local},
        {"{LOCALLOW}", util::path_join(user, "AppData", "LocalLow")},
        {"{DOCS}", util::path_join(user, "Documents")},
        {"{PUBLICDOCS}", util::path_join(util::getenv_str("PUBLIC", "C:\\Users\\Public"), "Documents")},
        {"{TEMP}", util::path_join(local, "Temp")},
        {"{PROGRAMDATA}", util::has_env("PROGRAMDATA") ? util::getenv_str("PROGRAMDATA") : "%PROGRAMDATA%"},
        {"{USERPROFILE}", user},
        {"{SAVEDGAMES}", util::path_join(user, "Saved Games")},
        {"{STEAM}", "C:\\Program Files (x86)\\Steam"},
    };
}

inline std::string expand_template(const std::string& tmpl) {
    std::string value = tmpl;
    for (auto& [k, v] : env_map()) value = util::replace_all(value, k, v);
    return value;
}

inline std::vector<std::string> collapse_selected_paths(const std::vector<std::string>& paths) {
    std::vector<std::string> normalized;
    std::unordered_set<std::string> seen;
    for (auto& p : paths) {
        std::string norm = util::norm_key(p);
        if (!seen.insert(norm).second) continue;
        normalized.push_back(util::normpath(p));
    }
    std::stable_sort(normalized.begin(), normalized.end(), [](const std::string& a, const std::string& b) { return a.size() < b.size(); });
    std::vector<std::string> kept, kept_norm;
    for (auto& p : normalized) {
        std::string norm = util::norm_key(p);
        bool nested = std::any_of(kept_norm.begin(), kept_norm.end(), [&](const std::string& parent) {
            return norm == parent || util::starts_with(norm, parent + "\\");
        });
        if (nested) continue;
        kept.push_back(p);
        kept_norm.push_back(norm);
    }
    return kept;
}

inline std::string reg_string(HKEY hive, const std::wstring& key, const std::wstring& value) {
    HKEY h;
    if (RegOpenKeyExW(hive, key.c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) return "";
    wchar_t buf[2048];
    DWORD size = sizeof buf, type = 0;
    std::string out;
    if (RegQueryValueExW(h, value.c_str(), nullptr, &type, reinterpret_cast<BYTE*>(buf), &size) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        size_t chars = size / sizeof(wchar_t);
        while (chars > 0 && buf[chars - 1] == L'\0') --chars;
        out = util::narrow(std::wstring(buf, chars));
    }
    RegCloseKey(h);
    return out;
}

inline std::optional<std::string> detect_steam_install_path() {
    const std::pair<HKEY, std::wstring> locations[] = {
        {HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam"},
        {HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam"},
        {HKEY_CURRENT_USER, L"Software\\Valve\\Steam"},
    };
    for (auto& [hive, key] : locations) {
        std::string p = reg_string(hive, key, L"InstallPath");
        if (!p.empty() && util::isdir(p)) return p;
    }
    for (const char* c : {"C:\\Program Files (x86)\\Steam", "C:\\Program Files\\Steam", "D:\\Steam", "D:\\Games\\Steam", "E:\\Steam", "E:\\Games\\Steam"})
        if (util::isdir(c)) return std::string(c);
    return std::nullopt;
}

inline std::vector<std::string> steam_library_paths() {
    std::string steam_dir = detect_steam_install_path().value_or(expand_template("{STEAM}"));
    std::vector<std::string> libraries;
    std::string steamapps = util::path_join(steam_dir, "steamapps");
    if (util::isdir(steamapps)) libraries.push_back(steamapps);
    std::string libraryfolders = util::path_join(steamapps, "libraryfolders.vdf");
    if (util::isfile(libraryfolders)) {
        auto text = util::read_file(libraryfolders);
        if (text) {
            static const std::regex rx = util::re("\"path\"\\s+\"([^\"]+)\"");
            for (auto& raw : util::re_findall_group(*text, rx, 1)) {
                std::string p = util::path_join(util::replace_all(raw, "\\\\", "\\"), "steamapps");
                if (util::isdir(p)) libraries.push_back(p);
            }
        }
    }
    for (char drive = 'C'; drive <= 'Z'; ++drive)
        for (const char* tail : {"SteamLibrary\\steamapps", "Steam\\steamapps", "Games\\Steam\\steamapps"}) {
            std::string candidate = std::string(1, drive) + ":\\" + tail;
            if (util::isdir(candidate)) libraries.push_back(candidate);
        }
    std::vector<std::string> result;
    std::unordered_set<std::string> seen;
    for (auto& p : libraries)
        if (seen.insert(util::norm_key(p)).second) result.push_back(p);
    return result;
}

struct InstalledEntry {
    std::string name;
    std::string path;
};

class EntryCollector {
public:
    void add(const std::string& name, const std::string& install_location) {
        std::string loc = util::strip(install_location);
        if (loc.empty() || !util::exists(loc)) return;
        if (!seen_.insert(util::norm_key(loc)).second) return;
        std::string display = util::strip(name);
        if (display.empty()) display = util::basename(util::normpath(loc));
        if (display.empty()) return;
        entries.push_back({display, loc});
    }
    std::vector<InstalledEntry> entries;

private:
    std::unordered_set<std::string> seen_;
};

inline std::vector<std::string> dedupe_existing_paths(const std::vector<std::string>& paths) {
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (auto& p : paths) {
        if (p.empty()) continue;
        std::string norm = util::norm_key(p);
        if (seen.count(norm) || !util::exists(p)) continue;
        seen.insert(norm);
        out.push_back(p);
    }
    return out;
}

inline std::vector<InstalledEntry> epic_installed_entries() {
    EntryCollector c;
    std::string programdata = util::getenv_str("PROGRAMDATA", "C:\\ProgramData");
    for (auto& dir : dedupe_existing_paths({util::path_join(programdata, "Epic", "EpicGamesLauncher", "Data", "Manifests")})) {
        for (auto& file : util::listdir(dir)) {
            if (!util::ends_with(util::lower(file), ".item")) continue;
            try {
                auto text = util::read_file(util::path_join(dir, file));
                if (!text) continue;
                Value data = json::parse(*text);
                std::string display = util::sor(data.get("DisplayName"), util::sor(data.get("DisplayNameClean"), util::sor(data.get("AppName"))));
                c.add(display, util::sor(data.get("InstallLocation")));
            } catch (...) {
            }
        }
    }
    for (auto& file : dedupe_existing_paths({util::path_join(programdata, "Epic", "UnrealEngineLauncher", "LauncherInstalled.dat"),
                                             util::path_join(programdata, "Epic", "EpicGamesLauncher", "Data", "LauncherInstalled.dat")})) {
        try {
            auto text = util::read_file(file);
            if (!text) continue;
            Value data = json::parse(*text);
            for (auto& item : data.get("InstallationList").arr()) {
                std::string ns = util::lower(util::sor(item.get("NamespaceId")));
                std::string display = util::sor(item.get("DisplayName"), util::sor(item.get("AppName")));
                if (ns == "ue" || ns == "uefn") continue;
                std::string ld = util::lower(display);
                if (util::starts_with(ld, "ue_") || util::contains(ld, "unreal engine")) continue;
                c.add(display, util::sor(item.get("InstallLocation")));
            }
        } catch (...) {
        }
    }
    return c.entries;
}

inline std::vector<std::wstring> reg_subkeys(HKEY root) {
    std::vector<std::wstring> out;
    wchar_t name[512];
    for (DWORD i = 0;; ++i) {
        DWORD len = 512;
        if (RegEnumKeyExW(root, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        out.emplace_back(name, len);
    }
    return out;
}

inline std::vector<InstalledEntry> gog_registry_entries() {
    EntryCollector c;
    const std::pair<HKEY, std::wstring> game_roots[] = {
        {HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\GOG.com\\Games"},
        {HKEY_LOCAL_MACHINE, L"SOFTWARE\\GOG.com\\Games"},
        {HKEY_CURRENT_USER, L"SOFTWARE\\GOG.com\\Games"},
    };
    for (auto& [hive, path] : game_roots) {
        HKEY root;
        if (RegOpenKeyExW(hive, path.c_str(), 0, KEY_READ, &root) != ERROR_SUCCESS) continue;
        for (auto& sub : reg_subkeys(root)) {
            std::wstring full = path + L"\\" + sub;
            std::string location;
            for (const wchar_t* v : {L"path", L"PATH", L"workingDir"}) {
                location = reg_string(hive, full, v);
                if (!location.empty()) break;
            }
            std::string display;
            for (const wchar_t* v : {L"gameName", L"gamename", L"name"}) {
                display = reg_string(hive, full, v);
                if (!display.empty()) break;
            }
            c.add(display, location);
        }
        RegCloseKey(root);
    }
    const std::pair<HKEY, std::wstring> uninstall_roots[] = {
        {HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
        {HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
        {HKEY_CURRENT_USER, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall"},
    };
    for (auto& [hive, path] : uninstall_roots) {
        HKEY root;
        if (RegOpenKeyExW(hive, path.c_str(), 0, KEY_READ, &root) != ERROR_SUCCESS) continue;
        for (auto& sub : reg_subkeys(root)) {
            std::wstring full = path + L"\\" + sub;
            std::string publisher = reg_string(hive, full, L"Publisher");
            if (!util::contains(util::lower(publisher), "gog") && !util::contains(util::lower(util::narrow(sub)), "gog")) continue;
            c.add(reg_string(hive, full, L"DisplayName"), reg_string(hive, full, L"InstallLocation"));
        }
        RegCloseKey(root);
    }
    return c.entries;
}

inline std::vector<InstalledEntry> gog_installed_entries() {
    EntryCollector c;
    for (auto& e : gog_registry_entries()) c.add(e.name, e.path);
    std::vector<std::string> roots = {"C:\\GOG Games", "D:\\GOG Games", "E:\\GOG Games"};
    for (const char* env : {"PROGRAMFILES", "PROGRAMFILES(X86)"}) {
        std::string base = util::getenv_str(env);
        if (!base.empty()) roots.push_back(util::path_join(base, "GOG Galaxy", "Games"));
    }
    for (auto& root : dedupe_existing_paths(roots))
        for (auto& name : util::listdir(root)) {
            std::string full = util::path_join(root, name);
            if (util::isdir(full)) c.add(name, full);
        }
    return c.entries;
}

// discover_installed_games -> ordered {appid: game}
inline Value discover_installed_games(SteamAPI& steam) {
    Value catalog(Object{});
    auto add_game = [&](const std::string& appid, const std::string& name, const std::string& source, const Value& extra) {
        if (appid.empty()) return;
        if (!catalog.contains(appid)) {
            catalog.set(appid, Value(Object{
                                   {"appid", appid},
                                   {"name", name},
                                   {"sources", Value(Array{})},
                                   {"header_image", util::get_or(extra, "header_image", "")},
                                   {"short_description", util::get_or(extra, "short_description", "")},
                                   {"developers", util::get_or(extra, "developers", Value(Array{}))},
                                   {"publishers", util::get_or(extra, "publishers", Value(Array{}))},
                                   {"local_only", util::get_or(extra, "local_only", false)},
                               }));
        }
        Value& entry = catalog[appid];
        if (!name.empty() && (!entry.get("name").truthy() || util::starts_with(util::py_str(util::get_or(entry, "name", "")), "Unknown Game")))
            entry.set("name", name);
        for (const char* key : {"header_image", "short_description", "developers", "publishers"})
            if (extra.get(key).truthy() && !entry.get(key).truthy()) entry.set(key, extra.get(key));
        bool has = false;
        for (auto& s : entry.get("sources").arr())
            if (s.str() == source) has = true;
        if (!has) entry["sources"].push_back(source);
    };
    auto strip_keys = [](const Value& v) {
        Value out(Object{});
        v.obj().for_each([&](const std::string& k, const Value& val) {
            if (k != "appid" && k != "name") out.set(k, val);
        });
        return out;
    };

    static const std::regex name_rx = util::re("\"name\"\\s+\"([^\"]+)\"");
    static const std::regex dir_rx = util::re("\"installdir\"\\s+\"([^\"]+)\"");
    for (auto& steamapps : steam_library_paths()) {
        if (!util::isdir(steamapps)) continue;
        for (auto& file : util::listdir(steamapps)) {
            if (!(util::starts_with(file, "appmanifest_") && util::ends_with(file, ".acf"))) continue;
            std::string appid = file.substr(12, file.size() - 16);
            std::string name, install_dir;
            auto content = util::read_file(util::path_join(steamapps, file));
            if (content) {
                std::smatch m;
                if (std::regex_search(*content, m, name_rx)) name = m[1].str();
                if (std::regex_search(*content, m, dir_rx)) install_dir = m[1].str();
            }
            std::string final_name = !name.empty() ? name : !install_dir.empty() ? install_dir : "Unknown Game (" + appid + ")";
            Value normalized = steam.seed_cache_entry(appid, final_name);
            add_game(appid, normalized.get("name").str(), "Steam", strip_keys(normalized));
        }
    }
    auto add_store = [&](const std::vector<InstalledEntry>& entries, const std::string& source) {
        for (auto& e : entries) {
            std::string display = util::strip(e.name);
            if (display.empty()) continue;
            auto resolved = steam.resolve_candidate_name(display);
            if (resolved) {
                add_game(util::py_str(resolved->get("appid")), util::py_str(resolved->get("name")), source, strip_keys(*resolved));
            } else {
                add_game("local:" + util::normalize_name(display), display, source, Value(Object{{"local_only", true}}));
            }
        }
    };
    add_store(epic_installed_entries(), "Epic");
    add_store(gog_installed_entries(), "GOG");
    return catalog;
}

inline std::vector<std::string> emulator_metadata_appids(const std::string& folder, const std::string& fallback) {
    std::set<std::string> ids;
    if (util::isdigit_str(fallback)) ids.insert(fallback);
    static const std::regex rx = util::re("(?:steam[ _-]?)?app[_ -]?id[^0-9]{0,12}(\\d{3,10})", true);
    int checked = 0;
    size_t root_parts = util::path_parts(folder).size();
    bool stop = false;
    util::walk(folder, [&](const std::string& root, std::vector<std::string>& dirs, const std::vector<std::string>& files) {
        if (stop) { dirs.clear(); return; }
        if (util::path_parts(root).size() - root_parts > 2) { dirs.clear(); return; }
        for (auto& name : files) {
            if (checked >= 30) { stop = true; dirs.clear(); return; }
            std::string low = util::lower(name);
            bool ok = util::ends_with(low, ".txt") || util::ends_with(low, ".json") || util::ends_with(low, ".ini") || util::ends_with(low, ".cfg") ||
                      util::contains(low, "appid") || util::contains(low, "steam");
            if (!ok) continue;
            ++checked;
            std::string text = util::read_text_prefix(util::path_join(root, name), 131072);
            try {
                for (auto& v : util::re_findall_group(text, rx, 1)) ids.insert(v);
            } catch (...) {
            }
        }
    });
    return {ids.begin(), ids.end()};
}

// build_library_index -> {appid: [path entries]}
inline Value build_library_index() {
    Value index(Object{});
    auto add_path = [&](const std::string& appid, const std::string& path, const std::string& category, const std::string& description,
                        const std::string& risk = "safe") {
        if (appid == "7" || appid == "760" || appid == "8006" || appid == "241100") return;
        if (!util::isdigit_str(appid) || !util::exists(path)) return;
        Value& bucket = index[appid];
        if (!bucket.is_array()) bucket = Value(Array{});
        std::string norm = util::norm_key(path);
        for (auto& item : bucket.arr())
            if (util::norm_key(item.get("path").str()) == norm) return;
        bucket.push_back(Value(Object{
            {"path", path},
            {"category", category},
            {"description", description},
            {"risk", risk},
            {"size", static_cast<int64_t>(util::path_size(path))},
            {"is_dir", util::isdir(path)},
        }));
    };

    std::vector<std::string> bases;
    for (const char* env : {"APPDATA", "LOCALAPPDATA"}) {
        std::string v = util::getenv_str(env);
        if (!v.empty()) bases.push_back(v);
    }
    std::string userprofile = util::getenv_str("USERPROFILE");
    if (!userprofile.empty()) {
        bases.push_back(util::path_join(userprofile, "AppData", "LocalLow"));
        bases.push_back(util::path_join(userprofile, "Documents"));
    }
    bases.push_back(util::path_join(util::getenv_str("PUBLIC", "C:\\Users\\Public"), "Documents"));
    std::string localappdata = util::getenv_str("LOCALAPPDATA");
    if (!localappdata.empty()) bases.push_back(util::path_join(localappdata, "Temp"));
    std::string programdata = util::getenv_str("PROGRAMDATA");
    if (!programdata.empty()) bases.push_back(programdata);

    const std::vector<std::tuple<std::string, std::string, std::string>> crack_meta = {
        {"Steam\\CODEX", "Crack Leftovers (CODEX)", "CODEX save/config data"},
        {"Steam\\RUNE", "Crack Leftovers (RUNE)", "RUNE emulator data"},
        {"OnlineFix", "Crack Leftovers (OnlineFix)", "OnlineFix data"},
        {"EMPRESS", "Crack Leftovers (EMPRESS)", "EMPRESS data"},
        {"GSE Saves", "Crack Leftovers (GSE)", "Goldberg Steam Emu saves"},
        {"SmartSteamEmu", "Crack Leftovers (SSE)", "SmartSteamEmu data"},
        {"Goldberg SteamEmu Saves", "Crack Leftovers (Goldberg)", "Goldberg emulator saves"},
        {"Goldberg UplayEmu Saves", "Crack Leftovers (Goldberg)", "Goldberg Uplay emulator saves"},
        {"SKIDROW", "Crack Leftovers (SKIDROW)", "SKIDROW save data"},
        {"STEAMRIP", "Crack Leftovers (STEAMRIP)", "STEAMRIP game data"},
        {"anadius\\LSX emu\\achievement_watcher", "Crack Leftovers (anadius)", "anadius emulator data"},
        {"ALI213", "Crack Leftovers (ALI213)", "ALI213 crack data"},
        {"STAR", "Crack Leftovers (STAR)", "STAR app cache by AppID"},
    };

    for (auto& base : bases) {
        if (!util::isdir(base)) continue;
        for (auto& emu : CRACK_EMU_NAMES) {
            std::string root = util::path_join(base, emu);
            if (!util::isdir(root)) continue;
            std::string category = "Crack Leftovers", description = "Crack leftover data";
            for (auto& [k, c, d] : crack_meta)
                if (k == emu) { category = c; description = d; }
            std::vector<std::string> entries;
            if (!util::listdir(root, entries)) continue;
            for (auto& entry : entries) {
                std::string full = util::path_join(root, entry);
                if (util::isdigit_str(entry) && util::isdir(full)) {
                    if (emu == "STAR") {
                        std::vector<std::string> users;
                        for (auto& n : util::listdir(full))
                            if (util::isdir(util::path_join(full, n))) users.push_back(n);
                        if (!users.empty()) {
                            for (auto& u : users) add_path(entry, util::path_join(full, u), category, "STAR per-user save data");
                        } else {
                            add_path(entry, full, category, description);
                        }
                    } else {
                        auto resolved = emulator_metadata_appids(full, entry);
                        if (emu == "GSE Saves") resolved.push_back(entry + "0");
                        for (auto& id : util::dedupe(resolved)) add_path(id, full, category, description);
                    }
                } else if (util::isdir(full)) {
                    for (auto& sub : util::listdir(full)) {
                        std::string sub_full = util::path_join(full, sub);
                        if (util::isdigit_str(sub) && util::exists(sub_full)) add_path(sub, sub_full, category, description);
                    }
                }
            }
        }
    }

    std::string steam_dir = detect_steam_install_path().value_or(expand_template("{STEAM}"));
    const std::vector<std::tuple<std::string, std::string, std::string, std::string>> steam_dirs = {
        {util::path_join(steam_dir, "steamapps", "shadercache"), "Steam Shader Cache", "Compiled shader cache", "safe"},
        {util::path_join(steam_dir, "steamapps", "workshop", "content"), "Steam Workshop", "Workshop content", "safe"},
        {util::path_join(steam_dir, "steamapps", "compatdata"), "Steam CompatData", "Compatibility / Proton data", "safe"},
        {util::path_join(steam_dir, "userdata"), "Steam Userdata", "Steam cloud saves / configs", "caution"},
    };
    for (auto& [dir, category, description, risk] : steam_dirs) {
        if (!util::isdir(dir)) continue;
        if (util::lower(util::basename(dir)) == "userdata") {
            for (auto& user : util::listdir(dir)) {
                std::string user_dir = util::path_join(dir, user);
                if (!util::isdir(user_dir)) continue;
                for (auto& appid : util::listdir(user_dir)) {
                    std::string full = util::path_join(user_dir, appid);
                    if (util::isdigit_str(appid) && util::exists(full)) add_path(appid, full, category, description, risk);
                }
            }
        } else {
            for (auto& appid : util::listdir(dir)) {
                std::string full = util::path_join(dir, appid);
                if (util::isdigit_str(appid) && util::exists(full)) add_path(appid, full, category, description, risk);
            }
        }
    }
    for (auto& steamapps : steam_library_paths()) {
        const std::vector<std::tuple<std::string, std::string, std::string>> extra = {
            {util::path_join(steamapps, "shadercache"), "Steam Shader Cache", "Compiled shader cache"},
            {util::path_join(steamapps, "workshop", "content"), "Steam Workshop", "Workshop content"},
            {util::path_join(steamapps, "compatdata"), "Steam CompatData", "Compatibility / Proton data"},
        };
        for (auto& [dir, category, description] : extra) {
            if (!util::isdir(dir)) continue;
            for (auto& appid : util::listdir(dir)) {
                std::string full = util::path_join(dir, appid);
                if (util::isdigit_str(appid) && util::exists(full)) add_path(appid, full, category, description, "safe");
            }
        }
    }
    return index;
}

}  // namespace scan
