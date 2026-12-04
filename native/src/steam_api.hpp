// steam_api.py: Steam store search/details, bonker.dev fallback, IGDB covers.
#pragma once

#include <mutex>

#include "http.hpp"
#include "storage.hpp"

class SteamAPI {
public:
    SteamAPI() {
        migrate_legacy_files();
        Value raw = util::safe_read_json(config::steam_cache_file(), Value(Object{}));
        cache_ = Value(Object{});
        raw.obj().for_each([&](const std::string& app_id, const Value& payload) {
            if (payload.is_object()) cache_.set(app_id, normalize_game_payload(app_id, payload));
        });
        config::rules().get("delisted_aliases").obj().for_each([&](const std::string& name, const Value& appid) {
            aliases_.set(util::normalize_name(name), util::py_str(appid));
        });
        igdb_cache_ = util::safe_read_json(config::igdb_cache_file(), Value(Object{}));
        if (!igdb_cache_.is_object()) igdb_cache_ = Value(Object{});
        save_cache();
    }

    void save_cache() {
        std::lock_guard lock(mu_);
        util::safe_write_json(config::steam_cache_file(), cache_);
        util::safe_write_json(config::igdb_cache_file(), igdb_cache_);
    }

    std::string alias_for(const std::string& normalized) {
        std::lock_guard lock(mu_);
        return aliases_.get(normalized).str();
    }

    static std::string header_image_for_appid(const std::string& app_id) {
        return "https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/" + app_id + "/header.jpg";
    }

    static Value normalize_game_payload(const std::string& app_id, const Value& payload) {
        std::string details_state = util::sor(payload.get("details_state"));
        Value header_v = payload.get("header_image").truthy() ? payload.get("header_image") : payload.get("headerImage");
        std::string header_image = util::sor(header_v);
        std::string name = util::sor(payload.get("name"), "Unknown Game (" + app_id + ")");
        std::string app_id_str = util::strip(app_id);
        bool is_unknown = name.empty() || util::starts_with(util::lower(name), "unknown game") || details_state == "missing" ||
                          util::starts_with(app_id_str, "local-save:") || util::starts_with(app_id_str, "local:");
        if (is_unknown) header_image = "";
        else if (header_image.empty() && details_state != "missing") header_image = header_image_for_appid(app_id);
        Value dev = payload.get("developers").truthy() ? payload.get("developers") : Value(Array{});
        Value pub = payload.get("publishers").truthy() ? payload.get("publishers") : Value(Array{});
        Value sd = payload.get("short_description").truthy() ? payload.get("short_description") : payload.get("shortDescription");
        Value type = payload.get("type").truthy() ? payload.get("type") : payload.get("app_type");
        return Value(Object{
            {"name", name},
            {"appid", util::sor(payload.get("appid"), app_id)},
            {"developers", dev},
            {"publishers", pub},
            {"header_image", header_image},
            {"short_description", sd.truthy() ? sd : Value("")},
            {"details_state", details_state},
            {"app_type", type.truthy() ? type : Value("")},
        });
    }

    Value seed_cache_entry(const std::string& app_id, const std::string& name, const Value& extra = Value(Object{})) {
        Value payload(Object{
            {"name", name},
            {"appid", app_id},
            {"developers", extra.get("developers").truthy() ? extra.get("developers") : Value(Array{})},
            {"publishers", extra.get("publishers").truthy() ? extra.get("publishers") : Value(Array{})},
            {"header_image", util::sor(extra.get("header_image"), util::sor(extra.get("headerImage")))},
            {"short_description", util::sor(extra.get("short_description"), util::sor(extra.get("shortDescription")))},
            {"details_state", util::sor(extra.get("details_state"))},
        });
        Value normalized = normalize_game_payload(app_id, payload);
        std::lock_guard lock(mu_);
        cache_.set(app_id, normalized);
        return normalized;
    }

    std::optional<Value> alias_fallback_game(const std::string& app_id) {
        const Value& meta = config::rules().get("delisted_metadata").get(app_id);
        if (!meta.is_object()) return std::nullopt;
        return seed_cache_entry(app_id, util::py_str(util::get_or(meta, "name", "Unknown Game (" + app_id + ")")),
                                Value(Object{{"short_description", "Delisted or hard-to-search title resolved from local alias data."}}));
    }

    static int score_name(const std::string& query, const std::string& name) {
        std::string q = util::normalize_name(query), n = util::normalize_name(name);
        if (q.empty() || n.empty()) return 0;
        if (q == n) return 100;
        if (util::starts_with(n, q)) return 85;
        if (util::contains(n, q)) return 70;
        auto qw = util::get_name_variations(query);
        auto nw = util::get_name_variations(name);
        std::unordered_set<std::string> ns(nw.begin(), nw.end());
        for (auto& w : qw)
            if (ns.count(w)) return 45;
        return 0;
    }

    std::vector<Value> cached_name_matches(const std::string& query, size_t limit = 6) {
        std::vector<std::pair<int, Value>> ranked;
        {
            std::lock_guard lock(mu_);
            cache_.obj().for_each([&](const std::string&, const Value& payload) {
                int score = score_name(query, util::py_str(util::get_or(payload, "name", "")));
                if (score > 0) ranked.emplace_back(score, payload);
            });
        }
        std::stable_sort(ranked.begin(), ranked.end(), [](auto& a, auto& b) {
            if (a.first != b.first) return a.first > b.first;
            return util::lower(a.second.get("name").str()) < util::lower(b.second.get("name").str());
        });
        std::vector<Value> out;
        for (size_t i = 0; i < ranked.size() && i < limit; ++i) out.push_back(ranked[i].second);
        return out;
    }

    Value cached_library_details(const std::string& app_id, const std::string& fallback_name = "") {
        Value cached;
        {
            std::lock_guard lock(mu_);
            cached = cache_.get(app_id);
        }
        if (cached.truthy()) {
            if (util::py_str(util::get_or(cached, "details_state", "")) == "missing") {
                return Value(Object{
                    {"name", !fallback_name.empty() ? fallback_name : util::sor(cached.get("name"), "Unknown Game (" + app_id + ")")},
                    {"appid", app_id},
                    {"developers", Value(Array{})},
                    {"publishers", Value(Array{})},
                    {"header_image", ""},
                    {"short_description", ""},
                    {"details_state", "missing"},
                });
            }
            return cached;
        }
        if (util::isdigit_str(app_id)) {
            auto alias = alias_fallback_game(app_id);
            if (alias) return *alias;
        }
        return Value(Object{
            {"name", !fallback_name.empty() ? fallback_name : "Unknown Game (" + app_id + ")"},
            {"appid", app_id},
            {"developers", Value(Array{})},
            {"publishers", Value(Array{})},
            {"header_image", util::isdigit_str(app_id) ? header_image_for_appid(app_id) : ""},
            {"short_description", ""},
            {"details_state", ""},
        });
    }

    bool is_seeded_stub(const std::string& app_id, const Value& payload) {
        if (!payload.truthy()) return false;
        if (util::py_str(util::get_or(payload, "details_state", "")) == "missing") return false;
        std::string name = util::sor(util::get_or(payload, "name", ""));
        std::string header = util::sor(util::get_or(payload, "header_image", ""));
        if (header.empty()) header = util::sor(util::get_or(payload, "headerImage", ""));
        std::string sd = util::sor(util::get_or(payload, "short_description", ""));
        if (sd.empty()) sd = util::sor(util::get_or(payload, "shortDescription", ""));
        if (util::starts_with(name, "Unknown Game")) return true;
        return header == header_image_for_appid(app_id) && !payload.get("developers").truthy() && !payload.get("publishers").truthy() && sd.empty();
    }

    std::vector<Value> store_search_items(const std::string& query, double timeout = 8) {
        std::string url = config::STORE_SEARCH_URL + "?term=" + util::url_quote(query) + "&l=english&cc=US";
        Value data = http::get_json(url, timeout);
        std::vector<Value> out;
        for (auto& item : data.get("items").arr())
            if (item.get("id").truthy()) out.push_back(item);
        return out;
    }

    Value search_suggestions(const std::string& query, size_t limit = 6) {
        std::string clean = util::strip(query);
        if (clean.empty()) return Value(Array{});
        if (util::isdigit_str(clean)) {
            auto game = get_app_details(clean, 8);
            if (!game) game = alias_fallback_game(clean);
            if (!game) return Value(Array{});
            return Value(Array{Value(Object{
                {"id", id_value(util::py_str(game->get("appid")))},
                {"name", game->get("name")},
                {"tiny_image", util::get_or(*game, "header_image", "")},
            })});
        }

        std::string alias_query = util::normalize_name(clean);
        std::vector<Value> alias_hits;
        std::vector<std::pair<std::string, std::string>> alias_list;
        {
            std::lock_guard lock(mu_);
            aliases_.obj().for_each([&](const std::string& alias, const Value& appid) { alias_list.emplace_back(alias, appid.str()); });
        }
        for (auto& [alias, appid] : alias_list) {
            if (!alias_query.empty() && (alias_query == alias || util::contains(alias, alias_query) || util::contains(alias_query, alias))) {
                auto game = get_app_details(appid, 8);
                if (!game) game = alias_fallback_game(appid);
                if (game)
                    alias_hits.push_back(Value(Object{
                        {"id", id_value(util::py_str(game->get("appid")))},
                        {"name", game->get("name")},
                        {"tiny_image", util::get_or(*game, "header_image", "")},
                    }));
            }
        }
        if (!alias_hits.empty()) {
            Array dedup;
            std::unordered_set<std::string> seen_ids;
            for (auto& item : alias_hits)
                if (seen_ids.insert(util::py_str(item.get("id"))).second) dedup.push_back(item);
            if (dedup.size() > limit) dedup.resize(limit);
            return Value(std::move(dedup));
        }

        Array suggestions;
        std::unordered_set<std::string> seen;
        for (auto& payload : cached_name_matches(clean, limit)) {
            std::string appid = util::py_str(util::get_or(payload, "appid", ""));
            if (!seen.insert(appid).second) continue;
            suggestions.push_back(Value(Object{
                {"id", id_value(appid)},
                {"name", util::get_or(payload, "name", "Unknown Game (" + appid + ")")},
                {"tiny_image", util::get_or(payload, "header_image", "")},
            }));
            if (suggestions.size() >= limit) return Value(std::move(suggestions));
        }
        try {
            for (auto& item : store_search_items(clean, 8)) {
                std::string appid = util::py_str(util::get_or(item, "id", ""));
                if (appid.empty() || !seen.insert(appid).second) continue;
                suggestions.push_back(item);
                if (suggestions.size() >= limit) break;
            }
        } catch (...) {
        }
        if (suggestions.size() > limit) suggestions.resize(limit);
        return Value(std::move(suggestions));
    }

    std::optional<Value> search_game(const std::string& raw_query, double timeout = 8) {
        std::string query = util::strip(raw_query);
        if (query.empty()) return std::nullopt;
        try {
            if (util::isdigit_str(query)) {
                auto g = get_app_details(query, timeout);
                return g ? g : alias_fallback_game(query);
            }
            std::string alias_appid = alias_for(util::normalize_name(query));
            if (!alias_appid.empty()) {
                auto g = get_app_details(alias_appid, timeout);
                if (!g) g = alias_fallback_game(alias_appid);
                if (g) return g;
            }
            auto cached = cached_name_matches(query, 1);
            std::optional<Value> best_cached;
            if (!cached.empty()) best_cached = cached[0];
            int best_score = best_cached ? score_name(query, util::py_str(util::get_or(*best_cached, "name", ""))) : 0;
            if (best_score >= 85) return best_cached;

            auto items = store_search_items(query, timeout);
            if (!items.empty()) {
                std::vector<Value> ranked;
                for (auto& item : items)
                    if (item.get("id").truthy()) ranked.push_back(item);
                std::stable_sort(ranked.begin(), ranked.end(), [&](const Value& a, const Value& b) {
                    int sa = score_name(query, util::py_str(util::get_or(a, "name", ""))), sb = score_name(query, util::py_str(util::get_or(b, "name", "")));
                    if (sa != sb) return sa > sb;
                    return util::lower(util::py_str(util::get_or(a, "name", ""))) < util::lower(util::py_str(util::get_or(b, "name", "")));
                });
                if (!ranked.empty() && score_name(query, util::py_str(util::get_or(ranked[0], "name", ""))) > 0) {
                    auto resolved = get_app_details(util::py_str(ranked[0].get("id")), timeout);
                    if (resolved) return resolved;
                }
            }
            if (best_cached) return best_cached;
            return std::nullopt;
        } catch (...) {
            std::string alias_appid = alias_for(util::normalize_name(query));
            if (!alias_appid.empty()) {
                auto g = get_app_details(alias_appid, timeout);
                if (!g) g = alias_fallback_game(alias_appid);
                if (g) return g;
            }
            auto cached = cached_name_matches(query, 1);
            if (!cached.empty()) return cached[0];
            return std::nullopt;
        }
    }

    std::optional<Value> fetch_bonker_details(const std::string& app_id, double timeout = 8) {
        try {
            Value data = http::get_json(config::BONKER_API_URL + "?appids=" + app_id + "&detail=basic", timeout);
            if (data.get("success").truthy() && data.get("data").truthy()) {
                const Value& info = data.get("data");
                Array devs;
                const Value& src = info.get("developers").truthy() ? info.get("developers") : info.get("genres");
                for (size_t i = 0; i < src.arr().size() && i < 2; ++i) devs.push_back(util::get_or(src.arr()[i], "description", ""));
                return normalize_game_payload(app_id, Value(Object{
                                                          {"name", util::get_or(info, "name", "")},
                                                          {"appid", app_id},
                                                          {"header_image", util::get_or(info, "header_image", "")},
                                                          {"short_description", util::get_or(info, "short_description", "")},
                                                          {"developers", Value(std::move(devs))},
                                                          {"publishers", Value(Array{})},
                                                          {"details_state", "fetched"},
                                                      }));
            }
        } catch (...) {
        }
        return std::nullopt;
    }

    std::optional<Value> get_app_details(const std::string& app_id, double timeout = 8) {
        Value cached;
        {
            std::lock_guard lock(mu_);
            cached = cache_.get(app_id);
        }
        if (cached.truthy() && !is_seeded_stub(app_id, cached) && util::py_str(cached.get("details_state")) != "missing" && cached.get("app_type").truthy())
            return cached;
        try {
            Value data = http::get_json(config::APP_DETAILS_URL + "?appids=" + app_id, timeout);
            if (!data.get(app_id).get("success").truthy()) {
                auto bonker = fetch_bonker_details(app_id, timeout);
                if (bonker) {
                    put_cache(app_id, *bonker);
                    return bonker;
                }
                std::string fallback_name = util::sor(cached.get("name"), "Unknown Game (" + app_id + ")");
                Value missing = normalize_game_payload(app_id, Value(Object{
                                                                    {"name", fallback_name},
                                                                    {"appid", app_id},
                                                                    {"header_image", ""},
                                                                    {"short_description", ""},
                                                                    {"details_state", "missing"},
                                                                }));
                put_cache(app_id, missing);
                return missing;
            }
            Value info = data.get(app_id).get("data");
            info.set("details_state", "fetched");
            Value result = normalize_game_payload(app_id, info);
            put_cache(app_id, result);
            return result;
        } catch (...) {
            auto bonker = fetch_bonker_details(app_id, timeout);
            if (bonker) {
                put_cache(app_id, *bonker);
                return bonker;
            }
            if (cached.truthy()) return cached;
            return std::nullopt;
        }
    }

    Value get_many_app_details(const std::vector<std::string>& app_ids, double timeout = 8) {
        Value results(Object{});
        std::vector<std::string> missing;
        for (auto& app_id : app_ids) {
            if (!util::isdigit_str(app_id)) continue;
            Value cached;
            {
                std::lock_guard lock(mu_);
                cached = cache_.get(app_id);
            }
            if (cached.truthy() && !is_seeded_stub(app_id, cached) && util::py_str(cached.get("details_state")) != "missing") results.set(app_id, cached);
            else missing.push_back(app_id);
        }
        if (missing.empty()) return results;
        auto fetched = util::parallel_map<std::string, std::optional<Value>>(
            missing, 8, [&](const std::string& id) { return get_app_details(id, timeout); });
        for (size_t i = 0; i < missing.size(); ++i)
            if (fetched[i] && fetched[i]->truthy()) results.set(missing[i], *fetched[i]);
        return results;
    }

    std::optional<Value> resolve_candidate_name(const std::string& name) {
        auto result = search_game(name, 2);
        if (!result) return std::nullopt;
        std::string cn = util::normalize_name(name), rn = util::normalize_name(util::py_str(util::get_or(*result, "name", "")));
        if (cn.empty() || rn.empty()) return std::nullopt;
        if (cn == rn || util::contains(rn, cn) || util::contains(cn, rn)) return result;
        return std::nullopt;
    }

    // ---------------------------------------------------------------- IGDB

    std::vector<Value> igdb_search(const std::string& raw_query, double timeout = 10) {
        std::string query = util::strip(raw_query);
        if (query.empty()) return {};
        try {
            Value data = http::get_json(config::IGDB_PROXY_URL + "?search=" + util::url_quote(query), timeout);
            if (data.is_object() && data.contains("error")) return {};
            if (data.is_array()) return data.arr();
        } catch (...) {
        }
        return {};
    }

    std::string igdb_cover_for_name(const std::string& name, double timeout = 6) {
        std::string key = util::normalize_name(name);
        if (key.empty()) return "";
        {
            std::lock_guard lock(mu_);
            if (igdb_cache_.contains(key)) return util::py_str(util::get_or(igdb_cache_.get(key), "cover_image_url", ""));
        }
        if (timeout <= 0) return "";
        auto result = igdb_best_match(name, timeout);
        if (result) return util::py_str(util::get_or(*result, "cover_image_url", ""));
        std::lock_guard lock(mu_);
        igdb_cache_.set(key, Value(Object{{"cover_image_url", ""}, {"short_description", ""}}));
        return "";
    }

    std::optional<Value> igdb_best_match(const std::string& query, double timeout = 10) {
        std::string key = util::normalize_name(query);
        if (key.empty()) return std::nullopt;
        {
            std::lock_guard lock(mu_);
            if (igdb_cache_.contains(key)) {
                Value cached = igdb_cache_.get(key);
                if (cached.get("cover_image_url").truthy()) return cached;
                return std::nullopt;
            }
        }
        auto results = igdb_search(query, timeout);
        if (results.empty()) {
            {
                std::lock_guard lock(mu_);
                igdb_cache_.set(key, Value(Object{{"cover_image_url", ""}, {"short_description", ""}}));
            }
            save_cache();
            return std::nullopt;
        }
        std::string query_lower = util::strip(util::lower(query));
        std::optional<Value> best;
        for (auto& game : results) {
            if (util::lower(util::py_str(util::get_or(game, "name", ""))) == query_lower) {
                best = extract_igdb_data(game);
                break;
            }
        }
        if (!best) {
            auto search_words = util::split_ws(query_lower);
            double top_score = -1;
            const Value* top = nullptr;
            for (auto& game : results) {
                std::string gname = util::lower(util::py_str(util::get_or(game, "name", "")));
                auto game_words = util::split_ws(gname);
                double similarity = util::sequence_ratio(query_lower, gname);
                double exact_start = util::starts_with(gname, query_lower) ? 1.5 : 1.0;
                bool all = std::all_of(search_words.begin(), search_words.end(),
                                       [&](const std::string& w) { return std::find(game_words.begin(), game_words.end(), w) != game_words.end(); });
                double all_words = all ? 1.3 : 1.0;
                double diff = std::abs(static_cast<double>(game_words.size()) - static_cast<double>(search_words.size()));
                double extra_penalty = std::max(1.0 - diff * 0.15, 0.5);
                double pop_bonus = 1.0 + util::get_or(game, "total_rating", 0).as_double() / 2000.0;
                double score = similarity * exact_start * all_words * extra_penalty * pop_bonus;
                if (score > top_score) {  // stable: first of equal scores wins
                    top_score = score;
                    top = &game;
                }
            }
            if (top && top_score > 0.6) best = extract_igdb_data(*top);
        }
        {
            std::lock_guard lock(mu_);
            igdb_cache_.set(key, best ? *best : Value(Object{{"cover_image_url", ""}, {"short_description", ""}}));
        }
        save_cache();
        return best;
    }

    static Value extract_igdb_data(const Value& game) {
        const Value& cover = game.get("cover");
        std::string image_id = cover.is_object() ? util::py_str(util::get_or(cover, "image_id", "")) : "";
        std::string summary = util::py_str(util::get_or(game, "summary", ""));
        return Value(Object{
            {"igdb_id", game.get("id")},
            {"name", util::get_or(game, "name", "")},
            {"cover_image_id", image_id},
            {"cover_image_url", image_id.empty() ? "" : "https://images.igdb.com/igdb/image/upload/t_cover_big/" + image_id + ".jpg"},
            {"short_description", summary.empty() ? "" : util::truncate_chars(summary, 200)},
            {"total_rating", util::get_or(game, "total_rating", 0)},
        });
    }

private:
    static Value id_value(const std::string& appid) {
        if (util::isdigit_str(appid)) {
            try { return Value(static_cast<int64_t>(std::stoll(appid))); } catch (...) {}
        }
        return Value(appid);
    }

    void put_cache(const std::string& app_id, const Value& v) {
        std::lock_guard lock(mu_);
        cache_.set(app_id, v);
    }

    std::recursive_mutex mu_;
    Value cache_;
    Value aliases_{Object{}};
    Value igdb_cache_;
};
