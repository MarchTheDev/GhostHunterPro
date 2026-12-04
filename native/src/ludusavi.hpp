// ludusavi_manifest.py: bundled Windows save-location index.
#pragma once

#include "save_scanner.hpp"

namespace ludusavi {

struct Index {
    Value entries{Array{}};
    std::unordered_map<std::string, std::vector<size_t>> by_appid;
    std::unordered_map<std::string, std::vector<size_t>> by_name;
};

inline const Index& index() {
    static const Index idx = [] {
        Index out;
        try {
            Value data = json::parse(config::resource_bytes(L"LUDUSAVI_JSON"));
            if (data.is_array()) out.entries = std::move(data);
        } catch (...) {
        }
        const Array& arr = out.entries.arr();
        for (size_t i = 0; i < arr.size(); ++i) {
            const Value& entry = arr[i];
            std::string appid = util::sor(entry.get("appid"));
            std::vector<std::string> ids;
            if (entry.get("appids").truthy()) {
                for (auto& id : entry.get("appids").arr()) ids.push_back(util::py_str(id));
            } else if (!appid.empty()) {
                ids.push_back(appid);
            }
            for (auto& id : ids)
                if (!id.empty()) out.by_appid[id].push_back(i);
            std::vector<std::string> aliases;
            if (entry.get("aliases").truthy()) {
                for (auto& a : entry.get("aliases").arr()) aliases.push_back(util::py_str(a));
            } else {
                aliases.push_back(util::py_str(util::get_or(entry, "name", "")));
            }
            for (auto& a : aliases) {
                std::string token = util::normalize_name(a);
                if (!token.empty()) out.by_name[token].push_back(i);
            }
        }
        return out;
    }();
    return idx;
}

inline std::string expand(const std::string& value) {
    std::string home = util::getenv_str("USERPROFILE", config::home_dir());
    const std::vector<std::pair<std::string, std::string>> repl = {
        {"<home>", home},
        {"<winAppData>", util::getenv_str("APPDATA", util::path_join(home, "AppData", "Roaming"))},
        {"<winLocalAppData>", util::getenv_str("LOCALAPPDATA", util::path_join(home, "AppData", "Local"))},
        {"<winDocuments>", util::path_join(home, "Documents")},
        {"<winPublic>", util::getenv_str("PUBLIC", "C:\\Users\\Public")},
        {"<winSavedGames>", util::path_join(home, "Saved Games")},
        {"<winProgramData>", util::getenv_str("PROGRAMDATA", "C:\\ProgramData")},
    };
    std::string v = value;
    for (auto& [k, r] : repl) v = util::replace_all(v, k, r);
    return util::normpath(util::expandvars(util::replace_all(v, "/", "\\")));
}

inline bool has_wildcard(const std::string& p) { return p.find_first_of("*?") != std::string::npos; }

inline Value manifest_path_entry(const std::string& path, const Value& item, const std::string& description) {
    return Value(Object{
        {"path", path},
        {"category", util::get_or(item, "category", "Save Files")},
        {"description", description},
        {"source", "ludusavi_manifest"},
        {"risk", "caution"},
        {"size", static_cast<int64_t>(util::path_size(path))},
        {"is_dir", util::isdir(path)},
    });
}

// Reverse-match exact existing manifest paths across all Windows roots.
inline Value discover_existing_manifest_games() {
    util::ListingCacheScope listing_cache;
    Value found(Object{});
    for (auto& entry : index().entries.arr()) {
        std::string appid = util::sor(entry.get("appid"));
        if (appid.empty()) continue;
        Array matches;
        for (auto& item : entry.get("paths").arr()) {
            std::string pattern = expand(util::sor(item.get("path")));
            for (auto& path : util::glob_or_exists(pattern)) matches.push_back(manifest_path_entry(path, item, "Save folder"));
        }
        if (!matches.empty()) {
            found.set(appid, Value(Object{
                                 {"appid", appid},
                                 {"name", util::sor(entry.get("name"), "Game files (AppID: " + appid + ")")},
                                 {"paths", Value(std::move(matches))},
                                 {"sources", Value(Array{})},
                                 {"manifest_backed", true},
                             }));
        }
    }
    return found;
}

// Prefer the game container over a deep matched save file.
inline std::string container_for_wildcard(const std::string& pattern, const std::string& matched) {
    static const std::unordered_set<std::string> generic = {"saved", "savegames", "saves", "profiles", "profile", "config", "configs", "characters"};
    auto parts = util::path_parts(pattern);
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0 && generic.count(util::lower(parts[i]))) {
            std::string candidate = util::parts_join(parts, i);
            if (util::isdir(candidate)) return candidate;
        }
    }
    return matched;
}

inline std::vector<Value> find_paths(const Value& game) {
    const Index& idx = index();
    std::string appid = util::sor(game.get("appid"));
    std::string name = util::normalize_name(util::sor(game.get("name")));
    const std::vector<size_t>* entries = nullptr;
    auto a = idx.by_appid.find(appid);
    if (a != idx.by_appid.end() && !a->second.empty()) entries = &a->second;
    else {
        auto n = idx.by_name.find(name);
        if (n != idx.by_name.end()) entries = &n->second;
    }
    std::vector<Value> output;
    if (!entries) return output;
    std::unordered_set<std::string> seen;
    for (size_t i : *entries) {
        const Value& entry = idx.entries.arr()[i];
        for (auto& item : entry.get("paths").arr()) {
            std::string pattern = expand(util::sor(item.get("path")));
            for (auto path : util::glob_or_exists(pattern)) {
                if (has_wildcard(pattern)) path = container_for_wildcard(pattern, path);
                if (!seen.insert(util::normcase(path)).second) continue;
                bool is_save = util::py_str(item.get("category")) == "Save Files";
                output.push_back(manifest_path_entry(path, item, is_save ? "Save folder" : "Configuration folder"));
            }
        }
    }
    return output;
}

}  // namespace ludusavi
