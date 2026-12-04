from __future__ import annotations

from pathlib import Path
from typing import Any

from .config import (
    DEFAULT_STATE,
    LEGACY_DATA_DIR,
    LEGACY_STATE_FILE,
    LEGACY_STEAM_CACHE_FILE,
    STATE_FILE,
    STEAM_CACHE_FILE,
)
from .utils import safe_read_json, safe_write_json


def migrate_legacy_files() -> None:
    migrations = [
        (LEGACY_STATE_FILE, STATE_FILE),
        (LEGACY_STEAM_CACHE_FILE, STEAM_CACHE_FILE),
    ]

    if LEGACY_DATA_DIR is not None:
        migrations.extend([
            (LEGACY_DATA_DIR / "ghosthunter_state.json", STATE_FILE),
            (LEGACY_DATA_DIR / "ghosthunter_appcache.json", STEAM_CACHE_FILE),
        ])

    for legacy, current in migrations:
        try:
            if legacy.exists() and not current.exists():
                current.write_text(legacy.read_text(encoding="utf-8"), encoding="utf-8")
        except Exception:
            pass


class StateStore:
    def __init__(self) -> None:
        migrate_legacy_files()
        self.data = safe_read_json(STATE_FILE, DEFAULT_STATE.copy())
        if not isinstance(self.data.get("archived_appids"), list):
            self.data["archived_appids"] = []
        if not isinstance(self.data.get("search_history"), list):
            self.data["search_history"] = []
        if not isinstance(self.data.get("excluded_games"), dict):
            self.data["excluded_games"] = {}
        if not isinstance(self.data.get("theme"), str):
            self.data["theme"] = "mono"
        if not isinstance(self.data.get("font"), str):
            self.data["font"] = "georgia"
        # One-time switch to the new minimal look for existing installs.
        if not self.data.get("mono_ui_applied"):
            self.data["theme"] = "mono"
            self.data["font"] = "georgia"
            self.data["mono_ui_applied"] = True
        if not isinstance(self.data.get("custom_theme_color"), str):
            self.data["custom_theme_color"] = "#d946ef"
        if not isinstance(self.data.get("custom_theme_presets"), list):
            self.data["custom_theme_presets"] = []
        if not isinstance(self.data.get("font_size"), (int, float)):
            self.data["font_size"] = 100

    def save(self) -> None:
        safe_write_json(STATE_FILE, self.data)

    def archived_appids(self) -> list[str]:
        return [str(value) for value in self.data.get("archived_appids", [])]

    def set_archived(self, appid: str, archived: bool) -> None:
        bucket = set(self.archived_appids())
        if archived:
            bucket.add(str(appid))
        else:
            bucket.discard(str(appid))
        self.data["archived_appids"] = sorted(bucket)
        self.save()

    def excluded_games(self) -> dict[str, Any]:
        return dict(self.data.get("excluded_games", {}))

    def set_excluded(self, game: dict[str, Any], excluded: bool) -> None:
        key = str(game.get("appid") or "")
        if not key: return
        bucket = self.excluded_games()
        if excluded: bucket[key] = {"appid":key,"name":game.get("name",key),"header_image":game.get("header_image","")}
        else: bucket.pop(key, None)
        self.data["excluded_games"] = bucket
        self.save()

    def history(self) -> list[dict[str, Any]]:
        return list(self.data.get("search_history", []))

    def record_history(self, game: dict[str, Any]) -> None:
        appid = str(game.get("appid", ""))
        if not appid:
            return
        history = [item for item in self.history() if str(item.get("appid")) != appid]
        history.insert(0, {"appid": appid, "name": game.get("name", f"Unknown Game ({appid})")})
        self.data["search_history"] = history[:20]
        self.save()

    def remove_history_item(self, appid: str) -> None:
        self.data["search_history"] = [
            item for item in self.history() if str(item.get("appid")) != str(appid)
        ]
        self.save()

    def clear_history(self) -> None:
        self.data["search_history"] = []
        self.save()

    def theme(self) -> str:
        return str(self.data.get("theme", "mono"))

    def set_theme(self, theme_name: str) -> None:
        self.data["theme"] = str(theme_name or "mono")
        self.save()

    def theme_mode(self) -> str:
        value = str(self.data.get("theme_mode", "system"))
        return value if value in ("system", "dark", "light") else "system"

    def set_theme_mode(self, mode: str) -> None:
        value = str(mode or "system")
        self.data["theme_mode"] = value if value in ("system", "dark", "light") else "system"
        self.save()

    def font(self) -> str:
        return str(self.data.get("font", "georgia"))

    def set_font(self, font_name: str) -> None:
        self.data["font"] = str(font_name or "inter")
        self.save()

    def custom_theme_color(self) -> str:
        return str(self.data.get("custom_theme_color", "#d946ef"))

    def set_custom_theme_color(self, color: str) -> None:
        self.data["custom_theme_color"] = str(color or "#d946ef")
        self.save()

    def custom_theme_color_2(self) -> str:
        return str(self.data.get("custom_theme_color_2", "#fb7185"))

    def set_custom_theme_color_2(self, color: str) -> None:
        self.data["custom_theme_color_2"] = str(color or "#fb7185")
        self.save()

    def custom_theme_use_second_color(self) -> bool:
        return bool(self.data.get("custom_theme_use_second_color", False))

    def set_custom_theme_use_second_color(self, enabled: bool) -> None:
        self.data["custom_theme_use_second_color"] = bool(enabled)
        self.save()

    def custom_theme_presets(self) -> list[dict[str, Any]]:
        presets = self.data.get("custom_theme_presets", [])
        if not isinstance(presets, list):
            return []
        result: list[dict[str, Any]] = []
        for item in presets:
            if not isinstance(item, dict):
                continue
            name = str(item.get("name", "")).strip()
            color = str(item.get("color", "")).strip()
            if name and color:
                entry: dict[str, Any] = {"name": name, "color": color}
                color2 = str(item.get("color2", "")).strip()
                if color2:
                    entry["color2"] = color2
                entry["use_second"] = bool(item.get("use_second"))
                result.append(entry)
        return result

    def add_custom_theme_preset(self, name: str, color: str, color2: str = "#fb7185", use_second: bool = False) -> None:
        clean_name = str(name or "Custom Theme").strip()[:40] or "Custom Theme"
        clean_color = str(color or "#d946ef").strip()
        clean_color2 = str(color2 or "#fb7185").strip()
        presets = [item for item in self.custom_theme_presets() if item.get("name", "").lower() != clean_name.lower()]
        presets.append({"name": clean_name, "color": clean_color, "color2": clean_color2, "use_second": bool(use_second)})
        self.data["custom_theme_presets"] = presets[:12]
        self.save()

    def delete_custom_theme_preset(self, name: str) -> None:
        clean_name = str(name or "").strip().lower()
        self.data["custom_theme_presets"] = [
            item for item in self.custom_theme_presets()
            if item.get("name", "").lower() != clean_name
        ]
        self.save()

    def font_size(self) -> int:
        value = self.data.get("font_size", 100)
        try:
            return max(75, min(130, int(value)))
        except (TypeError, ValueError):
            return 100

    def set_font_size(self, size: int) -> None:
        try:
            clamped = max(75, min(130, int(size)))
        except (TypeError, ValueError):
            clamped = 100
        self.data["font_size"] = clamped
        self.save()

    def game_overrides(self) -> dict[str, Any]:
        return dict(self.data.get("game_overrides", {}))

    def set_game_override(self, old_appid: str, new_appid: str, name: str, header_image: str) -> None:
        overrides = self.game_overrides()
        overrides[str(old_appid)] = {
            "appid": str(new_appid or old_appid),
            "name": str(name or ""),
            "header_image": str(header_image or ""),
        }
        self.data["game_overrides"] = overrides
        self.save()

    def custom_library_games(self) -> dict[str, Any]:
        return dict(self.data.get("custom_library_games", {}))

    def add_custom_library_game(self, game_record: dict[str, Any]) -> None:
        appid = str(game_record.get("appid") or "").strip()
        if not appid:
            return
        custom = self.custom_library_games()
        custom[appid] = game_record
        self.data["custom_library_games"] = custom
        self.save()

    def remove_custom_library_game(self, appid: str) -> None:
        custom = self.custom_library_games()
        if str(appid) in custom:
            custom.pop(str(appid), None)
            self.data["custom_library_games"] = custom
            self.save()

    def remove_game_override(self, appid: str) -> None:
        key = str(appid)
        overrides = self.game_overrides()
        changed = False
        for old_appid in list(overrides.keys()):
            entry = overrides.get(old_appid) or {}
            if old_appid == key or str(entry.get("appid") or "") == key:
                overrides.pop(old_appid, None)
                changed = True
        if changed:
            self.data["game_overrides"] = overrides
            self.save()
