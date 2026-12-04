// updater.py: GitHub release check and update downloads.
#pragma once

#include "file_ops.hpp"

namespace updater {

inline std::vector<int64_t> version_tuple(const std::string& value) {
    std::string cleaned = util::lower(util::strip(value));
    while (!cleaned.empty() && cleaned[0] == 'v') cleaned.erase(0, 1);
    cleaned = util::replace_all(cleaned, "-", ".");
    std::vector<int64_t> parts;
    size_t start = 0;
    while (start <= cleaned.size()) {
        size_t dot = cleaned.find('.', start);
        std::string piece = cleaned.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
        std::string digits;
        for (char c : piece)
            if (c >= '0' && c <= '9') digits.push_back(c);
        if (!digits.empty()) {
            try { parts.push_back(std::stoll(digits)); } catch (...) {}
        }
        if (dot == std::string::npos) break;
        start = dot + 1;
    }
    if (parts.empty()) parts.push_back(0);
    return parts;
}

inline bool is_newer_version(const std::string& latest, const std::string& current) { return version_tuple(latest) > version_tuple(current); }

inline Value get_settings_payload() {
    return Value(Object{
        {"app_name", config::APP_NAME},
        {"creator", config::APP_CREATOR},
        {"current_version", config::APP_VERSION},
        {"repo_url", config::GITHUB_REPO_URL},
        {"check_url", config::UPDATE_CHECK_URL},
        {"configured", true},
        {"installer_name_example", config::INSTALLER_BASENAME + "-" + config::APP_VERSION + ".exe"},
        {"portable_name_example", config::PORTABLE_BASENAME + "-" + config::APP_VERSION + ".zip"},
        {"exe_name", config::APP_EXE_NAME},
        {"downloads_dir", config::downloads_dir()},
    });
}

inline Value check_for_updates() {
    Value release;
    try {
        release = http::get_json(config::UPDATE_CHECK_URL, 12, {{"Accept", "application/vnd.github+json"}, {"User-Agent", "GhostHunterPro"}});
    } catch (const std::exception& e) {
        return Value(Object{{"ok", false}, {"configured", true}, {"error", std::string("Update check failed: ") + e.what()}});
    }
    std::string latest = util::strip(util::sor(release.get("tag_name")));
    std::string body = util::sor(release.get("body"));
    std::string installer_name = latest.empty() ? "" : config::INSTALLER_BASENAME + "-" + latest + ".exe";
    std::string portable_name = latest.empty() ? "" : config::PORTABLE_BASENAME + "-" + latest + ".zip";
    std::string installer_url, portable_url;
    for (auto& asset : release.get("assets").arr()) {
        std::string name = util::sor(asset.get("name"));
        std::string url = util::sor(asset.get("browser_download_url"));
        if (name == installer_name) installer_url = url;
        else if (name == portable_name) portable_url = url;
    }
    return Value(Object{
        {"ok", true},
        {"configured", true},
        {"current_version", config::APP_VERSION},
        {"latest_version", latest},
        {"update_available", !latest.empty() && is_newer_version(latest, config::APP_VERSION)},
        {"installer_url", installer_url},
        {"portable_url", portable_url},
        {"release_notes", body},
        {"release_page", config::GITHUB_REPO_URL + "/releases/latest"},
    });
}

inline Value download_asset(const std::string& url) {
    if (url.empty()) return Value(Object{{"ok", false}, {"error", "No download URL available."}});
    try {
        std::string dir = config::downloads_dir();
        util::make_dirs(dir);
        std::string path_part = url.substr(0, url.find_first_of("?#"));
        std::string file_name = util::basename(util::replace_all(path_part, "/", "\\"));
        if (file_name.empty()) file_name = "update.bin";
        std::string target = util::path_join(dir, file_name);
        std::string data = http::get(url, 60, {{"User-Agent", "GhostHunterPro"}});
        if (!util::write_file(target, data)) throw std::runtime_error(util::last_error_message());
        return Value(Object{{"ok", true}, {"path", target}, {"folder", dir}});
    } catch (const std::exception& e) {
        return Value(Object{{"ok", false}, {"error", std::string("Download failed: ") + e.what()}});
    }
}

inline Value open_releases_page() {
    fileops::shell_open(config::GITHUB_REPO_URL + "/releases");
    return Value(Object{{"ok", true}});
}

inline Value launch_installer(const std::string& path) {
    if (!util::exists(path)) return Value(Object{{"ok", false}, {"error", "Installer file not found."}});
    HINSTANCE r = ShellExecuteW(nullptr, L"open", util::widen(path).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(r) <= 32) return Value(Object{{"ok", false}, {"error", "Could not launch installer: " + util::last_error_message()}});
    return Value(Object{{"ok", true}});
}

}  // namespace updater
