// storage.py: persistent user state (settings, history, overrides).
#pragma once

#include <mutex>
#include <set>

#include "config.hpp"

inline void migrate_legacy_files() {
    std::vector<std::pair<std::string, std::string>> migrations = {
        {config::legacy_state_file(), config::state_file()},
        {config::legacy_steam_cache_file(), config::steam_cache_file()},
    };
    std::string legacy = config::legacy_data_dir();
    if (!legacy.empty()) {
        migrations.push_back({util::path_join(legacy, "ghosthunter_state.json"), config::state_file()});
        migrations.push_back({util::path_join(legacy, "ghosthunter_appcache.json"), config::steam_cache_file()});
    }
    for (auto& [from, to] : migrations) {
        try {
            if (util::exists(from) && !util::exists(to)) {
                auto text = util::read_file(from);
                if (text) util::write_file(to, *text);
            }
        } catch (...) {
        }
    }
}

class StateStore {
public:
    StateStore() {
        migrate_legacy_files();
        data_ = util::safe_read_json(config::state_file(), config::default_state());
        if (!data_.is_object()) data_ = config::default_state();
        if (!data_.get("archived_appids").is_array()) data_.set("archived_appids", Value(Array{}));
        if (!data_.get("search_history").is_array()) data_.set("search_history", Value(Array{}));
        if (!data_.get("excluded_games").is_object()) data_.set("excluded_games", Value(Object{}));
        if (!data_.get("theme").is_string()) data_.set("theme", "mono");
        if (!data_.get("font").is_string()) data_.set("font", "georgia");
        // One-time switch to the new minimal look for existing installs.
        if (!data_.get("mono_ui_applied").truthy()) {
            data_.set("theme", "mono");
            data_.set("font", "georgia");
            data_.set("mono_ui_applied", true);
        }
        if (!data_.get("custom_theme_color").is_string()) data_.set("custom_theme_color", "#d946ef");
        if (!data_.get("custom_theme_presets").is_array()) data_.set("custom_theme_presets", Value(Array{}));
        if (!data_.get("font_size").is_number()) data_.set("font_size", 100);
    }

    void save() {
        std::lock_guard lock(mu_);
        util::safe_write_json(config::state_file(), data_);
    }

    std::vector<std::string> archived_appids() {
        std::lock_guard lock(mu_);
        std::vector<std::string> out;
        for (auto& v : data_.get("archived_appids").arr()) out.push_back(util::py_str(v));
        return out;
    }

    void set_archived(const std::string& appid, bool archived) {
        std::lock_guard lock(mu_);
        auto ids = archived_appids();
        std::set<std::string> bucket(ids.begin(), ids.end());
        if (archived) bucket.insert(appid);
        else bucket.erase(appid);
        Array arr;
        for (auto& id : bucket) arr.push_back(id);
        data_.set("archived_appids", Value(std::move(arr)));
        save();
    }

    Value excluded_games() {
        std::lock_guard lock(mu_);
        Value v = data_.get("excluded_games");
        return v.is_object() ? v : Value(Object{});
    }

    void set_excluded(const Value& game, bool excluded) {
        std::lock_guard lock(mu_);
        std::string key = util::sor(game.get("appid"));
        if (key.empty()) return;
        Value bucket = excluded_games();
        if (excluded) {
            bucket.set(key, Value(Object{{"appid", key},
                                         {"name", util::get_or(game, "name", key)},
                                         {"header_image", util::get_or(game, "header_image", "")}}));
        } else {
            bucket.erase(key);
        }
        data_.set("excluded_games", bucket);
        save();
    }

    Value history() {
        std::lock_guard lock(mu_);
        Value h = data_.get("search_history");
        return h.is_array() ? h : Value(Array{});
    }

    void record_history(const Value& game) {
        std::lock_guard lock(mu_);
        std::string appid = util::py_str(util::get_or(game, "appid", ""));
        if (appid.empty()) return;
        Array out;
        out.push_back(Value(Object{{"appid", appid}, {"name", util::get_or(game, "name", "Unknown Game (" + appid + ")")}}));
        for (auto& item : history().arr())
            if (util::py_str(item.get("appid")) != appid) out.push_back(item);
        if (out.size() > 20) out.resize(20);
        data_.set("search_history", Value(std::move(out)));
        save();
    }

    void remove_history_item(const std::string& appid) {
        std::lock_guard lock(mu_);
        Array out;
        for (auto& item : history().arr())
            if (util::py_str(item.get("appid")) != appid) out.push_back(item);
        data_.set("search_history", Value(std::move(out)));
        save();
    }

    void clear_history() {
        std::lock_guard lock(mu_);
        data_.set("search_history", Value(Array{}));
        save();
    }

    std::string theme() { std::lock_guard lock(mu_); return util::py_str(util::get_or(data_, "theme", "mono")); }
    void set_theme(const std::string& name) {
        std::lock_guard lock(mu_);
        data_.set("theme", name.empty() ? "mono" : name);
        save();
    }

    std::string theme_mode() {
        std::lock_guard lock(mu_);
        std::string v = util::py_str(util::get_or(data_, "theme_mode", "system"));
        return (v == "system" || v == "dark" || v == "light") ? v : "system";
    }
    void set_theme_mode(const std::string& mode) {
        std::lock_guard lock(mu_);
        std::string v = mode.empty() ? "system" : mode;
        data_.set("theme_mode", (v == "system" || v == "dark" || v == "light") ? v : "system");
        save();
    }

    std::string font() { std::lock_guard lock(mu_); return util::py_str(util::get_or(data_, "font", "georgia")); }
    void set_font(const std::string& name) {
        std::lock_guard lock(mu_);
        data_.set("font", name.empty() ? "inter" : name);
        save();
    }

    std::string custom_theme_color() { std::lock_guard lock(mu_); return util::py_str(util::get_or(data_, "custom_theme_color", "#d946ef")); }
    void set_custom_theme_color(const std::string& c) {
        std::lock_guard lock(mu_);
        data_.set("custom_theme_color", c.empty() ? "#d946ef" : c);
        save();
    }
    std::string custom_theme_color_2() { std::lock_guard lock(mu_); return util::py_str(util::get_or(data_, "custom_theme_color_2", "#fb7185")); }
    void set_custom_theme_color_2(const std::string& c) {
        std::lock_guard lock(mu_);
        data_.set("custom_theme_color_2", c.empty() ? "#fb7185" : c);
        save();
    }
    bool custom_theme_use_second_color() { std::lock_guard lock(mu_); return data_.get("custom_theme_use_second_color").truthy(); }
    void set_custom_theme_use_second_color(bool enabled) {
        std::lock_guard lock(mu_);
        data_.set("custom_theme_use_second_color", enabled);
        save();
    }

    Value custom_theme_presets() {
        std::lock_guard lock(mu_);
        Array result;
        const Value& presets = data_.get("custom_theme_presets");
        if (!presets.is_array()) return Value(Array{});
        for (auto& item : presets.arr()) {
            if (!item.is_object()) continue;
            std::string name = util::strip(util::sor(item.get("name")));
            std::string color = util::strip(util::sor(item.get("color")));
            if (name.empty() || color.empty()) continue;
            Value entry(Object{{"name", name}, {"color", color}});
            std::string color2 = util::strip(util::sor(item.get("color2")));
            if (!color2.empty()) entry.set("color2", color2);
            entry.set("use_second", item.get("use_second").truthy());
            result.push_back(entry);
        }
        return Value(std::move(result));
    }
    void set_custom_theme_presets(const Value& presets) {
        std::lock_guard lock(mu_);
        data_.set("custom_theme_presets", presets);
        save();
    }

    void add_custom_theme_preset(const std::string& name, const std::string& color, const std::string& color2, bool use_second) {
        std::lock_guard lock(mu_);
        std::string clean_name = util::truncate_chars(util::strip(name.empty() ? "Custom Theme" : name), 40);
        if (clean_name.empty()) clean_name = "Custom Theme";
        std::string clean_color = util::strip(color.empty() ? "#d946ef" : color);
        std::string clean_color2 = util::strip(color2.empty() ? "#fb7185" : color2);
        Array presets;
        for (auto& item : custom_theme_presets().arr())
            if (util::lower(item.get("name").str()) != util::lower(clean_name)) presets.push_back(item);
        presets.push_back(Value(Object{{"name", clean_name}, {"color", clean_color}, {"color2", clean_color2}, {"use_second", use_second}}));
        if (presets.size() > 12) presets.resize(12);
        data_.set("custom_theme_presets", Value(std::move(presets)));
        save();
    }

    void delete_custom_theme_preset(const std::string& name) {
        std::lock_guard lock(mu_);
        std::string clean = util::lower(util::strip(name));
        Array presets;
        for (auto& item : custom_theme_presets().arr())
            if (util::lower(item.get("name").str()) != clean) presets.push_back(item);
        data_.set("custom_theme_presets", Value(std::move(presets)));
        save();
    }

    int font_size() {
        std::lock_guard lock(mu_);
        Value fs = util::get_or(data_, "font_size", 100);
        if (fs.is_string()) {
            try { return std::clamp(std::stoi(fs.str()), 75, 130); } catch (...) { return 100; }
        }
        if (!fs.is_number() && !fs.is_bool()) return 100;
        return static_cast<int>(std::clamp<int64_t>(fs.as_int(), 75, 130));
    }
    void set_font_size(const Value& size) {
        std::lock_guard lock(mu_);
        int clamped = 100;
        if (size.is_number()) clamped = static_cast<int>(std::clamp<int64_t>(size.as_int(), 75, 130));
        else if (size.is_string()) {
            try { clamped = std::clamp(std::stoi(size.str()), 75, 130); } catch (...) { clamped = 100; }
        }
        data_.set("font_size", clamped);
        save();
    }

    Value game_overrides() {
        std::lock_guard lock(mu_);
        Value v = data_.get("game_overrides");
        return v.is_object() ? v : Value(Object{});
    }

    void set_game_override(const std::string& old_appid, const std::string& new_appid, const std::string& name, const std::string& header_image) {
        std::lock_guard lock(mu_);
        Value overrides = game_overrides();
        overrides.set(old_appid, Value(Object{{"appid", new_appid.empty() ? old_appid : new_appid}, {"name", name}, {"header_image", header_image}}));
        data_.set("game_overrides", overrides);
        save();
    }

    Value custom_library_games() {
        std::lock_guard lock(mu_);
        Value v = data_.get("custom_library_games");
        return v.is_object() ? v : Value(Object{});
    }

    void add_custom_library_game(const Value& record) {
        std::lock_guard lock(mu_);
        std::string appid = util::strip(util::sor(record.get("appid")));
        if (appid.empty()) return;
        Value custom = custom_library_games();
        custom.set(appid, record);
        data_.set("custom_library_games", custom);
        save();
    }

    void remove_custom_library_game(const std::string& appid) {
        std::lock_guard lock(mu_);
        Value custom = custom_library_games();
        if (custom.erase(appid)) {
            data_.set("custom_library_games", custom);
            save();
        }
    }

    void remove_game_override(const std::string& appid) {
        std::lock_guard lock(mu_);
        Value overrides = game_overrides();
        bool changed = false;
        std::vector<std::string> keys = overrides.obj().keys();
        for (auto& old_appid : keys) {
            const Value& entry = overrides.get(old_appid);
            if (old_appid == appid || util::sor(entry.get("appid")) == appid) {
                overrides.erase(old_appid);
                changed = true;
            }
        }
        if (changed) {
            data_.set("game_overrides", overrides);
            save();
        }
    }

private:
    std::recursive_mutex mu_;
    Value data_;
};
