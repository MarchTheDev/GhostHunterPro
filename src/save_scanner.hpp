// save_scanner.py (SaveScanner): curated rules, title variants, common save
// locations and PCGamingWiki lookups.
#pragma once

#include "scanner.hpp"

namespace saves {

using PathList = std::vector<Value>;

inline std::vector<std::pair<std::string, std::string>> env_map() {
    std::string user = util::getenv_str("USERPROFILE", config::home_dir());
    std::string pf86 = util::getenv_str("PROGRAMFILES(X86)", util::getenv_str("PROGRAMFILES", "C:\\Program Files (x86)"));
    return {
        {"{APPDATA}", util::getenv_str("APPDATA", util::path_join(user, "AppData", "Roaming"))},
        {"{LOCAL}", util::getenv_str("LOCALAPPDATA", util::path_join(user, "AppData", "Local"))},
        {"{LOCALLOW}", util::path_join(user, "AppData", "LocalLow")},
        {"{DOCS}", util::path_join(user, "Documents")},
        {"{PUBLICDOCS}", util::path_join(util::getenv_str("PUBLIC", "C:\\Users\\Public"), "Documents")},
        {"{PROGRAMDATA}", util::getenv_str("PROGRAMDATA", "C:\\ProgramData")},
        {"{USERPROFILE}", user},
        {"{SAVEDGAMES}", util::path_join(user, "Saved Games")},
        {"{STEAM}", "C:\\Program Files (x86)\\Steam"},
        {"{UBISOFT}", util::path_join(pf86, "Ubisoft", "Ubisoft Game Launcher")},
    };
}

inline std::string env_value(const std::string& key) {
    for (auto& [k, v] : env_map())
        if (k == key) return v;
    return "";
}

inline std::string expand_vars(const std::string& value) {
    std::string result = value;
    for (auto& [k, v] : env_map()) result = util::replace_all(result, k, v);
    return util::expandvars(result);
}

inline std::vector<std::string> dedupe_ci(const std::vector<std::string>& values, size_t limit = 32) {
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (auto& raw : values) {
        std::string v = util::strip(raw);
        if (v.empty()) continue;
        if (!seen.insert(util::lower(v)).second) continue;
        out.push_back(v);
        if (out.size() >= limit) break;
    }
    return out;
}

// ------------------------------------------------------------- known rules

inline const Value* known_rule_for_name(const std::string& name) {
    static const std::unordered_map<std::string, const Value*> by_alias = [] {
        std::unordered_map<std::string, const Value*> m;
        const Object& rules = config::known_games().obj();
        for (size_t i = 0; i < rules.size(); ++i) {
            const Value& rule = rules.value_at(i);
            std::vector<std::string> keys = {util::py_str(util::get_or(rule, "name", ""))};
            for (auto& a : rule.get("aliases").arr()) keys.push_back(util::py_str(a));
            for (auto& k : keys) m.emplace(util::normalize_name(k), &rule);  // first rule wins
        }
        return m;
    }();
    std::string norm = util::normalize_name(name);
    if (norm.empty()) return nullptr;
    if (const Value* direct = config::known_games().obj().get_ptr(norm)) return direct;
    auto it = by_alias.find(norm);
    return it == by_alias.end() ? nullptr : it->second;
}

inline std::vector<std::string> rule_names(const Value& rule) {
    std::vector<std::string> out = {util::py_str(util::get_or(rule, "name", ""))};
    for (auto& a : rule.get("aliases").arr()) out.push_back(util::py_str(a));
    return out;
}

inline std::vector<std::string> title_save_folder_variants(const std::string& name) {
    std::string raw = util::strip(name);
    if (raw.empty()) return {};
    std::string cleaned = raw;
    for (const char* sym : {"\xE2\x84\xA2", "\xC2\xAE", "\xC2\xA9"}) cleaned = util::replace_all(cleaned, sym, "");
    cleaned = util::strip(util::replace_all(cleaned, "(TM)", ""));
    std::vector<std::string> variants;
    auto add = [&](const std::string& v) {
        if (std::find(variants.begin(), variants.end(), v) == variants.end()) variants.push_back(v);
    };
    add(raw);
    add(cleaned);
    static const std::regex suffix = util::re(
        "\\s*(?:-|:|\xE2\x80\x93|\xE2\x80\x94)?\\s*(?:remastered|remake|definitive edition|complete edition|director'?s cut|game of the year "
        "edition|goty edition)$",
        true);
    for (auto v : std::vector<std::string>(variants)) {
        std::string stripped = util::strip(util::re_sub(v, suffix, ""));
        if (!stripped.empty() && stripped != v) add(stripped);
    }
    static const std::vector<std::pair<std::regex, std::string>> roman = {
        {util::re("\\bPart\\s+1\\b", true), "Part I"}, {util::re("\\bPart\\s+I\\b", true), "Part 1"},
        {util::re("\\bPart\\s+2\\b", true), "Part II"}, {util::re("\\bPart\\s+II\\b", true), "Part 2"},
        {util::re("\\bII\\b", true), "2"},              {util::re("\\bIII\\b", true), "3"},
        {util::re("\\bIV\\b", true), "4"},
    };
    for (auto v : std::vector<std::string>(variants))
        for (auto& [rx, rep] : roman) {
            std::string converted = util::strip(util::re_sub(v, rx, rep));
            if (!converted.empty() && converted != v) add(converted);
        }
    std::vector<std::string> out;
    for (auto& v : variants)
        if (!v.empty()) out.push_back(v);
    return out;
}

inline std::vector<std::string> folder_names_for_game(const Value& game) {
    std::string raw = util::strip(util::sor(game.get("name")));
    std::vector<std::string> values = title_save_folder_variants(raw);
    for (auto variant : std::vector<std::string>(values))
        for (auto& v : util::get_name_variations(variant)) values.push_back(v);
    if (!raw.empty()) {
        static const std::regex rx = util::re("\\s*[-+:|]?\\s*(demo|playtest|soundtrack|dedicated server)$", true);
        values.push_back(util::strip(util::re_sub(raw, rx, "")));
    }
    if (const Value* rule = known_rule_for_name(raw)) {
        values.push_back(util::sor(rule->get("name")));
        for (auto& a : rule->get("aliases").arr()) values.push_back(util::py_str(a));
    }
    return dedupe_ci(values, 48);
}

inline std::vector<std::string> people_for_game(const Value& game) {
    std::vector<std::string> values;
    for (const char* key : {"developers", "publishers"})
        for (auto& n : game.get(key).arr()) {
            std::string clean = util::strip(util::sor(n));
            if (!clean.empty()) values.push_back(clean);
        }
    return dedupe_ci(values, 10);
}

inline std::vector<std::string> saved_games_folder_candidates(const std::string& game_name) {
    static const char* roots[] = {"{SAVEDGAMES}\\{GAME}", "{SAVEDGAMES}\\*\\{GAME}", "{DOCS}\\{GAME}", "{DOCS}\\*\\{GAME}"};
    static const char* subs[] = {"",           "\\savedata",        "\\SaveData",         "\\SAVEGAMES",     "\\SaveGames",
                                 "\\savegames", "\\saves",           "\\Saves",            "\\PERSISTENT",    "\\PERSISTENT\\PLAYER",
                                 "\\users\\*", "\\users\\*\\savedata", "\\users\\*\\SaveData", "\\users\\*\\saves", "\\users\\*\\Saves",
                                 "\\*\\savedata", "\\*\\SaveData",   "\\*\\SAVEGAMES",     "\\*\\saves",      "\\*\\Saves"};
    std::vector<std::string> out;
    for (auto* r : roots)
        for (auto* s : subs) out.push_back(util::replace_all(std::string(r) + s, "{GAME}", game_name));
    return out;
}

inline std::string nice_description(const std::string& description, const std::string& source) {
    std::string low = util::lower(source);
    if (source.empty() || low == "heuristic" || low == "common pattern" || low == "verified" || low == "save scan" || low == "known rule")
        return description;
    return description + " (" + source + ")";
}

inline std::optional<Value> path_entry(const std::string& path, const std::string& category, const std::string& description, const std::string& source = "") {
    if (path.empty() || !util::exists(path)) return std::nullopt;
    return Value(Object{
        {"path", path},
        {"category", category},
        {"description", nice_description(description, source)},
        {"source", source.empty() ? "common_pattern" : source},
        {"risk", "caution"},
        {"size", static_cast<int64_t>(util::path_size(path))},
        {"is_dir", util::isdir(path)},
    });
}

inline void add_matches(PathList& results, std::unordered_set<std::string>& seen, const std::string& pattern, const std::string& category,
                        const std::string& description, const std::string& source = "") {
    std::string expanded = expand_vars(pattern);
    for (auto& match : util::glob_or_exists(expanded)) {
        auto entry = path_entry(match, category, description, source);
        if (!entry) continue;
        if (!seen.insert(util::norm_key(entry->get("path").str())).second) continue;
        results.push_back(*entry);
    }
}

inline void sort_by_category_path(PathList& items) {
    std::stable_sort(items.begin(), items.end(), [](const Value& a, const Value& b) {
        std::string ca = util::py_str(a.get("category")), cb = util::py_str(b.get("category"));
        if (ca != cb) return ca < cb;
        return util::lower(a.get("path").str()) < util::lower(b.get("path").str());
    });
}

inline PathList common_save_paths(const Value& game) {
    auto game_names = folder_names_for_game(game);
    auto people = people_for_game(game);
    PathList results;
    std::unordered_set<std::string> seen;

    if (const Value* rule = known_rule_for_name(util::sor(game.get("name")))) {
        bool save_and_config = rule->get("save_and_config").truthy();
        for (auto& p : rule->get("patterns").arr()) {
            std::string pattern = util::py_str(p);
            std::string category = util::contains(util::lower(pattern), "config") ? "Config Files" : "Save Files";
            std::string description = save_and_config ? "Save and config folder" : (category == "Config Files" ? "Config folder" : "Save folder");
            if (save_and_config) category = "Save & Config Files";
            add_matches(results, seen, pattern, category, description, "Known rule");
        }
        if (rule->get("patterns_only").truthy()) {
            sort_by_category_path(results);
            return results;
        }
    }

    using T = std::tuple<const char*, const char*, const char*>;
    static const std::vector<T> templates = {
        {"{APPDATA}\\Godot\\app_userdata\\{GAME}", "Save Files", "Godot app_userdata save folder"},
        {"{LOCAL}\\{GAME}\\Saved\\SaveGames", "Save Files", "Unreal Engine SaveGames folder"},
        {"{LOCAL}\\{GAME}\\Saved", "Save Files", "Unreal Engine Saved folder"},
        {"{LOCAL}\\{GAME}\\Saved\\Config", "Config Files", "Unreal Engine config folder"},
        {"{SAVEDGAMES}\\{GAME}", "Save Files", "Windows Saved Games folder"},
        {"{DOCS}\\My Games\\{GAME}", "Save Files", "Documents My Games folder"},
        {"{DOCS}\\{GAME}", "Save Files", "Documents game folder"},
        {"{APPDATA}\\{GAME}", "Save Files", "Roaming app data folder"},
        {"{LOCAL}\\{GAME}", "Save Files", "Local app data folder"},
        {"{LOCALLOW}\\{GAME}", "Save Files", "LocalLow app data folder"},
        {"{APPDATA}\\*\\Epic\\*\\{GAME}", "Save Files", "Epic nested user save folder"},
        {"{LOCAL}\\*\\Epic\\*\\{GAME}", "Save Files", "Epic nested local save folder"},
    };
    static const std::vector<T> unity_templates = {
        {"{LOCALLOW}\\{GAME}", "Save Files", "Unity LocalLow save folder"},
        {"{LOCALLOW}\\{GAME}\\*\\*", "Save Files", "Unity LocalLow nested save"},
        {"{LOCAL}\\{GAME}\\data", "Save Files", "Game data folder"},
        {"{LOCAL}\\{GAME}\\profiles", "Save Files", "Game profiles folder"},
        {"{SAVEDGAMES}\\{GAME}\\*", "Save Files", "Saved Games nested folder"},
        {"{DOCS}\\{GAME}\\*", "Save Files", "Documents nested folder"},
    };
    static const std::vector<T> person_templates = {
        {"{APPDATA}\\{PERSON}\\{GAME}", "Save Files", "Developer/publisher Roaming folder"},
        {"{LOCAL}\\{PERSON}\\{GAME}", "Save Files", "Developer/publisher Local folder"},
        {"{LOCAL}\\{PERSON}\\{GAME}\\SaveGames", "Save Files", "Developer/publisher SaveGames folder"},
        {"{LOCAL}\\{PERSON}\\{GAME}\\Saved", "Save Files", "Developer/publisher Saved folder"},
        {"{LOCAL}\\{PERSON}\\{GAME}\\Saved\\SaveGames", "Save Files", "Developer/publisher Saved SaveGames folder"},
        {"{LOCAL}\\{PERSON}\\{GAME}\\Saved\\Config", "Config Files", "Developer/publisher config folder"},
        {"{LOCALLOW}\\{PERSON}\\{GAME}", "Save Files", "Unity LocalLow developer folder"},
        {"{APPDATA}\\{PERSON}\\Epic\\*\\{GAME}", "Save Files", "Publisher Epic nested user save folder"},
        {"{LOCAL}\\{PERSON}\\Epic\\*\\{GAME}", "Save Files", "Publisher Epic nested local save folder"},
    };

    for (auto& game_name : game_names) {
        for (auto& [t, c, d] : unity_templates) add_matches(results, seen, util::replace_all(t, "{GAME}", game_name), c, d);
        for (auto& [t, c, d] : templates) add_matches(results, seen, util::replace_all(t, "{GAME}", game_name), c, d);
        for (auto& candidate : saved_games_folder_candidates(game_name))
            add_matches(results, seen, candidate, "Save Files", "Saved Games/Documents save folder");
        for (auto& person : people)
            for (auto& [t, c, d] : person_templates)
                add_matches(results, seen, util::replace_all(util::replace_all(t, "{PERSON}", person), "{GAME}", game_name), c, d);
    }
    sort_by_category_path(results);
    return results;
}

// ------------------------------------------------------------ PCGamingWiki

inline std::mutex& pcgw_mutex() {
    static std::mutex m;
    return m;
}

inline std::string pcgw_cache_key(const Value& game) {
    std::string appid = util::strip(util::sor(game.get("appid")));
    if (util::isdigit_str(appid)) return "steam:" + appid;
    return "name:" + util::normalize_name(util::py_str(util::get_or(game, "name", "")));
}

inline std::optional<Value> pcgw_api_json(const std::vector<std::pair<std::string, std::string>>& params, double timeout = 6) {
    try {
        return http::get_json("https://www.pcgamingwiki.com/w/api.php?" + util::urlencode(params), timeout,
                              {{"User-Agent", "GhostHunterPro/SaveScanner"}});
    } catch (...) {
        return std::nullopt;
    }
}

inline std::string pcgw_page_title(const Value& game) {
    std::string appid = util::strip(util::sor(game.get("appid")));
    if (util::isdigit_str(appid)) {
        auto data = pcgw_api_json({{"action", "cargoquery"},
                                   {"tables", "Infobox_game"},
                                   {"fields", "Infobox_game._pageName=Page"},
                                   {"where", "Infobox_game.Steam_AppID HOLDS \"" + appid + "\""},
                                   {"format", "json"}});
        if (data) {
            const auto& rows = data->get("cargoquery").arr();
            if (!rows.empty()) {
                std::string title = util::py_str(rows[0].get("title").get("Page"));
                if (rows[0].get("title").get("Page").truthy()) return title;
            }
        }
    }
    std::string name = util::strip(util::sor(game.get("name")));
    if (name.empty()) return "";
    auto data = pcgw_api_json({{"action", "opensearch"}, {"search", name}, {"redirects", "resolve"}, {"limit", "1"}, {"format", "json"}});
    if (data && data->is_array() && data->arr().size() > 1 && data->arr()[1].truthy()) return util::py_str(data->arr()[1].arr()[0]);
    return "";
}

inline std::string pcgw_wikitext(const std::string& title) {
    if (title.empty()) return "";
    auto data = pcgw_api_json({{"action", "parse"}, {"format", "json"}, {"page", title}, {"prop", "wikitext"}});
    if (!data) return "";
    const Value& v = data->get("parse").get("wikitext").get("*");
    return v.is_null() ? "" : util::py_str(v);
}

inline std::string strip_wiki_markup(const std::string& text) {
    std::string value = text;
    const std::vector<std::pair<std::string, std::string>> replacements = {
        {"{{p|appdata}}", "{APPDATA}"},         {"{{p|localappdata}}", "{LOCAL}"}, {"{{p|userprofile}}", "{USERPROFILE}"},
        {"{{p|documents}}", "{DOCS}"},          {"{{p|savedgames}}", "{SAVEDGAMES}"}, {"{{p|programdata}}", "{PROGRAMDATA}"},
        {"{{p|public}}", util::getenv_str("PUBLIC", "C:\\Users\\Public")}, {"{{p|steam}}", "{STEAM}"},
    };
    for (auto& [from, to] : replacements) value = util::replace_all_icase(value, from, to);
    static const std::regex link_rx = util::re("\\[https?://[^\\s\\]]+\\s+([^\\]]+)\\]");
    static const std::regex wiki_rx = util::re("\\[\\[([^\\]|]+\\|)?([^\\]]+)\\]\\]");
    static const std::regex tag_rx = util::re("<[^>]+>");
    static const std::regex tmpl_rx = util::re("\\{\\{[^{}]*\\}\\}");
    value = util::re_sub(value, link_rx, "$1");
    value = util::re_sub(value, wiki_rx, "$2");
    value = util::replace_all(util::replace_all(value, "&lt;", "<"), "&gt;", ">");
    value = util::re_sub(value, tag_rx, "*");
    value = util::re_sub(value, tmpl_rx, "");
    value = util::replace_all(value, "[*]", "*");
    return util::strip(value);
}

// Locate the "Game data" section exactly like the original regex
// (=+\s*Game data\s*=+.*?)(?:\n=+\s*(?:Video|...)\s*=+|\Z) without
// running std::regex over the whole page.
inline std::string pcgw_game_data_section(const std::string& wikitext) {
    std::string low = util::lower(wikitext);
    if (low.size() != wikitext.size()) {
        low = wikitext;
        for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    auto ws = [](char c) { return util::is_space(static_cast<unsigned char>(c)); };
    size_t start = std::string::npos, heading_end = 0;
    for (size_t i = 0; i < low.size() && start == std::string::npos; ++i) {
        if (low[i] != '=') continue;
        size_t j = i;
        while (j < low.size() && low[j] == '=') ++j;
        size_t k = j;
        while (k < low.size() && ws(low[k])) ++k;
        if (low.compare(k, 9, "game data") != 0) { i = j - 1; continue; }
        k += 9;
        while (k < low.size() && ws(low[k])) ++k;
        if (k < low.size() && low[k] == '=') {
            while (k < low.size() && low[k] == '=') ++k;
            start = i;
            heading_end = k;
        } else {
            i = j - 1;
        }
    }
    if (start == std::string::npos) return wikitext;
    static const char* stops[] = {"video", "input", "audio", "network", "issues", "other information", "system requirements"};
    for (size_t p = heading_end; p < low.size(); ++p) {
        if (low[p] != '\n') continue;
        size_t j = p + 1;
        if (j >= low.size() || low[j] != '=') continue;
        while (j < low.size() && low[j] == '=') ++j;
        while (j < low.size() && ws(low[j])) ++j;
        for (auto* s : stops) {
            size_t n = std::char_traits<char>::length(s);
            if (low.compare(j, n, s) != 0) continue;
            size_t k = j + n;
            while (k < low.size() && ws(low[k])) ++k;
            if (k < low.size() && low[k] == '=') return wikitext.substr(start, p - start);
        }
    }
    return wikitext.substr(start);
}

using RawPaths = std::vector<std::pair<std::string, std::string>>;

inline RawPaths extract_pcgw_paths(const std::string& wikitext) {
    if (wikitext.empty()) return {};
    std::string section = pcgw_game_data_section(wikitext);
    static const std::regex cand_rx = util::re(
        "(?:\\{(?:APPDATA|LOCAL|LOCALLOW|DOCS|USERPROFILE|SAVEDGAMES|PROGRAMDATA|STEAM)\\}|%[A-Z_]+%|[A-Z]:\\\\)[^|\\n\\r}]+", true);
    RawPaths results;
    for (auto& raw_line : util::splitlines(section)) {
        std::string line = util::strip(raw_line);
        std::string low = util::lower(line);
        if (!(util::contains(low, "{{p|") || util::contains(low, "%appdata%") || util::contains(low, "%localappdata%") ||
              util::contains(low, "%userprofile%") || util::contains(low, "windows")))
            continue;
        std::string cleaned = strip_wiki_markup(line);
        std::vector<std::string> candidates;
        try {
            for (std::sregex_iterator it(cleaned.begin(), cleaned.end(), cand_rx), end; it != end; ++it) candidates.push_back(it->str());
        } catch (...) {
        }
        for (auto& c : candidates) {
            std::string candidate = util::replace_all(util::strip(util::strip(c), " .;,:|"), "/", "\\");
            if (util::to_u32(candidate).size() < 5) continue;
            results.emplace_back(candidate, util::contains(low, "config") ? "Config Files" : "Save Files");
        }
    }
    RawPaths out;
    std::unordered_set<std::string> seen;
    for (auto& [p, k] : results)
        if (seen.insert(util::lower(p)).second) out.emplace_back(p, k);
    if (out.size() > 16) out.resize(16);
    return out;
}

inline RawPaths pcgw_html_save_paths(const std::string& title) {
    if (title.empty()) return {};
    auto sections = pcgw_api_json({{"action", "parse"}, {"format", "json"}, {"page", title}, {"prop", "sections"}});
    if (!sections || !sections->get("parse").truthy()) return {};
    std::string index;
    for (auto& s : sections->get("parse").get("sections").arr()) {
        if (util::lower(util::strip(util::py_str(util::get_or(s, "line", "")))) == "save game data location") {
            index = util::sor(s.get("index"));
            break;
        }
    }
    if (index.empty()) return {};
    auto content = pcgw_api_json({{"action", "parse"}, {"format", "json"}, {"page", title}, {"section", index}, {"prop", "text"}});
    if (!content || !content->get("parse").truthy()) return {};
    const Value& html_v = content->get("parse").get("text").get("*");
    if (!html_v.is_string()) return {};
    const std::string& html = html_v.str();

    static const std::regex tag_rx = util::re("<[^>]+>");
    static const std::regex br_rx = util::re("<br\\s*/?>", true);
    const std::string th_marker = "class=\"table-gamedata-body-system\">";
    const std::string td_marker = "class=\"table-gamedata-body-location\"><span";
    RawPaths results;
    std::unordered_set<std::string> seen;
    size_t pos = 0;
    while ((pos = html.find(th_marker, pos)) != std::string::npos) {
        size_t th_open = html.rfind("<th", pos);
        size_t body_start = pos + th_marker.size();
        pos = body_start;
        if (th_open == std::string::npos || html.find("scope=\"row\"", th_open) > body_start) continue;
        size_t th_close = html.find("</th>", body_start);
        if (th_close == std::string::npos) break;
        std::string store_raw = html.substr(body_start, th_close - body_start);
        size_t k = th_close + 5;
        while (k < html.size() && util::is_space(static_cast<unsigned char>(html[k]))) ++k;
        if (html.compare(k, 3, "<td") != 0) continue;
        size_t td = html.find(td_marker, k);
        if (td == std::string::npos || td > k + 64) continue;
        size_t span_end = html.find('>', td + td_marker.size());
        if (span_end == std::string::npos) break;
        size_t loc_end = html.find("</span></td>", span_end + 1);
        if (loc_end == std::string::npos) break;
        std::string path_html = html.substr(span_end + 1, loc_end - span_end - 1);
        pos = loc_end;

        std::string store_type = util::strip(util::re_sub(store_raw, tag_rx, ""));
        std::string store_lower = util::lower(store_type);
        bool skip = false;
        for (const char* s : {"linux", "macos", "os x", "playstation", "xbox", "switch", "android", "ios"})
            if (util::contains(store_lower, s)) skip = true;
        if (skip) continue;

        std::vector<std::string> parts;
        for (std::sregex_token_iterator it(path_html.begin(), path_html.end(), br_rx, -1), end; it != end; ++it) parts.push_back(it->str());
        for (auto& part : parts) {
            std::string clean = util::strip(util::re_sub(part, tag_rx, ""));
            if (clean.empty() || util::to_u32(clean).size() < 5) continue;
            bool artifact = false;
            for (const char* a : {"</th>", "<td", "</tr>", "<tr", "class=\"", "scope=\""})
                if (util::contains(clean, a)) artifact = true;
            if (artifact) continue;
            std::string expanded = clean;
            for (auto [key, env] : std::vector<std::pair<std::string, std::string>>{{"%USERPROFILE%", "USERPROFILE"}, {"%APPDATA%", "APPDATA"},
                                                                                    {"%LOCALAPPDATA%", "LOCALAPPDATA"}, {"%PUBLIC%", "PUBLIC"},
                                                                                    {"%PROGRAMDATA%", "PROGRAMDATA"}})
                expanded = util::replace_all_icase(expanded, key, util::getenv_str(env));
            expanded = strip_wiki_markup(expanded);
            std::string norm = util::replace_all(util::lower(expanded), "/", "\\");
            if (!seen.insert(norm).second) continue;
            results.emplace_back(expanded, util::contains(store_lower, "config") ? "Config Files" : "Save Files");
        }
    }
    if (results.size() > 16) results.resize(16);
    return results;
}

inline PathList pcgw_save_paths(const Value& game, bool fetch_missing = true) {
    std::string key = pcgw_cache_key(game);
    RawPaths raw;
    bool have = false;
    {
        std::lock_guard lock(pcgw_mutex());
        Value cache = util::safe_read_json(config::pcgw_cache_file(), Value(Object{}));
        if (cache.is_object() && cache.contains(key)) {
            for (auto& pair : cache.get(key).arr())
                if (pair.arr().size() >= 2) raw.emplace_back(util::py_str(pair.arr()[0]), util::py_str(pair.arr()[1]));
            have = true;
        }
    }
    if (!have && fetch_missing) {
        std::string title = pcgw_page_title(game);
        raw = extract_pcgw_paths(pcgw_wikitext(title));
        if (raw.empty() && !title.empty()) {
            auto html_paths = pcgw_html_save_paths(title);
            if (!html_paths.empty()) raw = html_paths;
        }
        std::lock_guard lock(pcgw_mutex());
        Value cache = util::safe_read_json(config::pcgw_cache_file(), Value(Object{}));
        if (cache.is_object()) {
            Array arr;
            for (auto& [p, k] : raw) arr.push_back(Value(Array{p, k}));
            cache.set(key, Value(std::move(arr)));
            util::safe_write_json(config::pcgw_cache_file(), cache);
        }
    }
    PathList results;
    std::unordered_set<std::string> seen;
    for (auto& [path, kind] : raw)
        add_matches(results, seen, path, kind, kind == "Config Files" ? "Confirmed config file" : "Confirmed save folder", "verified");
    return results;
}

// ------------------------------------------------------- nested collapsing

inline std::string merge_categories(const std::string& parent, const std::string& child) {
    if (parent == "Save & Config Files" || child == "Save & Config Files") return "Save & Config Files";
    if ((parent == "Save Files" && child == "Config Files") || (parent == "Config Files" && child == "Save Files")) return "Save & Config Files";
    if (!parent.empty()) return parent;
    return child.empty() ? "Save Files" : child;
}

inline std::string description_for_category(const std::string& category, const std::string& fallback) {
    if (category == "Save & Config Files") return "Save and config folder";
    if (category == "Config Files") return "Config folder";
    if (category == "Save Files") return "Save folder";
    return fallback.empty() ? "Detected folder" : fallback;
}

inline PathList collapse_nested_paths(const PathList& paths) {
    PathList unique;
    std::unordered_set<std::string> seen;
    for (auto& item : paths) {
        std::string raw = util::sor(item.get("path"));
        if (raw.empty() || !util::exists(raw)) continue;
        if (!seen.insert(util::norm_key(raw)).second) continue;
        unique.push_back(item);
    }
    std::stable_sort(unique.begin(), unique.end(), [](const Value& a, const Value& b) {
        std::string pa = util::sor(a.get("path")), pb = util::sor(b.get("path"));
        size_t la = util::to_u32(util::normpath(pa)).size(), lb = util::to_u32(util::normpath(pb)).size();
        if (la != lb) return la < lb;
        return util::lower(pa) < util::lower(pb);
    });
    PathList kept;
    std::vector<std::pair<std::string, size_t>> kept_dirs;  // (norm, index into kept)
    for (auto& item : unique) {
        std::string raw = util::sor(item.get("path"));
        std::string norm = util::norm_key(raw);
        bool merged = false;
        for (auto& [parent_norm, idx] : kept_dirs) {
            if (norm == parent_norm || util::starts_with(norm, parent_norm + "\\")) {
                Value& parent = kept[idx];
                std::string category = merge_categories(util::sor(parent.get("category")), util::sor(item.get("category")));
                parent.set("category", category);
                parent.set("description", description_for_category(category, util::sor(parent.get("description"))));
                parent.set("contains_nested_paths", true);
                merged = true;
                break;
            }
        }
        if (merged) continue;
        kept.push_back(item);
        if (util::isdir(raw)) kept_dirs.emplace_back(norm, kept.size() - 1);
    }
    sort_by_category_path(kept);
    return kept;
}

inline PathList find_save_paths(const Value& game, bool include_online = false, bool fetch_online = true) {
    PathList results = common_save_paths(game);
    std::unordered_set<std::string> seen;
    for (auto& item : results) seen.insert(util::norm_key(item.get("path").str()));
    if (include_online)
        for (auto& item : pcgw_save_paths(game, fetch_online))
            if (seen.insert(util::norm_key(item.get("path").str())).second) results.push_back(item);
    return collapse_nested_paths(results);
}

inline bool is_blocked_folder(const std::string& name) {
    static const std::unordered_set<std::string> blocked = [] {
        std::unordered_set<std::string> s;
        for (auto& n : config::rules().get("non_game_folder_names").arr()) s.insert(util::normalize_name(util::py_str(n)));
        return s;
    }();
    return blocked.count(util::normalize_name(util::lower(util::strip(name)))) > 0;
}

}  // namespace saves
