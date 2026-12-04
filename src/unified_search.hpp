// unified_search.py: one conservative resolver shared by Home and Library.
#pragma once

#include "ludusavi.hpp"

inline std::string placeholder_header_image(const std::string& title, const std::string& subtitle = "Ghost Hunter Pro") {
    std::string t = title.empty() ? "Unknown Game" : title;
    std::string safe_title = util::html_escape(util::truncate_chars(t, 48));
    std::string safe_subtitle = util::html_escape(util::truncate_chars(subtitle, 48));
    std::string initials;
    auto words = util::split_ws(title);
    for (size_t i = 0; i < words.size() && i < 3; ++i) {
        std::u32string w = util::to_u32(words[i]);
        if (!w.empty()) initials += util::narrow(std::wstring(1, static_cast<wchar_t>(w[0] < 0x10000 ? w[0] : U'?')));
    }
    initials = util::truncate_chars(initials, 3);
    {
        std::wstring wi = util::widen(initials);
        if (!wi.empty()) {
            CharUpperBuffW(wi.data(), static_cast<DWORD>(wi.size()));
            initials = util::narrow(wi);
        }
    }
    if (initials.empty()) initials = "GH";
    std::string svg =
        "<svg xmlns='http://www.w3.org/2000/svg' width='460' height='215' viewBox='0 0 460 215'>\n"
        "      <defs>\n"
        "        <linearGradient id='bg' x1='0' y1='0' x2='1' y2='1'>\n"
        "          <stop offset='0%' stop-color='#10243c'/>\n"
        "          <stop offset='55%' stop-color='#182e4e'/>\n"
        "          <stop offset='100%' stop-color='#2b2450'/>\n"
        "        </linearGradient>\n"
        "        <radialGradient id='glow' cx='28%' cy='30%' r='60%'>\n"
        "          <stop offset='0%' stop-color='rgba(51,221,255,0.28)'/>\n"
        "          <stop offset='100%' stop-color='rgba(51,221,255,0)'/>\n"
        "        </radialGradient>\n"
        "      </defs>\n"
        "      <rect width='460' height='215' rx='18' fill='url(#bg)'/>\n"
        "      <rect width='460' height='215' rx='18' fill='url(#glow)'/>\n"
        "      <rect x='18' y='18' width='104' height='104' rx='22' fill='rgba(255,255,255,0.08)' stroke='rgba(255,255,255,0.14)'/>\n"
        "      <text x='70' y='84' text-anchor='middle' font-family='Segoe UI, Arial, sans-serif' font-size='38' font-weight='700' fill='#f1fbff'>" +
        util::html_escape(initials) +
        "</text>\n"
        "      <text x='18' y='156' font-family='Segoe UI, Arial, sans-serif' font-size='28' font-weight='700' fill='#eef7ff'>" +
        safe_title +
        "</text>\n"
        "      <text x='18' y='184' font-family='Segoe UI, Arial, sans-serif' font-size='14' fill='#96a8c4'>" +
        safe_subtitle + "</text>\n    </svg>";
    return "data:image/svg+xml;charset=UTF-8," + util::url_quote(svg);
}

// Ordered appid -> set<token> map (insertion order matters for output order).
struct AliasMap {
    std::vector<std::string> order;
    std::unordered_map<std::string, std::unordered_set<std::string>> sets;
    std::unordered_set<std::string>& at(const std::string& appid) {
        auto it = sets.find(appid);
        if (it == sets.end()) {
            order.push_back(appid);
            it = sets.emplace(appid, std::unordered_set<std::string>{}).first;
        }
        return it->second;
    }
};

class UnifiedSearch {
public:
    UnifiedSearch(SteamAPI& steam, Value catalog, StateStore* state) : steam_(steam), catalog_(std::move(catalog)), state_(state) {
        leftover_index_ = scan::build_library_index();
        locallow_index_ = build_locallow_index();
        nvidia_index_ = build_nvidia_index();
        component_index_ = build_component_index();
        validated_candidates_ = discover_validated_candidates();
    }

    static Value copy_or_empty(const Value& v) { return v.is_object() ? v : Value(Object{}); }

    std::optional<Value> resolve_game(const std::string& raw_query) {
        std::string query = util::strip(raw_query);
        if (query.empty()) return std::nullopt;
        if (catalog_.contains(query)) return catalog_.get(query);
        for (size_t i = 0; i < catalog_.obj().size(); ++i) {
            const Value& item = catalog_.obj().value_at(i);
            if (same_name(query, util::sor(item.get("name")))) return item;
        }
        if (const Value* rule = saves::known_rule_for_name(query)) {
            std::string appid = util::sor(rule->get("appid"));
            Value details(Object{});
            if (util::isdigit_str(appid)) {
                auto d = steam_.get_app_details(appid, 3);
                if (d) details = *d;
            }
            return Value(Object{
                {"appid", appid},
                {"name", rule->get("name").truthy() ? rule->get("name") : Value(query)},
                {"developers", util::get_or(details, "developers", Value(Array{}))},
                {"publishers", util::get_or(details, "publishers", Value(Array{}))},
                {"header_image", util::get_or(details, "header_image", "")},
                {"short_description", util::get_or(details, "short_description", "")},
                {"sources", Value(Array{})},
            });
        }
        std::optional<Value> result;
        try {
            result = steam_.search_game(query);
        } catch (...) {
        }
        if (result && same_name(query, util::sor(result->get("name")))) return result;
        return std::nullopt;
    }

    std::vector<Value> find_paths(const Value& game, bool fetch_verified) {
        std::vector<Value> paths = exact_paths(game);
        std::unordered_set<std::string> seen;
        for (auto& p : paths) seen.insert(key(p));
        for (auto& item : game.get("paths").arr())
            if (seen.insert(key(item)).second) paths.push_back(item);
        std::string appid = util::sor(game.get("appid"));
        for (auto& p : lookup(locallow_index_, appid)) add(paths, seen, p, "Save Files", "LocalLow game data", "exact");
        for (auto& p : lookup(nvidia_index_, appid)) add(paths, seen, p, "NVIDIA data", "NVIDIA game data", "exact");
        for (auto& p : lookup(component_index_, appid)) add(paths, seen, p, "Save Files", "Detected game data folder", "exact");
        if (util::isdigit_str(appid)) {
            for (auto& item : leftover_index_.get(appid).arr())
                if (seen.insert(key(item)).second) paths.push_back(item);
            std::string nvidia = saves::expand_vars("{LOCAL}\\\\NVIDIA Corporation\\\\NVIDIA App\\\\NvBackend\\\\Recommendations\\\\" + appid);
            add(paths, seen, nvidia, "NVIDIA data", "NVIDIA game recommendation data", "appid");
        }
        for (auto entry : ludusavi::find_paths(game)) {
            std::string leaf = util::normalize_name(util::basename(util::sor(entry.get("path"))));
            static const std::unordered_set<std::string> generic = {"profile", "profiles", "save", "saves", "savedata", "savegames", "config", "configs"};
            if (generic.count(leaf)) {
                std::string parent = util::dirname(entry.get("path").str());
                if (!parent.empty() && util::isdir(parent)) {
                    entry.set("path", parent);
                    entry.set("size", static_cast<int64_t>(util::path_size(parent)));
                }
            }
            if (seen.insert(key(entry)).second) paths.push_back(entry);
        }
        for (auto& item : saves::pcgw_save_paths(game, fetch_verified))
            if (seen.insert(key(item)).second) paths.push_back(item);
        return saves::collapse_nested_paths(paths);
    }

    Value library_games() {
        Value games = catalog_;
        if (state_) {
            Value custom = state_->custom_library_games();
            custom.obj().for_each([&](const std::string& appid, const Value& record) {
                if (games.contains(appid)) return;
                Value r = record;
                r.set("is_custom", true);
                games.set(appid, r);
            });
        }
        validated_candidates_.obj().for_each([&](const std::string& appid, const Value& candidate) {
            if (!games.contains(appid)) games.set(appid, candidate);
        });
        ludusavi::discover_existing_manifest_games().obj().for_each([&](const std::string& appid, const Value& g) {
            if (!games.contains(appid)) games.set(appid, g);
        });
        for (auto& appid : nvidia_index_.obj().keys()) {
            if (games.contains(appid)) continue;
            const Object& rules = config::known_games().obj();
            for (size_t i = 0; i < rules.size(); ++i) {
                const Value& rule = rules.value_at(i);
                if (util::sor(rule.get("appid")) == appid) {
                    games.set(appid, Value(Object{{"appid", appid},
                                                  {"name", util::get_or(rule, "name", "Unknown Game (AppID: " + appid + ")")},
                                                  {"sources", Value(Array{})}}));
                    break;
                }
            }
        }
        for (auto& appid : leftover_index_.obj().keys()) {
            if (games.contains(appid)) continue;
            Value g = steam_.cached_library_details(appid, "Unknown Game (" + appid + ")");
            g.set("appid", appid);
            g.set("sources", Value(Array{}));
            games.set(appid, g);
        }
        const Object& rules = config::known_games().obj();
        for (size_t i = 0; i < rules.size(); ++i) {
            const Value& rule = rules.value_at(i);
            std::string appid = util::sor(rule.get("appid"));
            if (appid.empty()) appid = "local-save:" + util::normalize_name(util::sor(rule.get("name")));
            Value game(Object{{"appid", appid},
                              {"name", util::sor(rule.get("name"))},
                              {"developers", Value(Array{})},
                              {"publishers", Value(Array{})},
                              {"sources", Value(Array{})}});
            if (!games.contains(appid) && game.get("name").truthy() && !find_paths(game, false).empty()) games.set(appid, game);
        }
        return games;
    }

    Value library_items(const std::unordered_set<std::string>& hidden) {
        Value games = library_games();
        std::vector<std::string> unknown_ids;
        games.obj().for_each([&](const std::string& appid, const Value& g) {
            if (util::isdigit_str(appid) && util::starts_with(util::lower(util::sor(g.get("name"))), "unknown game")) unknown_ids.push_back(appid);
        });
        Value details(Object{});
        try {
            details = steam_.get_many_app_details(unknown_ids, 3);
        } catch (...) {
        }
        Value overrides = state_ ? state_->game_overrides() : Value(Object{});

        std::vector<std::pair<std::string, Value>> work;
        games.obj().for_each([&](const std::string& appid, const Value& g) { work.emplace_back(appid, g); });

        // Each card is independent: build them concurrently (the Python version
        // processed them one after another).
        auto items = util::parallel_map<std::pair<std::string, Value>, Value>(work, 8, [&](const std::pair<std::string, Value>& job) {
            return build_item(job.first, job.second, details, overrides, hidden);
        });
        Array built;
        for (auto& it : items)
            if (it.is_object()) built.push_back(std::move(it));

        // A GSE folder may be indexed under its raw shortened ID and its
        // corrected trailing-zero AppID. If the corrected ID resolved to a
        // real game, hide the duplicate unknown card for the exact same path.
        std::unordered_set<std::string> known_paths;
        for (auto& item : built)
            if (!item.get("is_unknown").truthy())
                for (auto& p : item.get("paths").arr()) known_paths.insert(key(p));
        Array kept;
        for (auto& item : built) {
            bool keep = !item.get("is_unknown").truthy();
            for (auto& p : item.get("paths").arr())
                if (!keep && !known_paths.count(key(p))) keep = true;
            if (keep) kept.push_back(std::move(item));
        }
        // If both a genuine GSE AppID and its trailing-zero variant resolve,
        // prefer the original shorter AppID for the shared path.
        std::unordered_map<std::string, std::unordered_set<std::string>> path_to_ids;
        for (auto& item : kept)
            for (auto& p : item.get("paths").arr()) path_to_ids[key(p)].insert(util::py_str(item.get("appid")));
        std::unordered_set<std::string> remove_ids;
        for (auto& [path, ids] : path_to_ids)
            for (auto& id : ids)
                if (util::ends_with(id, "0") && ids.count(id.substr(0, id.size() - 1))) remove_ids.insert(id);
        Array out;
        for (auto& item : kept)
            if (!remove_ids.count(util::py_str(item.get("appid")))) out.push_back(std::move(item));

        struct SortKey {
            bool archived, unknown;
            std::string name;
        };
        std::vector<std::pair<SortKey, size_t>> order;
        for (size_t i = 0; i < out.size(); ++i)
            order.push_back({{out[i].get("archived").truthy(), out[i].get("is_unknown").truthy(), util::lower(util::py_str(out[i].get("name")))}, i});
        std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) {
            return std::tie(a.first.archived, a.first.unknown, a.first.name) < std::tie(b.first.archived, b.first.unknown, b.first.name);
        });
        Array sorted;
        for (auto& [k, i] : order) sorted.push_back(std::move(out[i]));
        return Value(std::move(sorted));
    }

private:
    Value build_item(std::string appid, Value game, const Value& details, const Value& overrides, const std::unordered_set<std::string>& hidden) {
        const Value& d = details.get(appid);
        if (d.is_object()) d.obj().for_each([&](const std::string& k, const Value& v) { game.set(k, v); });
        game.set("appid", appid);
        std::vector<Value> paths = find_paths(game, false);
        Value meta = steam_.cached_library_details(appid, util::sor(game.get("name"), "Unknown Game (AppID: " + appid + ")"));
        std::string name = util::sor(meta.get("name"), util::sor(game.get("name"), "Unknown Game (AppID: " + appid + ")"));
        if (util::starts_with(util::lower(name), "unknown game")) name = "Unknown Game (AppID: " + appid + ")";
        std::string details_state = util::sor(meta.get("details_state"), util::sor(game.get("details_state")));
        bool is_unresolved = util::starts_with(util::lower(name), "unknown game") || util::lower(details_state) == "missing";
        std::string cached_cover = is_unresolved ? "" : steam_.igdb_cover_for_name(name, 0);
        std::string fresh_cover;
        if (cached_cover.empty() && !util::isdigit_str(appid)) {
            try {
                fresh_cover = steam_.igdb_cover_for_name(name, 3);
            } catch (...) {
            }
        }
        std::string header = !fresh_cover.empty() ? fresh_cover : !cached_cover.empty() ? cached_cover : curated_header(appid);
        if (header.empty()) header = util::sor(game.get("header_image"));
        if (header.empty()) header = util::sor(meta.get("header_image"));
        if (header.empty() && util::isdigit_str(appid) && !is_unresolved) {
            try {
                auto det = steam_.get_app_details(appid, 3);
                if (det) header = util::sor(det->get("header_image"));
            } catch (...) {
            }
        }
        if (header.empty() && util::isdigit_str(appid) && !is_unresolved) header = SteamAPI::header_image_for_appid(appid);
        if (header.empty() && !is_unresolved) header = placeholder_header_image(name, "Game data");
        if (is_unresolved) header = "";

        Value ov = overrides.get(appid);
        if (!ov.truthy()) ov = overrides.get(util::sor(game.get("appid")));
        if (ov.truthy()) {
            if (ov.get("name").truthy()) name = util::py_str(ov.get("name"));
            if (ov.get("appid").truthy()) appid = util::py_str(ov.get("appid"));
            if (ov.get("header_image").truthy()) header = util::py_str(ov.get("header_image"));
        }

        Value sources = game.get("sources").truthy() ? game.get("sources") : Value(Array{});
        bool is_custom = game.get("is_custom").truthy();
        if (is_custom) {
            std::unordered_set<std::string> seen_keys;
            for (auto& p : paths) seen_keys.insert(key(p));
            for (auto& p : game.get("paths").arr())
                if (seen_keys.insert(key(p)).second) paths.push_back(p);
            sources = Value(Array{});
            if (header.empty()) header = util::sor(game.get("header_image"));
        }
        int64_t total = 0;
        for (auto& p : paths) total += util::get_or(p, "size", 0).as_int();
        bool hid = hidden.count(appid) > 0;
        return Value(Object{
            {"is_unknown", is_unresolved},
            {"is_custom", is_custom},
            {"appid", appid},
            {"name", name},
            {"developers", meta.contains("developers") ? meta.get("developers") : util::get_or(game, "developers", Value(Array{}))},
            {"publishers", meta.contains("publishers") ? meta.get("publishers") : util::get_or(game, "publishers", Value(Array{}))},
            {"header_image", header},
            {"short_description", meta.contains("short_description") ? meta.get("short_description")
                                                                      : util::get_or(game, "short_description", "Detected game data for AppID " + appid + ".")},
            {"paths", Value(Array(paths.begin(), paths.end()))},
            {"path_count", static_cast<int64_t>(paths.size())},
            {"total_size", total},
            {"archived", hid},
            {"hidden", hid},
            {"installed_sources", sources},
            {"installed", sources.truthy()},
            {"has_leftovers", !paths.empty()},
        });
    }

    static std::string curated_header(const std::string& appid) {
        if (appid == "3844970")
            return "https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/3844970/d6127e4eabda23e1d1c727a1875e6b6cb0e634ae/header.jpg?t=1781100001";
        if (appid == "3606890")
            return "https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/3606890/93b3fb78b1c6efc64089b7f2ef493a53aaaabecd/header.jpg?t=1775915574";
        return "";
    }

    static bool same_name(const std::string& a, const std::string& b) {
        std::string na = util::normalize_name(a);
        return !na.empty() && na == util::normalize_name(b);
    }
    static std::string key(const Value& path) { return util::norm_key(util::sor(path.get("path"))); }

    static std::vector<std::string> lookup(const Value& index, const std::string& appid) {
        std::vector<std::string> out;
        for (auto& v : index.get(appid).arr()) out.push_back(v.str());
        return out;
    }

    void add(std::vector<Value>& output, std::unordered_set<std::string>& seen, const std::string& path, const std::string& category,
             const std::string& description, const std::string& source) {
        auto entry = saves::path_entry(util::normpath(path), category, description, source);
        if (entry && seen.insert(key(*entry)).second) output.push_back(*entry);
    }

    std::vector<Value> exact_paths(const Value& game) {
        std::vector<Value> output;
        std::unordered_set<std::string> seen;
        if (const Value* rule = saves::known_rule_for_name(util::sor(game.get("name")))) {
            bool sac = rule->get("save_and_config").truthy();
            for (auto& pattern : rule->get("patterns").arr()) {
                for (auto& match : util::glob(saves::expand_vars(util::py_str(pattern)))) {
                    std::string category = sac ? "Save & Config Files" : (util::contains(util::lower(match), "config") ? "Config Files" : "Save Files");
                    std::string description = category == "Save & Config Files" ? "Save and configuration folder"
                                              : category == "Config Files"     ? "Configuration folder"
                                                                               : "Save folder";
                    add(output, seen, match, category, description, "curated");
                }
            }
            if (rule->get("patterns_only").truthy()) return output;
        }
        static const std::vector<std::tuple<std::string, std::string, std::string>> direct = {
            {"{APPDATA}\\{GAME}", "Save Files", "Save folder"},
            {"{LOCAL}\\{GAME}", "Save Files", "Local game data"},
            {"{LOCALLOW}\\{GAME}", "Save Files", "LocalLow game data"},
            {"{SAVEDGAMES}\\{GAME}", "Save Files", "Save folder"},
            {"{DOCS}\\{GAME}", "Save Files", "Save folder"},
            {"{DOCS}\\My Games\\{GAME}", "Save Files", "Save folder"},
            {"{PUBLICDOCS}\\{GAME}", "Save Files", "Shared save folder"},
            {"{PUBLICDOCS}\\My Games\\{GAME}", "Save Files", "Shared save folder"},
            {"{LOCAL}\\NVIDIA Corporation\\NVIDIA App\\NvBackend\\ApplicationOntology\\data\\wrappers\\{GAME}", "NVIDIA data", "NVIDIA game data"},
            {"{LOCAL}\\NVIDIA Corporation\\NVIDIA App\\NvBackend\\ApplicationOntology\\data\\translations\\{GAME}", "NVIDIA data", "NVIDIA game data"},
            {"{LOCAL}\\{GAME}\\Saved", "Save Files", "Save folder"},
            {"{LOCAL}\\{GAME}\\Saved\\SaveGames", "Save Files", "Save folder"},
            {"{LOCAL}\\{GAME}\\Saved\\Config", "Config Files", "Configuration folder"},
            {"{APPDATA}\\Godot\\app_userdata\\{GAME}", "Save Files", "Save folder"},
        };
        static const std::vector<std::tuple<std::string, std::string, std::string>> person_t = {
            {"{APPDATA}\\{PERSON}\\{GAME}", "Save Files", "Save folder"},
            {"{LOCAL}\\{PERSON}\\{GAME}", "Save Files", "Local game data"},
            {"{LOCALLOW}\\{PERSON}\\{GAME}", "Save Files", "LocalLow game data"},
        };
        auto people = saves::people_for_game(game);
        for (auto& name : saves::folder_names_for_game(game)) {
            for (auto& [t, c, d] : direct) add(output, seen, saves::expand_vars(util::replace_all(t, "{GAME}", name)), c, d, "exact");
            for (auto& person : people)
                for (auto& [t, c, d] : person_t)
                    add(output, seen, saves::expand_vars(util::replace_all(util::replace_all(t, "{PERSON}", person), "{GAME}", name)), c, d, "exact");
        }
        return output;
    }

    AliasMap catalog_and_rule_aliases(bool strip_the) {
        AliasMap aliases;
        auto add = [&](const std::string& appid, const std::string& value) {
            std::string token = util::normalize_name(value);
            if (token.empty()) return;
            auto& set = aliases.at(appid);
            set.insert(token);
            if (strip_the && util::starts_with(token, "the") && token.size() > 3) set.insert(token.substr(3));
        };
        catalog_.obj().for_each([&](const std::string& appid, const Value& game) {
            aliases.at(appid);
            for (auto& v : saves::folder_names_for_game(game)) add(appid, v);
        });
        const Object& rules = config::known_games().obj();
        for (size_t i = 0; i < rules.size(); ++i) {
            const Value& rule = rules.value_at(i);
            std::string appid = util::sor(rule.get("appid"));
            if (appid.empty()) continue;
            for (auto& v : saves::rule_names(rule)) add(appid, v);
        }
        return aliases;
    }

    static void append_found(Value& found, const std::string& appid, const std::string& path) {
        Value& list = found[appid];
        if (!list.is_array()) list = Value(Array{});
        list.push_back(path);
    }

    Value build_locallow_index() {
        AliasMap aliases = catalog_and_rule_aliases(false);
        std::string root = saves::env_value("{LOCALLOW}");
        Value found(Object{});
        if (!util::isdir(root)) return found;
        std::vector<std::string> companies;
        if (!util::listdir(root, companies)) return found;
        for (auto& cname : companies) {
            std::string company = util::path_join(root, cname);
            if (!util::isdir(company)) continue;
            std::vector<std::string> candidates = {company};
            std::vector<std::string> children;
            for (auto& n : util::listdir(company)) children.push_back(util::path_join(company, n));
            candidates.insert(candidates.end(), children.begin(), children.end());
            std::vector<std::string> grandchildren;
            for (auto& child : children) {
                if (!util::isdir(child)) continue;
                for (auto& n : util::listdir(child)) grandchildren.push_back(util::path_join(child, n));
            }
            candidates.insert(candidates.end(), grandchildren.begin(), grandchildren.end());
            for (auto& gc : grandchildren) {
                if (!util::isdir(gc)) continue;
                for (auto& n : util::listdir(gc)) candidates.push_back(util::path_join(gc, n));
            }
            for (auto& candidate : candidates) {
                if (!util::isdir(candidate)) continue;
                std::string token = util::normalize_name(util::basename(candidate));
                if (token.empty()) continue;
                for (auto& appid : aliases.order)
                    if (aliases.sets[appid].count(token)) append_found(found, appid, candidate);
            }
        }
        return found;
    }

    Value build_nvidia_index() {
        AliasMap aliases = catalog_and_rule_aliases(false);
        std::string root = util::path_join(saves::env_value("{LOCAL}"), "NVIDIA Corporation", "NVIDIA App", "NvBackend", "ApplicationOntology", "data");
        Value found(Object{});
        for (const char* kind : {"wrappers", "translations"}) {
            std::string folder = util::path_join(root, kind);
            std::vector<std::string> names;
            if (!util::listdir(folder, names)) continue;
            for (auto& n : names) {
                std::string child = util::path_join(folder, n);
                if (!util::exists(child)) continue;
                std::string token = util::normalize_name(n);
                if (token.empty()) continue;
                for (auto& appid : aliases.order)
                    if (aliases.sets[appid].count(token)) append_found(found, appid, child);
            }
        }
        return found;
    }

    Value build_component_index() {
        AliasMap aliases = catalog_and_rule_aliases(true);
        std::unordered_map<std::string, std::vector<std::string>> reverse;
        for (auto& appid : aliases.order)
            for (auto& name : aliases.sets[appid]) reverse[name].push_back(appid);
        std::vector<std::string> roots = {saves::env_value("{LOCALLOW}"), saves::env_value("{LOCAL}"), saves::env_value("{APPDATA}"),
                                          saves::env_value("{DOCS}"), saves::env_value("{SAVEDGAMES}")};
        Value found(Object{});
        int checked = 0;
        const int max_dirs = 12000;
        for (auto& root : roots) {
            if (root.empty() || !util::isdir(root)) continue;
            size_t root_depth = util::path_parts(util::normpath(root)).size();
            bool keep_going = util::walk_until(root, [&](const std::string& current, std::vector<std::string>& dirs, const std::vector<std::string>&) {
                if (++checked > max_dirs) return false;
                size_t depth = util::path_parts(util::normpath(current)).size() - root_depth;
                if (depth > 4) {
                    dirs.clear();
                    return true;
                }
                auto it = reverse.find(util::normalize_name(util::basename(current)));
                if (it != reverse.end())
                    for (auto& appid : it->second) append_found(found, appid, current);
                return true;
            });
            if (!keep_going) return found;
        }
        return found;
    }

    Value discover_validated_candidates() {
        struct Root {
            std::string root;
            size_t min_depth, max_depth;
        };
        std::vector<Root> roots = {{saves::env_value("{LOCALLOW}"), 2, 2},
                                   {saves::env_value("{SAVEDGAMES}"), 1, 2},
                                   {saves::env_value("{DOCS}"), 1, 2},
                                   {saves::env_value("{LOCAL}"), 1, 2}};
        static const std::unordered_set<std::string> generic = {"profiles", "profile", "save", "saved", "saves", "savedata", "savegames", "config", "configs",
                                                                "unity", "cache", "modules", "logs", "settings", "data", "runtime"};
        std::vector<std::pair<std::string, std::string>> candidates;
        std::unordered_set<std::string> seen;
        for (auto& r : roots) {
            if (r.root.empty() || !util::isdir(r.root)) continue;
            size_t base_depth = util::path_parts(util::normpath(r.root)).size();
            int root_candidates = 0;
            util::walk_until(r.root, [&](const std::string& current, std::vector<std::string>& dirs, const std::vector<std::string>&) {
                size_t depth = util::path_parts(util::normpath(current)).size() - base_depth;
                if (depth > r.max_depth) {
                    dirs.clear();
                    return true;
                }
                std::string name = util::basename(current);
                std::string token = util::normalize_name(name);
                if (token.size() < 4 || seen.count(token) || saves::is_blocked_folder(name)) return true;
                if (depth < r.min_depth) return true;
                if (generic.count(token)) return true;
                seen.insert(token);
                candidates.emplace_back(name, current);
                return ++root_candidates < 60;
            });
        }

        using Resolved = std::optional<std::pair<std::string, Value>>;
        auto resolved_list = util::parallel_map<std::pair<std::string, std::string>, Resolved>(
            candidates, 6, [&](const std::pair<std::string, std::string>& item) -> Resolved {
                const auto& [name, path] = item;
                std::string token = util::normalize_name(name);
                Value path_list(Array{Value(Object{{"path", path},
                                                   {"category", "Save Files"},
                                                   {"description", "Detected game data folder"},
                                                   {"source", "validated_local"},
                                                   {"risk", "caution"},
                                                   {"size", 0},
                                                   {"is_dir", true}})});
                std::optional<Value> game;
                for (size_t i = 0; i < catalog_.obj().size() && !game; ++i) {
                    const Value& entry = catalog_.obj().value_at(i);
                    if (!token.empty() && util::normalize_name(util::sor(entry.get("name"))) == token) game = entry;
                }
                const Value* rule = saves::known_rule_for_name(name);
                if (!game && rule)
                    game = Value(Object{{"appid", util::sor(rule->get("appid"))}, {"name", util::sor(rule->get("name"), name)}, {"sources", Value(Array{})}});
                if (game) {
                    Value g = *game;
                    g.set("sources", util::get_or(g, "sources", Value(Array{})));
                    g.set("paths", path_list);
                    return std::make_pair(util::sor(g.get("appid")), g);
                }
                try {
                    game = steam_.search_game(name, 2);
                } catch (...) {
                    game.reset();
                }
                if (!game || util::normalize_name(util::sor(game->get("name"))) != util::normalize_name(name)) return std::nullopt;
                try {
                    auto details = steam_.get_app_details(util::sor(game->get("appid")), 3);
                    if (details && details->truthy()) details->obj().for_each([&](const std::string& k, const Value& v) { game->set(k, v); });
                } catch (...) {
                }
                if (util::lower(util::sor(game->get("app_type"))) != "game") return std::nullopt;
                std::string appid = util::sor(game->get("appid"));
                Value g = *game;
                g.set("appid", appid);
                g.set("sources", Value(Array{}));
                g.set("paths", path_list);
                return std::make_pair(appid, g);
            });

        std::vector<std::pair<std::string, Value>> resolved;
        for (auto& r : resolved_list)
            if (r && !r->first.empty()) resolved.push_back(*r);
        std::stable_sort(resolved.begin(), resolved.end(), [](const auto& a, const auto& b) {
            return util::to_u32(util::normpath(a.second.get("paths").arr()[0].get("path").str())).size() <
                   util::to_u32(util::normpath(b.second.get("paths").arr()[0].get("path").str())).size();
        });
        Value found(Object{});
        std::vector<std::string> kept;
        for (auto& [appid, game] : resolved) {
            std::string p = util::norm_key(game.get("paths").arr()[0].get("path").str());
            bool nested = std::any_of(kept.begin(), kept.end(), [&](const std::string& parent) { return util::starts_with(p, parent + "\\"); });
            if (nested) continue;
            kept.push_back(p);
            found.set(appid, game);
        }
        return found;
    }

    SteamAPI& steam_;
    Value catalog_;
    StateStore* state_;
    Value leftover_index_, locallow_index_, nvidia_index_, component_index_, validated_candidates_;
};
