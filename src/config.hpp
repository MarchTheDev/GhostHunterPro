// config.py + embedded data (rules.json, Ludusavi index, UI files).
#pragma once

#include <string>

#include "util.hpp"

namespace config {

inline const std::string APP_NAME = "Ghost Hunter Pro";
inline const std::string APP_VERSION = "3.2";
inline const std::string APP_CREATOR = "TheMarch88";
inline const std::string APP_TITLE = APP_NAME + " v" + APP_VERSION;

inline const std::string STORE_SEARCH_URL = "https://store.steampowered.com/api/storesearch/";
inline const std::string APP_DETAILS_URL = "https://store.steampowered.com/api/appdetails";
inline const std::string BONKER_API_URL = "https://api.bonker.dev/api/appdetails";
inline const std::string IGDB_PROXY_URL = "https://ambidex-igdb.netlify.app/api/igdb";

inline const std::string APP_EXE_NAME = "GhostHunterPro.exe";
inline const std::string INSTALLER_BASENAME = "GhostHunterPro-Setup";
inline const std::string PORTABLE_BASENAME = "GhostHunterPro-Portable";
inline const std::string UPDATE_REPO_OWNER = "MarchTheDev";
inline const std::string UPDATE_REPO_NAME = "GhostHunterPro-GUI";
inline const std::string GITHUB_REPO_URL = "https://github.com/" + UPDATE_REPO_OWNER + "/" + UPDATE_REPO_NAME;
inline const std::string UPDATE_CHECK_URL = "https://api.github.com/repos/" + UPDATE_REPO_OWNER + "/" + UPDATE_REPO_NAME + "/releases/latest";

inline std::string home_dir() {
    std::string home = util::getenv_str("USERPROFILE");
    if (home.empty()) home = util::getenv_str("HOMEDRIVE") + util::getenv_str("HOMEPATH");
    return home;
}

inline std::string run_dir() {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    return util::dirname(util::narrow(std::wstring(buf, n)));
}

inline const std::string& data_dir() {
    static const std::string dir = [] {
        std::string base = util::getenv_str("APPDATA");
        if (base.empty()) base = util::getenv_str("LOCALAPPDATA");
        if (base.empty()) base = run_dir();
        std::string d = util::path_join(base, "GhostHunterPro");
        util::make_dirs(d);
        DWORD a = GetFileAttributesW(util::fs_path(d).c_str());
        if (a != INVALID_FILE_ATTRIBUTES) SetFileAttributesW(util::fs_path(d).c_str(), a | FILE_ATTRIBUTE_HIDDEN);
        return d;
    }();
    return dir;
}

inline std::string state_file() { return util::path_join(data_dir(), "ghosthunter_state.json"); }
inline std::string steam_cache_file() { return util::path_join(data_dir(), "ghosthunter_appcache.json"); }
inline std::string pcgw_cache_file() { return util::path_join(data_dir(), "ghosthunter_pcgw_cache.json"); }
inline std::string igdb_cache_file() { return util::path_join(data_dir(), "ghosthunter_igdb_cache.json"); }
inline std::string legacy_data_dir() {
    std::string roaming = util::getenv_str("APPDATA");
    return roaming.empty() ? "" : util::path_join(roaming, "GhostHunterPro");
}
inline std::string legacy_state_file() { return util::path_join(home_dir(), ".ghost_hunter_state.json"); }
inline std::string legacy_steam_cache_file() { return util::path_join(home_dir(), ".ghost_hunter_steam_cache.json"); }
inline std::string downloads_dir() { return util::path_join(home_dir(), "Downloads", "GhostHunterPro"); }

inline Value default_state() {
    return Value(Object{
        {"archived_appids", Value(Array{})},
        {"excluded_games", Value(Object{})},
        {"search_history", Value(Array{})},
        {"theme", "mono"},
        {"font", "georgia"},
        {"custom_theme_color", "#d946ef"},
        {"custom_theme_color_2", "#fb7185"},
        {"custom_theme_use_second_color", false},
        {"custom_theme_presets", Value(Array{})},
        {"font_size", 100},
    });
}

// ------------------------------------------------------------ resources

inline std::string resource_bytes(const wchar_t* name) {
    HRSRC res = FindResourceW(nullptr, name, RT_RCDATA);
    if (!res) return {};
    HGLOBAL loaded = LoadResource(nullptr, res);
    if (!loaded) return {};
    DWORD size = SizeofResource(nullptr, res);
    const char* data = static_cast<const char*>(LockResource(loaded));
    return data ? std::string(data, size) : std::string();
}

inline const Value& rules() {
    static const Value r = [] {
        try {
            return json::parse(resource_bytes(L"RULES_JSON"));
        } catch (...) {
            return Value(Object{});
        }
    }();
    return r;
}

inline const Value& known_games() { return rules().get("known_games"); }

}  // namespace config
