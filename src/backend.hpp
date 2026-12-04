// backend.py: every method the UI calls through window.pywebview.api.
#pragma once

#include <map>

#include "updater.hpp"

class Backend {
public:
    Backend() = default;

    // Dispatch one JS call. Throws on unknown method / missing argument,
    // which rejects the JS promise (as pywebview did on a Python exception).
    Value call(const std::string& method, const Value& args) {
        auto it = methods().find(method);
        if (it == methods().end()) throw std::runtime_error("Unknown API method: " + method);
        return (this->*(it->second))(args.arr());
    }

    static std::vector<std::string> method_names() {
        std::vector<std::string> names;
        for (auto& [name, fn] : methods()) names.push_back(name);
        return names;
    }

private:
    using Args = Array;
    using Method = Value (Backend::*)(const Args&);

    static const Value& arg(const Args& a, size_t i) {
        static const Value missing;
        return i < a.size() ? a[i] : missing;
    }
    static const Value& req(const Args& a, size_t i, const char* name) {
        if (i >= a.size()) throw std::runtime_error(std::string("missing required argument: '") + name + "'");
        return a[i];
    }
    static std::string s(const Value& v) { return util::sor(v); }
    static bool has(const Args& a, size_t i) { return i < a.size() && !a[i].is_null(); }

    static const std::map<std::string, Method>& methods() {
        static const std::map<std::string, Method> m = {
            {"ping", &Backend::ping},
            {"open_url", &Backend::open_url},
            {"open_path", &Backend::open_path},
            {"backup_path", &Backend::backup_path},
            {"backup_game", &Backend::backup_game},
            {"set_archived", &Backend::set_archived},
            {"set_excluded", &Backend::set_excluded},
            {"get_history", &Backend::get_history},
            {"remove_history_item", &Backend::remove_history_item},
            {"clear_history", &Backend::clear_history},
            {"search_suggestions", &Backend::search_suggestions},
            {"set_theme", &Backend::set_theme},
            {"set_theme_mode", &Backend::set_theme_mode},
            {"set_font", &Backend::set_font},
            {"set_custom_theme_color", &Backend::set_custom_theme_color},
            {"save_custom_theme_preset", &Backend::save_custom_theme_preset},
            {"delete_custom_theme_preset", &Backend::delete_custom_theme_preset},
            {"rename_custom_theme_preset", &Backend::rename_custom_theme_preset},
            {"update_custom_theme_preset", &Backend::update_custom_theme_preset},
            {"reorder_custom_theme_presets", &Backend::reorder_custom_theme_presets},
            {"set_font_size", &Backend::set_font_size},
            {"get_settings_info", &Backend::get_settings_info},
            {"check_for_updates", &Backend::check_for_updates},
            {"open_releases_page", &Backend::open_releases_page},
            {"download_update_installer", &Backend::download_update_installer},
            {"launch_update_installer", &Backend::launch_update_installer},
            {"download_portable_update", &Backend::download_portable_update},
            {"rescan_library", &Backend::rescan_library},
            {"scan_library", &Backend::scan_library},
            {"edit_game_details", &Backend::edit_game_details},
            {"add_custom_library_game", &Backend::add_custom_library_game},
            {"remove_custom_library_game", &Backend::remove_custom_library_game},
            {"add_library_search_game", &Backend::add_library_search_game},
            {"home_search", &Backend::home_search},
            {"delete_paths", &Backend::delete_paths},
            {"preview_game_appid", &Backend::preview_game_appid},
        };
        return m;
    }

    static Value ok() { return Value(Object{{"ok", true}}); }
    static Value err(const std::string& message) { return Value(Object{{"ok", false}, {"error", message}}); }

    void save_all() {
        state_.save();
        steam_.save_cache();
    }

    Value installed_catalog(bool force_rescan = false) {
        std::lock_guard lock(catalog_mu_);
        if (force_rescan || !catalog_) {
            catalog_ = scan::discover_installed_games(steam_);
            save_all();
        }
        return *catalog_;
    }

    UnifiedSearch unified_search() {
        Value catalog = installed_catalog();
        for (auto& game : state_.history().arr()) {
            std::string appid = util::sor(game.get("appid"));
            if (!appid.empty() && !catalog.contains(appid)) catalog.set(appid, game);
        }
        return UnifiedSearch(steam_, std::move(catalog), &state_);
    }

    // ------------------------------------------------------------ methods

    Value ping(const Args&) { return Value(Object{{"ok", true}, {"desktop", true}}); }

    Value open_url(const Args& a) {
        fileops::shell_open(util::py_str(req(a, 0, "url")));
        return ok();
    }
    Value open_path(const Args& a) { return fileops::open_path(util::py_str(req(a, 0, "path"))); }
    Value backup_path(const Args& a) { return fileops::backup_path(util::py_str(req(a, 0, "path")), arg(a, 1)); }
    Value backup_game(const Args& a) { return fileops::backup_game(req(a, 0, "game")); }

    Value set_archived(const Args& a) {
        std::string appid = util::py_str(req(a, 0, "appid"));
        bool archived = req(a, 1, "archived").truthy();
        state_.set_archived(appid, archived);
        save_all();
        return Value(Object{{"ok", true}, {"appid", appid}, {"archived", req(a, 1, "archived")}});
    }

    Value set_excluded(const Args& a) {
        std::string appid = util::py_str(req(a, 0, "appid"));
        Value game(Object{{"appid", req(a, 0, "appid")}, {"name", "Unknown Game (" + appid + ")"}});
        for (auto& item : unified_search().library_items({}).arr())
            if (util::py_str(item.get("appid")) == appid) {
                game = item;
                break;
            }
        state_.set_excluded(game, req(a, 1, "excluded").truthy());
        save_all();
        return ok();
    }

    Value get_history(const Args&) { return state_.history(); }
    Value remove_history_item(const Args& a) {
        state_.remove_history_item(util::py_str(req(a, 0, "appid")));
        save_all();
        return ok();
    }
    Value clear_history(const Args&) {
        state_.clear_history();
        save_all();
        return ok();
    }

    Value search_suggestions(const Args& a) {
        std::string raw = s(req(a, 0, "query"));
        std::string clean = util::strip(raw);
        std::string clean_norm = util::normalize_name(clean);
        Value catalog = installed_catalog();
        Array suggestions;
        std::unordered_set<std::string> seen;
        if (!clean.empty()) {
            std::vector<std::pair<int, Value>> ranked;
            for (size_t i = 0; i < catalog.obj().size(); ++i) {
                const Value& item = catalog.obj().value_at(i);
                std::string appid = util::py_str(util::get_or(item, "appid", ""));
                std::string name = util::py_str(util::get_or(item, "name", ""));
                std::string name_norm = util::normalize_name(name);
                int score = 0;
                if (clean == appid) score = 100;
                else if (!clean_norm.empty() && clean_norm == name_norm) score = 95;
                else if (!clean_norm.empty() && util::starts_with(name_norm, clean_norm)) score = 85;
                else if (!clean_norm.empty() && util::contains(name_norm, clean_norm)) score = 70;
                else if (util::contains(util::lower(name), util::lower(clean))) score = 50;
                if (score) ranked.emplace_back(score, item);
            }
            std::stable_sort(ranked.begin(), ranked.end(), [](auto& x, auto& y) {
                if (x.first != y.first) return x.first > y.first;
                return util::lower(util::py_str(util::get_or(x.second, "name", ""))) < util::lower(util::py_str(util::get_or(y.second, "name", "")));
            });
            for (auto& [score, item] : ranked) {
                std::string appid = util::py_str(util::get_or(item, "appid", ""));
                if (appid.empty() || !seen.insert(appid).second) continue;
                std::string image = util::py_str(util::get_or(item, "header_image", ""));
                if (image.empty() && util::isdigit_str(appid)) image = SteamAPI::header_image_for_appid(appid);
                Value id = util::isdigit_str(appid) ? Value(static_cast<int64_t>(std::stoll(appid))) : Value(appid);
                suggestions.push_back(Value(Object{{"id", id}, {"name", util::get_or(item, "name", "Unknown Game (" + appid + ")")}, {"tiny_image", image}}));
                if (suggestions.size() >= 6) return Value(std::move(suggestions));
            }
        }
        for (auto& item : steam_.search_suggestions(clean).arr()) {
            std::string appid = util::py_str(util::get_or(item, "id", ""));
            if (appid.empty() || !seen.insert(appid).second) continue;
            suggestions.push_back(item);
            if (suggestions.size() >= 6) break;
        }
        for (auto& sug : suggestions) {
            if (sug.get("tiny_image").truthy()) continue;
            try {
                std::string cover = steam_.igdb_cover_for_name(util::py_str(util::get_or(sug, "name", "")), 3);
                if (!cover.empty()) sug.set("tiny_image", cover);
            } catch (...) {
            }
        }
        if (suggestions.size() > 6) suggestions.resize(6);
        return Value(std::move(suggestions));
    }

    static bool option_allowed(const char* key, const std::string& id) {
        for (auto& o : config::rules().get(key).arr())
            if (util::py_str(o.get("id")) == id) return true;
        return false;
    }

    Value set_theme(const Args& a) {
        std::string name = util::py_str(req(a, 0, "theme_name"));
        state_.set_theme(option_allowed("theme_options", name) ? name : "mono");
        save_all();
        return Value(Object{{"ok", true}, {"theme", state_.theme()}});
    }
    Value set_theme_mode(const Args& a) {
        state_.set_theme_mode(s(req(a, 0, "mode")));
        save_all();
        return Value(Object{{"ok", true}, {"theme_mode", state_.theme_mode()}});
    }
    Value set_font(const Args& a) {
        std::string name = util::py_str(req(a, 0, "font_name"));
        state_.set_font(option_allowed("font_options", name) ? name : "inter");
        save_all();
        return Value(Object{{"ok", true}, {"font", state_.font()}});
    }

    static std::optional<std::string> normalize_hex(const Value& color) {
        std::string v = util::strip(util::sor(color));
        if (!util::starts_with(v, "#")) v = "#" + v;
        std::string hex = v.substr(1);
        auto is_hex = [](const std::string& h) {
            return std::all_of(h.begin(), h.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
        };
        if (hex.size() == 3 && is_hex(hex)) hex = std::string{hex[0], hex[0], hex[1], hex[1], hex[2], hex[2]};
        if (!(hex.size() == 6 && is_hex(hex))) return std::nullopt;
        return "#" + util::lower(hex);
    }

    Value theme_payload(bool with_presets) {
        Value out(Object{{"ok", true},
                         {"theme", state_.theme()},
                         {"custom_theme_color", state_.custom_theme_color()},
                         {"custom_theme_color_2", state_.custom_theme_color_2()},
                         {"custom_theme_use_second_color", state_.custom_theme_use_second_color()}});
        if (with_presets) out.set("custom_theme_presets", state_.custom_theme_presets());
        return out;
    }

    Value set_custom_theme_color(const Args& a) {
        auto value = normalize_hex(req(a, 0, "color"));
        if (!value) return err("Use a valid hex color like #d946ef.");
        state_.set_custom_theme_color(*value);
        if (arg(a, 1).truthy())
            if (auto v2 = normalize_hex(arg(a, 1))) state_.set_custom_theme_color_2(*v2);
        if (has(a, 2)) state_.set_custom_theme_use_second_color(arg(a, 2).truthy());
        state_.set_theme("custom");
        save_all();
        return theme_payload(false);
    }

    Value save_custom_theme_preset(const Args& a) {
        auto value = normalize_hex(req(a, 1, "color"));
        if (!value) return err("Use a valid hex color like #d946ef.");
        std::string name = util::truncate_chars(util::strip(util::sor(req(a, 0, "name"), "Custom Theme")), 40);
        if (name.empty()) name = "Custom Theme";
        std::optional<std::string> value2;
        if (arg(a, 2).truthy()) value2 = normalize_hex(arg(a, 2));
        bool second = has(a, 3) ? arg(a, 3).truthy() : state_.custom_theme_use_second_color();
        state_.add_custom_theme_preset(name, *value, value2.value_or("#fb7185"), second);
        state_.set_custom_theme_color(*value);
        if (value2) state_.set_custom_theme_color_2(*value2);
        state_.set_custom_theme_use_second_color(second);
        state_.set_theme("custom");
        save_all();
        return theme_payload(true);
    }

    Value presets_payload() { return Value(Object{{"ok", true}, {"custom_theme_presets", state_.custom_theme_presets()}}); }

    Value delete_custom_theme_preset(const Args& a) {
        state_.delete_custom_theme_preset(s(req(a, 0, "name")));
        save_all();
        return presets_payload();
    }

    Value rename_custom_theme_preset(const Args& a) {
        Value presets = state_.custom_theme_presets();
        std::string old_lower = util::lower(util::strip(s(req(a, 0, "old_name"))));
        std::string new_clean = util::truncate_chars(util::strip(s(req(a, 1, "new_name"))), 40);
        if (new_clean.empty()) return err("Name cannot be empty.");
        bool found = false;
        for (auto& item : presets.arr())
            if (util::lower(item.get("name").str()) == old_lower) {
                item.set("name", new_clean);
                found = true;
                break;
            }
        if (!found) return err("Preset not found.");
        state_.set_custom_theme_presets(presets);
        save_all();
        return presets_payload();
    }

    Value update_custom_theme_preset(const Args& a) {
        Value presets = state_.custom_theme_presets();
        std::string target = util::lower(util::strip(s(req(a, 0, "name"))));
        bool found = false;
        for (auto& item : presets.arr()) {
            if (util::lower(item.get("name").str()) != target) continue;
            if (arg(a, 1).truthy())
                if (auto c = normalize_hex(arg(a, 1))) item.set("color", *c);
            if (arg(a, 2).truthy())
                if (auto c2 = normalize_hex(arg(a, 2))) item.set("color2", *c2);
            if (has(a, 3)) item.set("use_second", arg(a, 3).truthy());
            found = true;
            break;
        }
        if (!found) return err("Preset not found.");
        state_.set_custom_theme_presets(presets);
        save_all();
        return presets_payload();
    }

    Value reorder_custom_theme_presets(const Args& a) {
        Array presets = state_.custom_theme_presets().arr();
        std::string drag = util::lower(util::strip(s(req(a, 0, "drag_name"))));
        std::string drop = util::lower(util::strip(s(req(a, 1, "drop_name"))));
        int drag_idx = -1, drop_idx = -1;
        for (size_t i = 0; i < presets.size(); ++i) {
            std::string n = util::lower(presets[i].get("name").str());
            if (n == drag) drag_idx = static_cast<int>(i);
            if (n == drop) drop_idx = static_cast<int>(i);
        }
        if (drag_idx < 0 || drop_idx < 0 || drag_idx == drop_idx) return err("Could not reorder presets.");
        Value dragged = presets[static_cast<size_t>(drag_idx)];
        presets.erase(presets.begin() + drag_idx);
        drop_idx = -1;
        for (size_t i = 0; i < presets.size(); ++i)
            if (util::lower(presets[i].get("name").str()) == drop) {
                drop_idx = static_cast<int>(i);
                break;
            }
        // Python list.insert(-1, x) inserts before the last element.
        size_t pos = drop_idx < 0 ? (presets.empty() ? 0 : presets.size() - 1) : static_cast<size_t>(drop_idx);
        presets.insert(presets.begin() + static_cast<long>(pos), dragged);
        state_.set_custom_theme_presets(Value(std::move(presets)));
        save_all();
        return presets_payload();
    }

    Value set_font_size(const Args& a) {
        state_.set_font_size(req(a, 0, "size"));
        save_all();
        return Value(Object{{"ok", true}, {"font_size", state_.font_size()}});
    }

    Value get_settings_info(const Args&) {
        Value payload = updater::get_settings_payload();
        payload.set("theme", state_.theme());
        payload.set("theme_options", config::rules().get("theme_options"));
        payload.set("font", state_.font());
        payload.set("font_options", config::rules().get("font_options"));
        payload.set("custom_theme_color", state_.custom_theme_color());
        payload.set("custom_theme_presets", state_.custom_theme_presets());
        payload.set("font_size", state_.font_size());
        payload.set("custom_theme_color_2", state_.custom_theme_color_2());
        payload.set("custom_theme_use_second_color", state_.custom_theme_use_second_color());
        payload.set("theme_mode", state_.theme_mode());
        return payload;
    }

    Value check_for_updates(const Args&) { return updater::check_for_updates(); }
    Value open_releases_page(const Args&) { return updater::open_releases_page(); }
    Value download_update_installer(const Args& a) {
        Value r = updater::download_asset(s(req(a, 0, "url")));
        if (!r.get("ok").truthy()) return r;
        return Value(Object{{"ok", true}, {"path", r.get("path")}, {"folder", util::get_or(r, "folder", "")}});
    }
    Value launch_update_installer(const Args& a) { return updater::launch_installer(s(req(a, 0, "path"))); }
    Value download_portable_update(const Args& a) { return download_update_installer(a); }

    Value rescan_library(const Args&) {
        installed_catalog(true);
        return scan_library_impl(true);
    }
    Value scan_library(const Args& a) { return scan_library_impl(arg(a, 0).truthy()); }

    Value scan_library_impl(bool use_cached_installed) {
        if (!use_cached_installed) installed_catalog();
        auto archived = state_.archived_appids();
        Value items = unified_search().library_items(std::unordered_set<std::string>(archived.begin(), archived.end()));
        Value excluded = state_.excluded_games();
        Array visible;
        for (auto& item : items.arr())
            if (!excluded.contains(util::py_str(item.get("appid")))) visible.push_back(item);
        Array excluded_items;
        excluded.obj().for_each([&](const std::string&, const Value& meta) {
            Value e = meta;
            for (auto& [k, v] : std::vector<std::pair<std::string, Value>>{{"excluded", true},
                                                                          {"paths", Value(Array{})},
                                                                          {"path_count", 0},
                                                                          {"total_size", 0},
                                                                          {"archived", false},
                                                                          {"hidden", false},
                                                                          {"installed", false},
                                                                          {"installed_sources", Value(Array{})},
                                                                          {"has_leftovers", false}})
                e.set(k, v);
            excluded_items.push_back(e);
        });
        save_all();
        return Value(Object{{"ok", true}, {"items", Value(std::move(visible))}, {"excluded_items", Value(std::move(excluded_items))}});
    }

    Value edit_game_details(const Args& a) {
        std::string old_key = util::strip(util::py_str(req(a, 0, "old_appid")));
        std::string new_key = util::strip(util::sor(req(a, 1, "new_appid"), old_key));
        if (!new_key.empty() && new_key != old_key) {
            std::unordered_set<std::string> taken;
            for (auto& k : installed_catalog().obj().keys()) taken.insert(k);
            for (auto& k : state_.custom_library_games().obj().keys()) taken.insert(k);
            state_.game_overrides().obj().for_each([&](const std::string& source, const Value& entry) {
                if (source != old_key) taken.insert(util::sor(entry.get("appid"), source));
            });
            for (auto& g : state_.history().arr()) taken.insert(util::sor(g.get("appid")));
            if (taken.count(new_key)) return err("AppID " + new_key + " is already used by another game in your library.");
        }
        state_.set_game_override(util::py_str(req(a, 0, "old_appid")), s(req(a, 1, "new_appid")), s(req(a, 2, "name")), s(req(a, 3, "header_image")));
        save_all();
        return ok();
    }

    Value make_record(const std::string& appid, const std::string& name, const std::string& header, const std::vector<Value>& paths) {
        int64_t total = 0;
        for (auto& p : paths) total += util::get_or(p, "size", 0).as_int();
        return Value(Object{
            {"appid", appid},
            {"name", name},
            {"header_image", header},
            {"paths", Value(Array(paths.begin(), paths.end()))},
            {"path_count", static_cast<int64_t>(paths.size())},
            {"total_size", total},
            {"sources", Value(Array{})},
            {"installed", false},
            {"has_leftovers", !paths.empty()},
            {"is_custom", true},
        });
    }

    Value add_custom_library_game(const Args& a) {
        std::string name_in = s(req(a, 1, "name"));
        std::string clean_appid = util::strip(s(req(a, 0, "appid")));
        if (clean_appid.empty()) clean_appid = "custom-" + util::normalize_name(name_in);
        std::string clean_name = util::strip(name_in);
        if (clean_name.empty()) clean_name = "Custom Game (" + clean_appid + ")";
        std::string custom_path = s(req(a, 3, "custom_path"));
        std::vector<Value> paths;
        if (!custom_path.empty() && util::exists(custom_path)) {
            paths.push_back(Value(Object{{"path", custom_path},
                                         {"category", "Save Files"},
                                         {"description", "Custom user path"},
                                         {"source", "custom"},
                                         {"risk", "safe"},
                                         {"size", static_cast<int64_t>(util::path_size(custom_path))},
                                         {"is_dir", util::isdir(custom_path)}}));
        } else {
            Value temp(Object{{"appid", util::isdigit_str(clean_appid) ? clean_appid : ""}, {"name", clean_name}});
            paths = saves::find_save_paths(temp, true, true);
        }
        Value record = make_record(clean_appid, clean_name, s(req(a, 2, "header_image")), paths);
        state_.add_custom_library_game(record);
        save_all();
        return Value(Object{{"ok", true}, {"game", record}, {"paths", record.get("paths")}, {"no_leftovers", paths.empty()}});
    }

    Value remove_custom_library_game(const Args& a) {
        std::string key = util::strip(s(req(a, 0, "appid")));
        if (key.empty()) return err("Missing AppID.");
        Value custom = state_.custom_library_games();
        std::string target = custom.contains(key) ? key : "";
        if (target.empty()) {
            state_.game_overrides().obj().for_each([&](const std::string& old_appid, const Value& entry) {
                if (target.empty() && util::sor(entry.get("appid")) == key && custom.contains(old_appid)) target = old_appid;
            });
        }
        if (target.empty()) return err("This game was not added manually, so it cannot be removed this way.");
        state_.remove_custom_library_game(target);
        state_.remove_game_override(target);
        state_.remove_game_override(key);
        save_all();
        return ok();
    }

    Value add_library_search_game(const Args& a) {
        std::string query = s(req(a, 0, "query"));
        UnifiedSearch search = unified_search();
        auto game = search.resolve_game(query);
        if (!game) {
            std::string appid = util::strip(query);
            if (util::isdigit_str(appid)) {
                auto details = steam_.get_app_details(appid, 3);
                if (details && details->truthy()) {
                    Value g(Object{{"appid", appid}});
                    details->obj().for_each([&](const std::string& k, const Value& v) { g.set(k, v); });
                    game = g;
                }
            }
            if (!game) return err("Game not found.");
        }
        auto paths = search.find_paths(*game, true);
        std::string appid = util::sor(game->get("appid"), "custom-" + util::normalize_name(util::py_str(util::get_or(*game, "name", "game"))));
        std::string name = util::py_str(util::get_or(*game, "name", "Game (" + appid + ")"));
        std::string header = util::py_str(util::get_or(*game, "header_image", ""));
        if (header.empty() && util::isdigit_str(appid)) header = SteamAPI::header_image_for_appid(appid);
        Value record = make_record(appid, name, header, paths);
        state_.add_custom_library_game(record);
        save_all();
        return Value(Object{{"ok", true}, {"game", record}, {"no_leftovers", paths.empty()}});
    }

    Value home_search(const Args& a) {
        std::string query = s(req(a, 0, "query"));
        UnifiedSearch search = unified_search();
        auto found = search.resolve_game(query);
        if (!found) return err("Game not found. Choose an exact game title or a search suggestion.");
        Value game = *found;
        auto paths = search.find_paths(game, true);
        if (paths.empty()) return err("No leftovers or save/config files were found for this game.");
        std::string appid = util::sor(game.get("appid"));
        if (util::isdigit_str(appid) && !(game.get("developers").truthy() || game.get("publishers").truthy())) {
            try {
                Value details = steam_.get_app_details(appid, 3).value_or(Value(Object{}));
                if (!details.is_object()) details = Value(Object{});
                game.set("developers", game.get("developers").truthy() ? game.get("developers") : util::get_or(details, "developers", Value(Array{})));
                game.set("publishers", game.get("publishers").truthy() ? game.get("publishers") : util::get_or(details, "publishers", Value(Array{})));
                game.set("short_description",
                         game.get("short_description").truthy() ? game.get("short_description") : util::get_or(details, "short_description", ""));
                game.set("header_image", game.get("header_image").truthy() ? game.get("header_image") : util::get_or(details, "header_image", ""));
            } catch (...) {
            }
        }
        if (!game.get("header_image").truthy() && util::isdigit_str(appid)) game.set("header_image", SteamAPI::header_image_for_appid(appid));
        state_.record_history(game);
        save_all();
        int64_t total = 0;
        for (auto& p : paths) total += util::get_or(p, "size", 0).as_int();
        return Value(Object{{"ok", true}, {"game", game}, {"paths", Value(Array(paths.begin(), paths.end()))}, {"total_size", total}});
    }

    Value delete_paths(const Args& a) {
        std::vector<std::string> paths;
        for (auto& p : req(a, 0, "paths").arr()) paths.push_back(util::py_str(p));
        return fileops::delete_paths(paths);
    }

    Value preview_game_appid(const Args& a) {
        std::string value = util::strip(s(req(a, 0, "appid")));
        if (value.empty()) return err("Enter a Steam AppID or game name.");
        std::optional<Value> game;
        if (util::isdigit_str(value)) game = steam_.get_app_details(value, 5);
        if (!game || util::starts_with(util::lower(util::sor(game->get("name"))), "unknown game")) game = steam_.search_game(value, 5);
        if (!game) {
            std::string alias = steam_.alias_for(util::normalize_name(value));
            if (!alias.empty()) game = steam_.get_app_details(alias, 5);
        }
        if (!game) return err("No public Steam game was found for this input.");
        std::string gid = util::sor(game->get("appid"));
        std::string header = util::sor(game->get("header_image"));
        if (header.empty() && util::isdigit_str(gid)) header = SteamAPI::header_image_for_appid(gid);
        if (header.empty()) {
            try {
                std::string cover = steam_.igdb_cover_for_name(util::py_str(util::get_or(*game, "name", "")), 3);
                if (!cover.empty()) header = cover;
            } catch (...) {
            }
        }
        Value g = *game;
        g.set("header_image", header);
        g.set("appid", gid.empty() ? value : gid);
        return Value(Object{{"ok", true}, {"game", g}});
    }

    StateStore state_;
    SteamAPI steam_;
    std::mutex catalog_mu_;
    std::optional<Value> catalog_;
};
