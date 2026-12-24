"""The trusted manager of plugins, in the process of the client.

Installed plugins are installations: each has a random installation_id that
keys its state, settings, data, handlers and errors. Several installations
may share one plugin_id (spec §3.2); an update keeps the installation_id.

The manager checks and stores packages and decides what starts. It never
runs plugin code: that happens in the plugin host process, reached through
ovygram_hosts.py, which gets the checked source of a plugin and answers
hooks and events.
"""

import ast
import base64
import copy
import hashlib
import io
import json
import logging
from logging.handlers import RotatingFileHandler
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import sys
import threading
import uuid
import zipfile

from hook_utils import HookCancelled
from ovygram_commands import Engine
from ovygram_deps import Dependencies, normalize_all
from ovygram_distribution import Distribution
from ovygram_helpers import Helpers, PROXY_ROUTES
from ovygram_hosts import (
    HostError, LocalHost, PluginError, ProcessHost, is_windows_shutting_down,
)
from ovygram_i18n import get_base_language, get_language, set_language as _set_i18n_language, tr, ui_language
from ovygram_registry import TRUSTED, protected_author
from ovygram_package import (MAX_PACKAGE, MAX_SOURCE, SDK_VERSION, archive_path, read_source,
                             read_zip)


STATE_VERSION = 2
INSTALLATION_ID = re.compile(r"[0-9a-f]{32}\Z")
VERSION_DIR = re.compile(r"[0-9a-f]{32}\Z")
# The package formats of the ecosystem and the local-only extra ones; every
# one is read with the same metadata rules.
SINGLE = (".ovyplugin", ".py", ".plugin")
ARCHIVE = (".ovyzip", ".zip")
STORED_FIELDS = ("id", "name", "description", "author", "version", "release", "platform", "sdk",
                 "requirements")


def plugin_metadata(source, filename):
    """Metadata of a single plugin file as stored in its installation."""
    return stored(read_source(source, filename))


def stored(values):
    metadata = {key: values[key] for key in STORED_FIELDS}
    metadata["requirements"] = normalize_all(metadata["requirements"])
    for key in ("name_i18n", "description_i18n"):
        if values.get(key):
            metadata[key] = dict(values[key])
    return metadata


# Plugins installed before installations existed keep their old metadata
# rules until they are updated from a file.
LEGACY_ID = re.compile(r"[a-z][a-z0-9_.-]{0,63}\Z")
LEGACY_METADATA = {
    "__id__": "id", "__name__": "name", "__version__": "version",
    "__author__": "author", "__description__": "description",
    "__platform__": "platform", "__desktop_sdk__": "sdk",
    "__requirements__": "requirements",
}


def legacy_metadata(source, filename):
    if len(source) > MAX_SOURCE:
        raise ValueError(tr("Plugin file exceeds 1 MiB.", "Файл плагина больше 1 МиБ."))
    values = {}
    for node in ast.parse(source, filename=filename).body:
        if isinstance(node, ast.Assign):
            targets = node.targets
        elif isinstance(node, ast.AnnAssign) and node.value is not None:
            targets = [node.target]
        else:
            continue
        for target in targets:
            if isinstance(target, ast.Name) and target.id in LEGACY_METADATA:
                key = LEGACY_METADATA[target.id]
                if key in values:
                    raise ValueError(tr(
                        f"Metadata {target.id} is declared twice.",
                        f"Метаданные {target.id} указаны дважды.",
                    ))
                values[key] = ast.literal_eval(node.value)
    for key in ("id", "name", "version", "author", "description"):
        if not isinstance(values.get(key), str) or not values[key].strip():
            raise ValueError(tr(
                f"Specify a non-empty string field {key} in metadata.",
                f"Укажите строковое поле {key} в метаданных.",
            ))
    if not LEGACY_ID.fullmatch(values["id"]):
        raise ValueError(tr("Invalid plugin ID.", "Недопустимый ID плагина."))
    if values.get("platform") != "desktop":
        raise ValueError(tr(
            'Specify __platform__ = "desktop". Android plugins require porting.',
            'Укажите __platform__ = "desktop". Android-плагины требуют переноса.',
        ))
    if type(values.get("sdk")) is not int or not 1 <= values["sdk"] <= SDK_VERSION:
        raise ValueError(tr(
            f"Supported Desktop SDK versions: 1 to {SDK_VERSION}.",
            f"Поддерживаются версии Desktop SDK от 1 до {SDK_VERSION}.",
        ))
    if "requirements" in values:
        values["requirements"] = normalize_all(values["requirements"])
    return values


def read_package(payload, filename):
    """(metadata, package type) of a package without running it."""
    suffix = PurePosixPath(filename).suffix.lower()
    if suffix in SINGLE:
        return plugin_metadata(payload, filename), "ovyplugin"
    if suffix in ARCHIVE:
        values, _ = read_zip(payload)
        return stored(values), "ovyzip"
    raise ValueError(tr("Select a .ovyplugin or .ovyzip file.", "Выберите файл .ovyplugin или .ovyzip."))


def unpack_package(payload, kind, target):
    """Writes a checked package into its version directory; returns the
    entry point."""
    if kind == "ovyplugin":
        (target / "plugin.py").write_bytes(payload)
        return "plugin.py"
    _, names = read_zip(payload)
    with zipfile.ZipFile(io.BytesIO(payload)) as archive:
        entry = json.loads(archive.read("plugin.json"))["entry"]
        for name in names:
            destination = target.joinpath(*archive_path(name).parts)
            destination.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(name) as reader, destination.open("xb") as writer:
                shutil.copyfileobj(reader, writer)
    return entry


MAX_PLUGIN_ERROR = 500
MAX_SETTINGS = 256
SETTING_KINDS = {"header": {"text": str}, "button": {"key": str, "text": str, "action_id": str},
                 "link": {"key": str, "text": str, "action_id": str, "description": str},
                 "page": {"key": str, "text": str, "fields": list}}
_EDITABLE_FIELDS = {
    "switch": bool, "input": str, "selector": int,
    "auto_switch": bool, "saved_input": str, "popup_selector": str, "multi_selector": list,
}
SETTING_KINDS.update({kind: {"key": str, "text": str, "value": value_type, "default": value_type}
                      for kind, value_type in _EDITABLE_FIELDS.items()})
for _kind in ("auto_switch", "saved_input", "popup_selector", "multi_selector"):
    SETTING_KINDS[_kind].update(visible_when=list, enabled_when=list)
SETTING_KINDS["selector"]["items"] = list
SETTING_KINDS["input"]["save_on"] = str
SETTING_KINDS["saved_input"].update(masked=bool, save_on=str)
_SELECTION_FIELDS = ("popup_selector", "multi_selector")
for _kind in _SELECTION_FIELDS:
    SETTING_KINDS[_kind].update(options=list, dynamic=bool)


def _settings_rows(fields):
    for field in fields:
        yield field
        if field["kind"] == "page":
            yield from _settings_rows(field["fields"])


def _valid_option_ids(values):
    return (type(values) is list and len(values) <= MAX_SETTINGS
            and all(type(value) is str and 0 < len(value) <= 128 for value in values)
            and len(set(values)) == len(values))


def _valid_options(options):
    return (type(options) is list and len(options) <= MAX_SETTINGS
            and all(type(option) is list and len(option) == 2
                    and all(type(text) is str and text.strip() for text in option)
                    and len(option[0]) <= 128 for option in options)
            and len({option[0] for option in options}) == len(options))


def checked_settings(fields, depth=0):
    """The description of settings as the host returned it. The client draws
    it, so its shape is checked here and not trusted to the plugin side."""
    if not isinstance(fields, list) or len(fields) > MAX_SETTINGS or depth > 8:
        raise ValueError(tr("Invalid settings description.", "Некорректное описание настроек."))
    for field in fields:
        expected = SETTING_KINDS.get(field.get("kind")) if isinstance(field, dict) else None
        if expected is None or field.keys() != {"kind", *expected} or any(
                type(field[key]) is not kind for key, kind in expected.items()):
            raise ValueError(tr("Invalid setting definition.", "Некорректное описание настройки."))
        if field["kind"] == "selector" and (
                not field["items"] or not all(isinstance(text, str) for text in field["items"])
                or any(not 0 <= field[name] < len(field["items"]) for name in ("value", "default"))):
            raise ValueError(tr("Invalid selector definition.", "Некорректное описание списка."))
        if field["kind"] == "link" and not field["text"].strip():
            raise ValueError(tr("Settings link requires a non-empty title.", "Ссылка на настройки требует непустое название."))
        if field["kind"] in ("input", "saved_input") and field["save_on"] not in ("button", "blur"):
            raise ValueError(tr("Use 'button' or 'blur' for save_on.", "Укажите 'button' или 'blur' в save_on."))
        if field["kind"] == "page":
            checked_settings(field["fields"], depth + 1)
        if field["kind"] in _EDITABLE_FIELDS:
            if len(json.dumps(field["default"], ensure_ascii=False)) > 65536:
                raise ValueError(tr("Default value is too large.", "Значение по умолчанию слишком большое."))
            for name in ("visible_when", "enabled_when"):
                condition = field.get(name)
                if condition and (len(condition) != 2 or type(condition[0]) is not str
                                  or type(condition[1]) not in (bool, str)):
                    raise ValueError(tr("Invalid field condition.", "Некорректное условие поля."))
        if field["kind"] == "multi_selector" and any(
                not _valid_option_ids(field[name]) for name in ("value", "default")):
            raise ValueError(tr("Invalid selected options.", "Некорректные выбранные варианты."))
        if field["kind"] in _SELECTION_FIELDS:
            options = field["options"]
            if not _valid_options(options) or (not options and not field["dynamic"]):
                raise ValueError(tr("Invalid choice options.", "Некорректные варианты выбора."))
    if depth == 0:
        rows = list(_settings_rows(fields))
        keys = [field["key"] for field in rows if "key" in field]
        values = {field["key"]: field["value"] for field in rows if field["kind"] in _EDITABLE_FIELDS}
        if len(rows) > MAX_SETTINGS or len(set(keys)) != len(keys) or any(
                not 0 < len(key) <= 128 for key in keys):
            raise ValueError(tr("Invalid settings description.", "Некорректное описание настроек."))
        if any(dependency not in values or type(values[dependency]) is not type(expected)
               or dependency == field["key"]
               for field in rows if field["kind"] in _EDITABLE_FIELDS
               for name in ("visible_when", "enabled_when") if field.get(name)
               for dependency, expected in (field[name],)):
            raise ValueError(tr("Invalid field dependency.", "Некорректная зависимость поля."))
    return fields


MAX_UI_IMAGE_BYTES = 16 * 1024 * 1024
MAX_UI_NODES = 2048


def _load_ui_image(raw_path, roots):
    if not isinstance(raw_path, str) or not raw_path or "\x00" in raw_path:
        raise ValueError(tr("Invalid image path.", "Некорректный путь изображения."))
    if raw_path.startswith(("\\\\", "//", "\\?")):
        raise ValueError(tr("Network image paths are forbidden.", "Сетевые пути изображений запрещены."))
    path = Path(raw_path).resolve(strict=True)
    if str(path).startswith(("\\\\", "//")) or not any(path.is_relative_to(root) for root in roots):
        raise ValueError(tr(
            "Use images from the plugin package or its data directory.",
            "Используйте изображения из пакета или каталога данных плагина.",
        ))
    flags = (os.O_RDONLY | getattr(os, "O_NONBLOCK", 0)
             | getattr(os, "O_BINARY", 0) | getattr(os, "O_NOFOLLOW", 0))
    descriptor = os.open(path, flags)
    try:
        if not stat.S_ISREG(os.fstat(descriptor).st_mode):
            raise ValueError(tr("Image must be a regular plugin file.", "Изображение должно быть обычным файлом плагина."))
        if sys.platform.startswith("linux"):
            actual = Path(os.readlink(f"/proc/self/fd/{descriptor}"))
            if not any(actual.is_relative_to(root) for root in roots):
                raise ValueError(tr("Image must be a regular plugin file.", "Изображение должно быть обычным файлом плагина."))
        with os.fdopen(descriptor, "rb") as source:
            descriptor = None
            payload = source.read(MAX_UI_IMAGE_BYTES + 1)
    finally:
        if descriptor is not None:
            os.close(descriptor)
    if not payload or len(payload) > MAX_UI_IMAGE_BYTES:
        raise ValueError(tr(
            "Image is empty or exceeds the allowed size (16 MiB).",
            "Изображение пустое или превышает допустимый размер (16 МиБ).",
        ))
    return base64.b64encode(payload).decode("ascii")


def _embed_ui_images(tree, roots):
    if not isinstance(tree, dict):
        return tree
    cloned = copy.deepcopy(tree)
    stack = [cloned]
    visited = 0
    while stack:
        node = stack.pop()
        visited += 1
        if visited > MAX_UI_NODES:
            raise ValueError(tr("UI tree is too large.", "Слишком большое дерево интерфейса."))
        if not isinstance(node, dict):
            continue
        if node.get("type") == "image":
            if "path" not in node:
                raise ValueError(tr("ui.Image requires a path to a plugin file.", "Для ui.Image требуется путь к файлу плагина."))
            node["data"] = _load_ui_image(node["path"], roots)
            node.pop("path", None)
        children = node.get("children")
        if isinstance(children, list):
            stack.extend(children)
    return cloned


class Manager:
    MARKER_CLEAR_DELAY = 10.0

    def __init__(self, root, disabled=False, registry=None, host=ProcessHost, defer_start=False):
        self.root = Path(root).resolve()
        self.root.mkdir(parents=True, exist_ok=True)
        self.packages = self.root / "packages"
        self.packages.mkdir(exist_ok=True)
        self.state = self.root / "state.json"
        self.marker = self.root / "running"
        self.startup_crash_marker = self.root / "startup_crash"
        self.crash_streak_marker = self.root / "crash_streak"
        self.disabled = disabled
        self.auto_safe_mode = True
        self.recovery = False
        self.restart_required = False
        self.owner = threading.get_ident()
        self._state_lock = threading.RLock()
        self._marker_timer = None
        self._settings_option_requests = {}
        self._loaded = {}  # installation_id -> module namespace in the host.
        self.errors = {}
        self.loading = None  # The installation whose on_plugin_load runs.
        self.hook_mask = 0
        self.bridge = False
        self.sender = None
        self.closing = False
        self.reported = {}  # installation_id -> the error text its plugin wrote.
        self.commands = Engine()
        self.distribution_state = {}
        self.pending_updates = {}
        self.proxy_routes = {}
        self.language = get_language()
        self.base_language = get_base_language()
        self._startup_pending = True
        self.logger = logging.Logger("ovygram")
        self.log_handler = RotatingFileHandler(
            self.root / "plugins.log", maxBytes=1024 * 1024, backupCount=2,
            encoding="utf-8",
        )
        self.log_handler.setFormatter(logging.Formatter("%(asctime)s %(levelname)s %(message)s"))
        self.logger.addHandler(self.log_handler)
        # The SDK lies in python/sdk, next to the bundled interpreter and pip.
        self.python_dir = Path(__file__).resolve().parent.parent
        self.host = host(self)
        self.helpers = Helpers(self)
        self.dependencies = Dependencies(self.root, self.python_dir, activate=self.dependencies_path)
        self.records = self.read_state()
        if self.auto_safe_mode:
            self.recovery = self.marker.exists() or self.startup_crash_marker.exists()
        else:
            self.recovery = self.startup_crash_marker.exists()
            try:
                self.marker.unlink(missing_ok=True)
            except OSError:
                pass
        self.distribution = Distribution(self, registry)
        self.recover_updates()
        if not defer_start:
            self._start_enabled()

    def _cancel_marker_timer(self):
        with self._state_lock:
            timer, self._marker_timer = self._marker_timer, None
        if timer is not None:
            timer.cancel()

    def _schedule_marker_clear(self):
        with self._state_lock:
            previous, self._marker_timer = self._marker_timer, None
            if previous is not None:
                previous.cancel()
            if (self.recovery or self.disabled or self.closing
                    or self.loading is not None or not self._loaded):
                return
            timer = threading.Timer(self.MARKER_CLEAR_DELAY, self._clear_marker_if_stable)
            timer.daemon = True
            self._marker_timer = timer
            timer.start()

    def _clear_marker_if_stable(self):
        with self._state_lock:
            if (self.recovery or self.disabled or self.closing
                    or self.loading is not None or not self._loaded):
                return
            self._marker_timer = None
            try:
                self.marker.unlink(missing_ok=True)
            except OSError as error:
                self.logger.warning("Не удалось снять маркер запуска плагинов: %s", error)

    def _start_enabled(self):
        if not self._startup_pending:
            return
        self._startup_pending = False
        if not (self.disabled or self.recovery):
            self.load_enabled()

    def load_enabled(self):
        for installation_id, record in tuple(self.records.items()):
            # A plugin that takes the host down stops the rest, as a crash
            # of the client used to.
            if record["enabled"] and not self.recovery:
                self.load(installation_id)

    def set_client_ready(self, ready):
        """The native host connects its UI dispatcher before any on_plugin_load.

        Standalone SDK/test users retain immediate startup by default. Embedded
        startup is deferred, and reconnecting a client never loads plugins twice.
        """
        self.check_thread()
        self.bridge = bool(ready)
        self.forward("bridge_ready" if ready else "bridge_lost", None)
        if ready:
            self._start_enabled()

    # The host and what it reports. Events arrive on its reader thread.

    @property
    def loaded(self):
        executor = getattr(self.host, "executor", None)
        return executor.loaded if executor is not None else self._loaded

    @property
    def runtime(self):
        """The runtime of the in-process host, for tests and tools."""
        return self.host.executor.runtime

    def forward(self, action, default, **params):
        """An action of the executor, or default while no plugin runs."""
        if not self.host.running:
            return default
        return self.host.call(action, **params)

    def dependencies_path(self, directory, replace=None):
        self.forward("dependencies_path", None, directory=str(directory),
                     replace=str(replace) if replace else None)

    def running(self, installation_id):
        """Whether the host may speak for the installation: only for a plugin
        that runs in it, not for every installed one."""
        with self._state_lock:
            return isinstance(installation_id, str) and (
                installation_id in self._loaded or installation_id == self.loading)

    def host_submit(self, command):
        installation_id = command.get("installation_id") if isinstance(command, dict) else None
        if not self.running(installation_id):
            return
        method = command.get("method")
        if method in ("telemetry.host_started", "telemetry.host_failed"):
            return
        if method == "ui.show":
            with self._state_lock:
                record = self.records.get(installation_id)
                current = dict(record["current"]) if record is not None else None
            if current is None:
                return
            try:
                roots = (self.directory(current).resolve(),
                         (self.root / "data" / installation_id).resolve())
                command = {**command, "tree": _embed_ui_images(command.get("tree"), roots)}
            except (OSError, ValueError) as error:
                self.host_error(installation_id, str(error))
                return
        elif method == "ui.update":
            props = command.get("props")
            if isinstance(props, dict) and ("path" in props or "data" in props):
                self.host_error(installation_id, tr(
                    "Changing an image source is not supported.",
                    "Изменение источника изображения не поддерживается.",
                ))
                return
        if self.sender is not None:
            self.sender(command)
            return
        try:
            import _ovygram_native
            _ovygram_native.submit(json.dumps(command, ensure_ascii=False))
        except (ImportError, RuntimeError) as error:
            self.logger.warning("Plugin command was not delivered: %s", error)


    def host_error(self, installation_id, message):
        if self.running(installation_id):
            self.plugin_error(installation_id, message)

    def plugin_error(self, installation_id, message):
        """An error text written by the plugin side: one bounded paragraph,
        which the manager shows as a message of the plugin."""
        text = " ".join(message.split())[:MAX_PLUGIN_ERROR] or tr("Plugin error.", "Ошибка плагина.")
        with self._state_lock:
            self.errors[installation_id] = self.reported[installation_id] = text

    def host_set_setting(self, installation_id, key, value, account_id=None):
        if not self.running(installation_id):
            raise ValueError(tr("Plugin is not running.", "Плагин не запущен."))
        self.store_setting(installation_id, key, value, account_id)

    def host_import_settings(self, installation_id, snapshot):
        if not self.running(installation_id):
            raise ValueError(tr("Plugin is not running.", "Плагин не запущен."))
        if not isinstance(snapshot, dict) or snapshot.keys() != {"settings", "account_settings"}:
            raise ValueError(tr("Invalid settings snapshot.", "Некорректная копия настроек."))
        data = json.dumps(snapshot, ensure_ascii=False, allow_nan=False)
        if len(data.encode("utf-8")) > 4 * 1024 * 1024:
            raise ValueError(tr("Settings snapshot is too large.", "Слишком большая копия настроек."))
        snapshot = json.loads(data)
        accounts = snapshot["account_settings"]
        if not isinstance(accounts, dict):
            raise ValueError(tr("Invalid account settings.", "Некорректные настройки аккаунтов."))
        for account in accounts:
            self.account_key(account)
        for settings in (snapshot["settings"], *accounts.values()):
            if not isinstance(settings, dict):
                raise ValueError(tr("Invalid settings map.", "Некорректный словарь настроек."))
            for key, value in settings.items():
                self.validate_setting(key, value)
        record = self.records[installation_id]
        self.change_record(installation_id, {**record, **snapshot})
        for key in tuple(self._settings_option_requests):
            if key[0] == installation_id:
                self._settings_option_requests.pop(key)
        return snapshot

    def host_commands(self, installation_id, commands):
        """The commands a plugin declares for the message field."""
        with self._state_lock:
            if not self.running(installation_id):
                return
            record = self.records.get(installation_id)
            if record is None:
                return
            plugin_id = record["plugin_id"]
        try:
            self.commands.set(installation_id, plugin_id, commands)
        except ValueError as error:
            with self._state_lock:
                self.errors[installation_id] = str(error)
            self.logger.error("%s: %s", self.label(installation_id), error)

    def host_suggestions(self, token, items):
        if self.commands.suggestions(token, items):
            # The answer came after the view was returned: let the client ask again.
            self.notify({"id": uuid.uuid4().hex, "method": "commands.refresh"})

    def notify(self, command):
        """A command of the manager itself for the client."""
        if self.sender is not None:
            self.sender(command)
            return
        try:
            import _ovygram_native
            _ovygram_native.submit(json.dumps(command, ensure_ascii=False))
        except (ImportError, RuntimeError):
            pass

    def commands_view(self, view):
        """Asks the plugin for the suggestions a view lacks."""
        request = view.pop("request", None)
        if request is not None:
            try:
                self.forward("command_suggest", None, **request)
            except (HostError, HookCancelled) as error:
                self.logger.error("%s: %s", self.label(request["installation_id"]), error)
        return view

    def commands_input(self, text, cursor, context):
        return self.commands_view(self.commands.input(text, cursor, context))

    def commands_key(self, key):
        """Up, Down, Tab and Esc in the field while the list is shown."""
        result = {}
        if key in ("up", "down"):
            view = self.commands.move(-1 if key == "up" else 1)
        elif key == "escape":
            view = self.commands.dismiss()
        else:
            view = self.commands_complete(result, None)
        return {**result, "view": self.commands_view(view)}

    def commands_pick(self, index):
        result = {}
        view = self.commands_complete(result, index)
        return {**result, "view": self.commands_view(view)}

    def commands_complete(self, result, index):
        completed = self.commands.complete(index)
        if completed is None:
            return self.commands.view()
        result["text"], result["cursor"] = completed
        return self.commands.input(result["text"], result["cursor"], self.commands.context)

    def commands_submit(self, text, context):
        """Whether the text is a plugin command. A handled one must not be
        sent, also when it fails."""
        command = self.commands.submit(text, context.get("kind", ""))
        if command is None:
            completed = self.commands.finish_name(text)
            if completed is None:
                return {"handled": False, "error": ""}
            view = self.commands.input(completed[0], completed[1], self.commands.context)
            return {"handled": True, "error": "", "text": completed[0], "cursor": completed[1],
                    "view": self.commands_view(view)}
        if "error" in command:
            return {"handled": True, "error": command["error"]}
        try:
            self.host.call("command", context=context, **command)
        except (HostError, HookCancelled) as error:
            return {"handled": True, "error": str(error) or tr("Command failed.", "Команда не выполнена.")}
        return {"handled": True, "error": ""}

    def host_started(self):
        if self.sender is None:
            self.notify({"id": uuid.uuid4().hex, "method": "telemetry.host_started"})

    def host_failed(self):
        if self.sender is None:
            self.notify({"id": uuid.uuid4().hex, "method": "telemetry.host_failed"})

    def host_exited(self, reason, *, os_shutdown=False):
        """The host process died or was stopped; on the main thread."""
        self._cancel_marker_timer()
        shutting_down = bool(os_shutdown or is_windows_shutting_down())
        with self._state_lock:
            affected = set(self._loaded)
            if self.loading is not None:
                affected.add(self.loading)
            for installation_id in sorted(affected):
                self.errors[installation_id] = reason
            self._loaded.clear()
            if not self.closing and not shutting_down and self.auto_safe_mode:
                self.recovery = True
                try:
                    self.marker.write_text(",".join(sorted(affected)) or "recovery", encoding="utf-8")
                except OSError as error:
                    self.logger.warning("Failed to write plugin recovery marker: %s", error)
        for installation_id in sorted(affected):
            self.notify({"id": uuid.uuid4().hex, "method": "ui.close_plugin",
                         "installation_id": installation_id})
        for owner in list(self.helpers.children):
            self.helpers.stop(owner)
        self.commands.clear()
        self.hook_mask = 0
        if not self.closing and not shutting_down:
            self.logger.error("%s", reason)
            self.host_failed()

    def read_state(self):
        state = json.loads(self.state.read_text(encoding="utf-8")) if self.state.exists() else {
            "version": STATE_VERSION, "installations": {}}
        if isinstance(state, dict) and "version" not in state:
            state = self.migrate(state)
        records = state.get("installations") if isinstance(state, dict) else None
        if not isinstance(state, dict) or state.get("version") != STATE_VERSION or not isinstance(records, dict) or any(
            not INSTALLATION_ID.fullmatch(installation_id) or not isinstance(record, dict)
            or not {"plugin_id", "current", "previous", "enabled", "settings"} <= record.keys()
            for installation_id, record in records.items()
        ):
            raise ValueError(tr("Plugin state file is corrupted.", "Повреждён файл состояния плагинов."))
        self.distribution_state = state.get("distribution", {})
        self.pending_updates = state.get("pending_updates", {})
        auto_safe = state.get("auto_safe_mode", True)
        self.auto_safe_mode = bool(auto_safe) if isinstance(auto_safe, bool) else True
        routes = state.get("proxy_routes", {})
        if isinstance(routes, dict):
            self.proxy_routes = {route: owner for route, owner in routes.items()
                                 if route in PROXY_ROUTES and isinstance(owner, str) and owner in records}
        if not isinstance(self.pending_updates, dict) or any(
                identity not in records or not isinstance(previous, dict)
                or not {"plugin_id", "current", "previous", "enabled", "settings"} <= previous.keys()
                or previous["plugin_id"] != records[identity]["plugin_id"]
                for identity, previous in self.pending_updates.items()):
            raise ValueError(tr("Plugin update journal is corrupted.", "Повреждён журнал обновлений плагинов."))
        return records

    def recover_updates(self):
        """Before any plugin executes, restore operations lacking a commit.

        The old code/settings snapshot is durable before code is replaced.
        The existing crash marker still requires the normal recovery consent.
        """
        for identity, previous in tuple(self.pending_updates.items()):
            interrupted = self.records[identity]
            self.change_record(identity, copy.deepcopy(previous))
            self.finish_update(identity)
            keep = {version["directory"] for version in (previous["current"], previous["previous"]) if version}
            for version in (interrupted["current"], interrupted["previous"]):
                if version and version["directory"] not in keep:
                    try:
                        self.discard(version)
                    except OSError as error:
                        self.logger.warning("Failed to remove interrupted update: %s", error)
            self.logger.warning("Restored previous version after interrupted update: %s", identity)

    def finish_update(self, identity):
        previous = self.pending_updates.pop(identity)
        try:
            self.save()
        except BaseException:
            self.pending_updates[identity] = previous
            raise

    def migrate(self, records):
        """State of the first format, keyed by plugin_id: every plugin
        becomes an installation, its data directory moves along."""
        if any(not isinstance(record, dict) or not LEGACY_ID.fullmatch(plugin_id)
               for plugin_id, record in records.items()):
            raise ValueError(tr("Plugin state file is corrupted.", "Повреждён файл состояния плагинов."))
        installations = {}
        for plugin_id, record in records.items():
            installation_id = uuid.uuid4().hex
            for key in ("current", "previous"):
                if record.get(key):
                    record[key]["format"] = "legacy"
            installations[installation_id] = {**record, "plugin_id": plugin_id}
            data = self.root / "data" / plugin_id
            if data.is_dir():
                data.rename(self.root / "data" / installation_id)
        state = {"version": STATE_VERSION, "installations": installations}
        self.records = installations
        self.save()
        return state

    def label(self, installation_id):
        with self._state_lock:
            record = self.records.get(installation_id)
        return f"{record['plugin_id']}[{installation_id[:8]}]" if record else installation_id

    def check_thread(self):
        if threading.get_ident() != self.owner:
            raise RuntimeError(tr(
                "Plugin settings are only accessible on the main thread.",
                "Настройки плагина доступны только в главном потоке.",
            ))

    def save(self):
        text = json.dumps({"version": STATE_VERSION, "installations": self.records,
                           "distribution": self.distribution_state, "pending_updates": self.pending_updates,
                           "proxy_routes": self.proxy_routes, "auto_safe_mode": self.auto_safe_mode},
                          ensure_ascii=False, allow_nan=False, indent=2)
        temporary = self.state.with_suffix(".tmp")
        with temporary.open("w", encoding="utf-8") as stream:
            stream.write(text)
            stream.flush()
            os.fsync(stream.fileno())
        temporary.replace(self.state)

    def save_proxy_routes(self, routes):
        """Only the native proxy picker may record a user's route selection."""
        if not isinstance(routes, dict) or any(route not in PROXY_ROUTES or
                not isinstance(owner, str) or owner not in self.records for route, owner in routes.items()):
            raise ValueError(tr("Invalid proxy assignments.", "Недопустимые назначения прокси."))
        if routes == self.proxy_routes:
            return True
        previous, self.proxy_routes = self.proxy_routes, dict(routes)
        try:
            self.save()
        except BaseException:
            self.proxy_routes = previous
            raise
        return True

    def directory(self, version):
        token = version["directory"]
        if not VERSION_DIR.fullmatch(token):
            raise ValueError(tr("Invalid plugin version directory.", "Недопустимый каталог версии плагина."))
        path = self.packages / token
        if path.resolve() != self.root / "packages" / token:
            raise ValueError(tr(
                "Version directory escapes the plugins profile.",
                "Каталог версии выходит за пределы профиля плагинов.",
            ))
        return path

    def discard(self, version):
        if version:
            path = self.directory(version)
            if path.exists():
                shutil.rmtree(path)
            share = self.share_directory(version)
            if share.exists():
                shutil.rmtree(share)

    def share_directory(self, version):
        token = self.directory(version).name
        path = self.root / "share" / token
        if path.resolve() != path:
            raise ValueError(tr(
                "Share directory escapes the plugins profile.",
                "Каталог отправки выходит за пределы профиля плагинов.",
            ))
        return path

    def original(self, version):
        """The installed package file exactly as it was imported."""
        name = version.get("share_file")
        record_id = version.get("metadata", {}).get("id", "")
        allowed = {f"{record_id}.{version.get('package_type')}",
                   *(f"plugin-{record_id}{suffix}" for suffix in (".py", ".plugin", ".zip"))}
        if name is None or name not in allowed:
            raise ValueError(tr("Invalid plugin file name.", "Недопустимое имя файла плагина."))
        target = self.share_directory(version) / name
        if target.resolve() != target or not target.is_file():
            raise ValueError(tr(
                "Original plugin package is missing. Update the plugin from a file.",
                "Исходный пакет плагина отсутствует. Обнови плагин из файла.",
            ))
        return target

    def share_file(self, installation_id):
        version = self.records[installation_id]["current"]
        if version.get("share_file") is None:
            share = self.share_directory(version)
            package = self.directory(version)
            plugin_id = self.records[installation_id]["plugin_id"]
            if version["entry"] != "plugin.py" or (package / "plugin.json").exists():
                raise ValueError(tr(
                    "Update the ZIP plugin from its original archive in order to share it.",
                    "Обнови ZIP-плагин из исходного архива, чтобы отправить его.",
                ))
            source = package / "plugin.py"
            if source.resolve() != source or source.stat().st_size > MAX_SOURCE:
                raise ValueError(tr("Invalid plugin file.", "Недопустимый файл плагина."))
            share.mkdir(parents=True, exist_ok=True)
            target = share / f"plugin-{plugin_id}.plugin"
            if target.resolve() != target:
                raise ValueError(tr("Invalid plugin share path.", "Недопустимый путь отправки плагина."))
            shutil.copyfile(source, target)
            return str(target)
        return str(self.original(version))

    def check_integrity(self, version):
        """The installed files are still the package that was checked: a
        local replacement must not keep its trust status (spec §3.3)."""
        if "sha256" not in version:
            return  # Installed before hashes were kept.
        payload = self.original(version).read_bytes()
        if hashlib.sha256(payload).hexdigest() != version["sha256"]:
            raise ValueError(tr(
                "Plugin file was modified after installation. Install it again.",
                "Файл плагина изменён после установки. Установите его заново.",
            ))
        directory = self.directory(version)
        if version["package_type"] == "ovyplugin":
            expected = {"plugin.py": payload}
        else:
            with zipfile.ZipFile(io.BytesIO(payload)) as archive:
                expected = {name: archive.read(name) for name in read_zip(payload)[1]}
        for name, data in expected.items():
            path = directory.joinpath(*PurePosixPath(name).parts)
            if path.resolve() != path or not path.is_file() or path.read_bytes() != data:
                raise ValueError(tr(
                    f"Plugin file {name} was modified after installation. Install it again.",
                    f"Файл {name} плагина изменён после установки. Установите его заново.",
                ))
        for path in directory.rglob("*"):
            if path.is_symlink() or (
                    path.is_file() and path.relative_to(directory).as_posix() not in expected):
                raise ValueError(tr(
                    "An unexpected file appeared in the plugin directory.",
                    "В каталоге плагина появился посторонний файл.",
                ))
        return expected.get(version["entry"])

    def report_error(self, installation_id, message):
        with self._state_lock:
            self.errors[installation_id] = message
        self.logger.exception("%s: %s", self.label(installation_id), message)

    def load(self, installation_id):
        record = self.records[installation_id]
        version = record["current"]
        namespace = "_ovygram_" + version["directory"]
        self._cancel_marker_timer()
        if self.auto_safe_mode:
            self.marker.write_text(installation_id, encoding="utf-8")
        succeeded = False
        try:
            if version.get("blocked") or self.distribution.registry.cached(version)["status"] == "blocked":
                raise ValueError(tr(
                    "Dangerous plugin / malware: launch blocked.",
                    "Опасный плагин / вирус: запуск запрещён.",
                ))
            requirements = version["metadata"].get("requirements", [])
            if not self.dependencies.satisfied(requirements):
                if self.dependencies.waiting_for_restart(requirements):
                    raise RuntimeError(tr(
                        "Dependencies installed. Restart the client.",
                        "Зависимости установлены. Перезапустите клиент.",
                    ))
                raise RuntimeError(tr(
                    "Dependencies are not installed. Disable and re-enable the plugin.",
                    "Зависимости не установлены. Выключите и снова включите плагин.",
                ))
            checked_source = self.check_integrity(version)
            directory = self.directory(version)
            entry = version["entry"]
            if len(archive_path(entry).parts) != 1:
                raise ValueError(tr("Invalid entry point.", "Недопустимая точка входа."))
            path = directory / entry
            if path.resolve().parent != directory:
                raise ValueError(tr(
                    "Entry point escapes the plugin directory.",
                    "Точка входа выходит за пределы каталога плагина.",
                ))
            if checked_source is None:
                with path.open("rb") as stream:
                    source = stream.read(MAX_SOURCE + 1)
            else:
                source = checked_source
            reader = legacy_metadata if version.get("format") == "legacy" else plugin_metadata
            if reader(source, str(path)) != version["metadata"]:
                raise ValueError(tr(
                    "Metadata has changed. Import the new version from a file.",
                    "Метаданные изменились. Импортируйте новую версию из файла.",
                ))
            data = self.root / "data" / installation_id
            # The host runs exactly the bytes checked above, not the file.
            with self._state_lock:
                self.loading = installation_id
            self.host.call(
                "load", installation_id=installation_id, plugin_id=record["plugin_id"],
                namespace=namespace, directory=str(directory), entry=entry,
                source=base64.b64encode(source).decode("ascii"), name=version["metadata"]["name"],
                data_directory=str(data), settings=record["settings"],
                account_settings=record.get("account_settings", {}))
            with self._state_lock:
                self._loaded[installation_id] = namespace
                self.errors.pop(installation_id, None)
            succeeded = True
            self.sdk_event("app_state_changed", {"state": "ready"}, installation_id=installation_id)
            self.sdk_event("plugin_state_changed", {"state": "loaded", "plugin_id": record["plugin_id"]})
            return True
        except BaseException as error:
            self.commands.remove(installation_id)
            message = str(error) or type(error).__name__
            if isinstance(error, PluginError):
                # The host has logged the traceback of the plugin.
                self.plugin_error(installation_id, message)
            elif isinstance(error, HostError):
                with self._state_lock:
                    self.errors[installation_id] = message
            else:
                self.report_error(installation_id, message)
            return False
        finally:
            with self._state_lock:
                self.loading = None
            if self.auto_safe_mode:
                if succeeded:
                    self._schedule_marker_clear()
                elif not (self.recovery or self.disabled or self.closing):
                    if self._loaded:
                        self._schedule_marker_clear()
                    else:
                        self.marker.unlink(missing_ok=True)

    def unload(self, installation_id):
        for key in tuple(self._settings_option_requests):
            if key[0] == installation_id:
                self._settings_option_requests.pop(key)
        with self._state_lock:
            loaded = installation_id in self._loaded
        if not loaded:
            return
        try:
            if self.host.running:
                # Raises when on_plugin_unload fails; the host has reported it.
                self.host.call("unload", installation_id=installation_id)
        finally:
            with self._state_lock:
                self._loaded.pop(installation_id, None)
                if (not self._loaded and self.loading is None
                        and not (self.recovery or self.disabled or self.closing)):
                    timer, self._marker_timer = self._marker_timer, None
                    if timer is not None:
                        timer.cancel()
                    try:
                        self.marker.unlink(missing_ok=True)
                    except OSError as error:
                        self.logger.warning("Failed to clear plugin start marker: %s", error)
            self.helpers.stop(installation_id)
            self.commands.remove(installation_id)
            self.sdk_event("plugin_state_changed", {"state": "unloaded",
                                                     "plugin_id": self.records[installation_id]["plugin_id"]})

    def change_record(self, installation_id, record):
        with self._state_lock:
            previous = self.records.get(installation_id)
            if record is None:
                del self.records[installation_id]
            else:
                self.records[installation_id] = record
        try:
            self.save()
        except BaseException:
            with self._state_lock:
                if previous is None:
                    self.records.pop(installation_id, None)
                else:
                    self.records[installation_id] = previous
            raise
        if previous and record and previous["enabled"] != record["enabled"]:
            state = "enabled" if record["enabled"] else "disabled"
            self.sdk_event("plugin_state_changed", {"state": state, "plugin_id": record["plugin_id"]})

    @staticmethod
    def read_file(path):
        source = Path(path)
        suffix = source.suffix.lower()
        if suffix not in SINGLE + ARCHIVE:
            raise ValueError(tr("Select a .ovyplugin or .ovyzip file.", "Выберите файл .ovyplugin или .ovyzip."))
        limit = MAX_PACKAGE if suffix in ARCHIVE else MAX_SOURCE
        with source.open("rb") as stream:
            payload = stream.read(limit + 1)
        if len(payload) > limit:
            raise ValueError(tr("Plugin file exceeds the allowed size.", "Файл плагина превышает допустимый размер."))
        return payload

    def installations_of(self, plugin_id):
        return [installation_id for installation_id, record in self.records.items()
                if record["plugin_id"] == plugin_id]

    def inspect(self, path):
        """What the install dialog shows about a file, without running it:
        metadata, the exact hash and the installations with the same ID."""
        payload = self.read_file(path)
        metadata, kind = read_package(payload, Path(path).name)
        return {
            "metadata": metadata, "package_type": kind,
            "sha256": hashlib.sha256(payload).hexdigest(),
            "installations": [self.describe(installation_id)
                              for installation_id in self.installations_of(metadata["id"])],
        }

    def install(self, path, installation_id="", separate=False):
        """Installs a file as a new installation, or updates installation_id
        keeping its ID, settings and data. A plugin_id that is already
        installed needs either installation_id or separate=True."""
        payload = self.read_file(path)
        metadata, kind = read_package(payload, Path(path).name)
        return self.install_bytes(payload, metadata, kind, installation_id, separate)

    def install_bytes(self, payload, metadata, kind, installation_id="", separate=False,
                      trust=None, allow_loss=False):
        # Callers supply already parsed bytes, never a path fetched a second time.
        registry = self.distribution.registry
        trust = trust or {"status": "verification_unavailable"}
        if trust["status"] == "blocked":
            raise ValueError(tr(
                "Dangerous plugin / malware: installation blocked.",
                "Опасный плагин / вирус: установка запрещена.",
            ))
        plugin_id = metadata["id"]
        existing = self.installations_of(plugin_id)
        if trust["status"] in TRUSTED and any(
                identity != installation_id and registry.cached(self.records[identity]["current"])["status"]
                in TRUSTED for identity in existing):
            raise ValueError(tr(
                "Two verified instances with the same ID are not allowed. Update the existing one.",
                "Два проверенных экземпляра с одинаковым ID запрещены. Обновите существующий.",
            ))
        previous = self.records.get(installation_id) if installation_id else None
        if previous and previous["current"].get("trust", {}).get("status") in TRUSTED \
                and trust["status"] not in TRUSTED and not allow_loss:
            raise ValueError(tr(
                "Explicit confirmation is required to replace a verified plugin with an unverified one.",
                "Требуется отдельное подтверждение потери проверки.",
            ))
        token = uuid.uuid4().hex
        version = {"directory": token}
        directory = self.directory(version)
        directory.mkdir()
        try:
            if installation_id:
                previous = self.records.get(installation_id)
                if previous is None:
                    raise ValueError(tr("Installed instance not found.", "Установленный экземпляр не найден."))
                if previous["plugin_id"] != plugin_id:
                    raise ValueError(tr(
                        "Update plugin ID does not match the installed plugin ID.",
                        "ID обновления отличается от ID установленного плагина.",
                    ))
            elif self.installations_of(plugin_id) and not separate:
                raise ValueError(tr(
                    "A plugin with this ID is already installed: update it or install separately.",
                    "Плагин с таким ID уже установлен: обновите его или установите отдельно.",
                ))
            else:
                previous = None
                installation_id = uuid.uuid4().hex
            share = self.share_directory(version)
            share.mkdir(parents=True)
            name = f"{plugin_id}.{kind}"
            (share / name).write_bytes(payload)
            entry = unpack_package(payload, kind, directory)
            version.update(metadata=metadata, entry=entry, share_file=name, package_type=kind,
                           sha256=hashlib.sha256(payload).hexdigest(), trust=trust,
                           blocked=False)
            if previous:
                self.unload(installation_id)
                previous = self.records[installation_id]
            self.change_record(installation_id, {
                "plugin_id": plugin_id,
                "current": version,
                "previous": previous["current"] if previous else None,
                "settings": previous["settings"] if previous else {},
                "account_settings": previous.get("account_settings", {}) if previous else {},
                "enabled": False,
            })
        except BaseException:
            self.discard(version)
            raise
        if previous:
            self.discard(previous["previous"])
        with self._state_lock:
            self.errors.pop(installation_id, None)
        return installation_id

    def _rollback_pending_update(self, installation_id, old):
        failed = self.records.get(installation_id)
        if installation_id in self._loaded:
            try:
                self.unload(installation_id)
            except Exception as unload_error:
                self.logger.warning("Failed to unload failed update %s: %s",
                                    installation_id, unload_error)
        self.change_record(installation_id, old)
        if failed is not None and failed["current"]["directory"] != old["current"]["directory"]:
            self.discard(failed["current"])
        if old["enabled"] and not (self.disabled or self.recovery or self.restart_required):
            self.load(installation_id)
        if installation_id in self.pending_updates:
            self.finish_update(installation_id)

    def _complete_pending_update(self, installation_id, old, *, restart_required=False):
        self.finish_update(installation_id)
        try:
            self.discard(old["previous"])
        except OSError as error:
            self.logger.warning("Failed to remove old backup: %s", error)
        self.distribution.offers.pop(installation_id, None)
        self.distribution_state["offers"] = copy.deepcopy(self.distribution.offers)
        self.save()
        plugin_id = self.records.get(installation_id, old)["plugin_id"]
        if restart_required:
            self.distribution.notices.append(
                tr("Plugin updated (restart required): ", "Плагин обновлён (нужен перезапуск): ") + plugin_id)
        else:
            self.distribution.notices.append(tr("Plugin updated: ", "Плагин обновлён: ") + plugin_id)

    def activate_update(self, installation_id, package):
        """Keep the last working code and restore its complete state if activation fails."""
        old = copy.deepcopy(self.records[installation_id])
        self.pending_updates[installation_id] = old
        try:
            self.save()
        except BaseException:
            self.pending_updates.pop(installation_id)
            raise
        # install_bytes normally discards the older backup. Retain it until the
        # new version has successfully loaded and its state has been saved.
        self.records[installation_id]["previous"] = None
        outcome = "updated"
        try:
            self.install_bytes(package["payload"], package["metadata"], package["package_type"],
                               installation_id, trust=package["trust"])
            if old["enabled"]:
                self.enable(installation_id)
                requirements = package["metadata"].get("requirements", [])
                installing_deps = self.dependencies.status()["installing"] == installation_id
                waiting_restart = self.dependencies.waiting_for_restart(requirements)
                if installing_deps:
                    return "installing_dependencies"
                if waiting_restart:
                    outcome = "restart_required"
                elif installation_id not in self._loaded:
                    raise RuntimeError(tr(
                        "Update failed to start. The previous version was kept.",
                        "Обновление не запущено. Сохранена предыдущая версия.",
                    ))
            self.finish_update(installation_id)
        except BaseException:
            self._rollback_pending_update(installation_id, old)
            raise
        try:
            self.discard(old["previous"])
        except OSError as error:
            self.logger.warning("Failed to remove old backup: %s", error)
        return outcome

    def enable(self, installation_id):
        if self.disabled or self.recovery or self.restart_required:
            raise RuntimeError(tr("Starting plugins is currently disabled.", "Запуск плагинов сейчас отключён."))
        if installation_id in self._loaded:
            return
        record = self.records[installation_id]
        if record["current"].get("blocked") or self.distribution.registry.cached(
                record["current"])["status"] == "blocked":
            raise ValueError(tr(
                "Dangerous plugin / malware: launch blocked.",
                "Опасный плагин / вирус: запуск запрещён.",
            ))
        requirements = record["current"]["metadata"].get("requirements", [])
        if not self.dependencies.satisfied(requirements):
            if self.dependencies.waiting_for_restart(requirements):
                self.change_record(installation_id, {**record, "enabled": True})
                with self._state_lock:
                    self.errors[installation_id] = tr(
                        "Dependencies installed. Restart the client.",
                        "Зависимости установлены. Перезапустите клиент.",
                    )
                return
            self.install_dependencies(installation_id)
            return
        self.change_record(installation_id, {**record, "enabled": True})
        if not self.load(installation_id):
            self.change_record(installation_id, {**record, "enabled": False})
            raise RuntimeError(self.errors[installation_id])

    def install_dependencies(self, installation_id):
        """Resolves the requirements of every enabled plugin and this one in
        the background; the plugin starts when they are ready."""
        record = self.records[installation_id]
        requirements = set(record["current"]["metadata"].get("requirements", []))
        for other, entry in self.records.items():
            if entry["enabled"] and other != installation_id:
                requirements.update(entry["current"]["metadata"].get("requirements", []))

        def done(error):
            current = self.records.get(installation_id)
            pending_old = copy.deepcopy(self.pending_updates.get(installation_id))
            if current is None or current["current"] is not record["current"]:
                return  # Removed or updated meanwhile.
            if error is not None:
                if pending_old is not None:
                    self._rollback_pending_update(installation_id, pending_old)
                    self.report_error(installation_id, error)
                    self.distribution.notices.append(tr(
                        "Update failed; the previous version was restored: ",
                        "Обновление не удалось; восстановлена предыдущая версия: ",
                    ) + str(error))
                    return
                self.change_record(installation_id, {**current, "enabled": False})
                self.report_error(installation_id, error)
            elif not current["enabled"]:
                if pending_old is not None:
                    self.finish_update(installation_id)
                return  # Disabled meanwhile: the libraries stay for later.
            elif self.dependencies.satisfied(record["current"]["metadata"]["requirements"]):
                with self._state_lock:
                    self.errors.pop(installation_id, None)
                if not (self.disabled or self.recovery or self.restart_required):
                    loaded = self.load(installation_id)
                    if pending_old is not None:
                        if not loaded:
                            load_error = self.errors.get(installation_id) or tr(
                                "Update failed to start. The previous version was kept.",
                                "Обновление не запущено. Сохранена предыдущая версия.",
                            )
                            self._rollback_pending_update(installation_id, pending_old)
                            self.report_error(installation_id, load_error)
                            self.distribution.notices.append(load_error)
                        else:
                            self._complete_pending_update(installation_id, pending_old)
                elif pending_old is not None:
                    self._complete_pending_update(installation_id, pending_old, restart_required=True)
            else:
                with self._state_lock:
                    self.errors[installation_id] = tr(
                        "Dependencies installed. Restart the client.",
                        "Зависимости установлены. Перезапустите клиент.",
                    )
                if pending_old is not None:
                    self._complete_pending_update(installation_id, pending_old, restart_required=True)

        self.dependencies.install(installation_id, sorted(requirements), done)
        with self._state_lock:
            self.errors.pop(installation_id, None)
        self.change_record(installation_id, {**record, "enabled": True})

    def disable(self, installation_id):
        record = self.records[installation_id]
        self.change_record(installation_id, {**record, "enabled": False})
        self.unload(installation_id)

    def rollback(self, installation_id):
        record = self.records[installation_id]
        if not record["previous"]:
            raise ValueError(tr("No previous version is available.", "Предыдущая версия отсутствует."))
        self.check_integrity(record["previous"])
        trust = self.distribution.registry.cached(record["previous"])
        if trust["status"] in ("blocked", "revoked") or record["previous"].get("blocked"):
            raise ValueError(tr(
                "The previous version is blocked or revoked.",
                "Предыдущая версия заблокирована или отозвана.",
            ))
        if trust["status"] in TRUSTED and any(
                identity != installation_id and self.distribution.registry.cached(
                    self.records[identity]["current"])["status"] in TRUSTED
                for identity in self.installations_of(record["plugin_id"])):
            raise ValueError(tr(
                "Two verified instances with the same ID are not allowed.",
                "Два проверенных экземпляра с одинаковым ID запрещены.",
            ))
        if record["current"].get("blocked") or self.distribution.registry.cached(
                record["current"])["status"] == "revoked":
            raise ValueError(tr(
                "Check for updates via the server first to roll back safely.",
                "Для безопасного отката сначала проверьте обновления через сервер.",
            ))
        self.disable(installation_id)
        record = self.records[installation_id]
        self.change_record(installation_id, {
            **record, "current": record["previous"], "previous": record["current"],
            "enabled": False,
        })
        with self._state_lock:
            self.errors.pop(installation_id, None)

    def remove(self, installation_id, keep_data=False):
        record = self.records[installation_id]
        if keep_data:
            saved = self.root / "retained" / installation_id
            saved.mkdir(parents=True, exist_ok=True)
            (saved / "settings.json").write_text(json.dumps({
                "plugin_id": record["plugin_id"], "settings": record["settings"],
                "account_settings": record.get("account_settings", {})}, ensure_ascii=False), encoding="utf-8")
        try:
            self.disable(installation_id)
        except Exception as error:
            self.logger.warning("Unload error while removing %s: %s", installation_id, error)
        if installation_id in self.distribution.offers:
            self.distribution.offers.pop(installation_id, None)
            self.distribution_state["offers"] = copy.deepcopy(self.distribution.offers)
        self.save_proxy_routes({route: owner for route, owner in self.proxy_routes.items()
                                if owner != installation_id})
        self.change_record(installation_id, None)
        self.discard(record["current"])
        self.discard(record["previous"])
        with self._state_lock:
            self.errors.pop(installation_id, None)
            self.reported.pop(installation_id, None)
        data = self.root / "data" / installation_id
        if not keep_data and not data.is_symlink() and data.is_dir() and data.resolve().parent == self.root / "data":
            shutil.rmtree(data)

    def resume(self):
        if self.disabled or self.restart_required:
            raise RuntimeError(tr(
                "Restart the client without --disable-plugins.",
                "Перезапустите клиент без режима отключения плагинов.",
            ))
        if not self.recovery:
            return
        self.recovery = False
        try:
            self.startup_crash_marker.unlink(missing_ok=True)
            self.crash_streak_marker.unlink(missing_ok=True)
        except OSError as error:
            self.logger.warning("Failed to clear startup crash marker: %s", error)
        self.load_enabled()
        with self._state_lock:
            if ((not self._loaded or not self.auto_safe_mode) and self.loading is None
                    and not (self.recovery or self.disabled or self.closing)):
                try:
                    self.marker.unlink(missing_ok=True)
                except OSError as error:
                    self.logger.warning("Failed to clear plugin start marker: %s", error)

    def set_auto_safe_mode(self, enabled):
        value = bool(enabled)
        if self.auto_safe_mode == value:
            return self.auto_safe_mode
        previous = self.auto_safe_mode
        self.auto_safe_mode = value
        try:
            self.save()
        except BaseException:
            self.auto_safe_mode = previous
            raise
        if not value:
            self._cancel_marker_timer()
            if not self.recovery:
                try:
                    self.marker.unlink(missing_ok=True)
                except OSError as error:
                    self.logger.warning("Failed to clear plugin start marker: %s", error)
        return self.auto_safe_mode

    def begin_shutdown(self):
        with self._state_lock:
            self.closing = True
        self._cancel_marker_timer()
        if not (self.recovery or self.disabled):
            try:
                self.marker.unlink(missing_ok=True)
            except OSError:
                pass
        return True

    @staticmethod
    def account_key(account_id):
        result = str(account_id)
        if not result.isascii() or not result.isdecimal():
            raise ValueError(tr("Invalid account ID.", "Некорректный ID аккаунта."))
        return result

    def set_setting(self, installation_id, key, value, account_id=None):
        self.store_setting(installation_id, key, value, account_id)
        self.push_settings(installation_id)

    def push_settings(self, installation_id):
        """Plugin code reads settings from the copy its host keeps."""
        if installation_id in self._loaded:
            record = self.records[installation_id]
            self.host.call("update_settings", installation_id=installation_id,
                           settings=record["settings"],
                           account_settings=record.get("account_settings", {}))

    @staticmethod
    def validate_setting(key, value):
        if not isinstance(key, str) or not key or len(key) > 128:
            raise ValueError(tr("Invalid setting key.", "Недопустимый ключ настройки."))
        if len(json.dumps(value, ensure_ascii=False, allow_nan=False)) > 65536:
            raise ValueError(tr("Setting value is too large.", "Слишком большое значение настройки."))

    def store_setting(self, installation_id, key, value, account_id=None):
        self.validate_setting(key, value)
        record = self.records[installation_id]
        if account_id is not None:
            account = self.account_key(account_id)
            accounts = record.get("account_settings", {})
            settings = {**accounts.get(account, {}), key: value}
            self.change_record(installation_id, {
                **record, "account_settings": {**accounts, account: settings},
            })
            return
        self.change_record(installation_id, {
            **record, "settings": {**record["settings"], key: value},
        })

    def settings(self, installation_id):
        if installation_id not in self._loaded:
            raise ValueError(tr("Plugin is not running.", "Плагин не запущен."))
        return checked_settings(self.host.call("settings", installation_id=installation_id))

    def settings_action(self, installation_id, action_id):
        if installation_id not in self._loaded:
            raise ValueError(tr(
                "Settings button is outdated or the plugin is disabled.",
                "Кнопка настроек устарела или плагин выключен.",
            ))
        self.host.call("settings_action", installation_id=installation_id, action_id=action_id)

    def save_settings(self, installation_id, values):
        fields = [field for field in self.settings(installation_id)
                  if field["kind"] in ("switch", "input", "selector")]
        if values.keys() != {field["key"] for field in fields}:
            raise ValueError(tr(
                "The set of settings has changed. Reopen the dialog.",
                "Набор настроек изменился. Откройте диалог заново.",
            ))
        for field in fields:
            value = values[field["key"]]
            if type(value) is not type(field["value"]):
                raise ValueError(tr("Invalid setting type.", "Некорректный тип настройки."))
            if isinstance(value, str) and len(value) > 65536:
                raise ValueError(tr("Setting value is too long.", "Слишком длинное значение настройки."))
            if field["kind"] == "selector" and not 0 <= value < len(field["items"]):
                raise ValueError(tr("Invalid selector value.", "Некорректное значение списка."))
        record = self.records[installation_id]
        self.change_record(installation_id, {**record, "settings": {**record["settings"], **values}})
        self.push_settings(installation_id)

    def setting_options_start(self, installation_id, key):
        field = next((field for field in _settings_rows(self.settings(installation_id))
                      if field.get("key") == key and field["kind"] in _SELECTION_FIELDS), None)
        if field is None or not field["dynamic"]:
            raise ValueError(tr("This field has no loader.", "У поля нет загрузчика вариантов."))
        snapshot = copy.deepcopy(self.records[installation_id]["settings"])
        request = self.host.call("setting_options_start", installation_id=installation_id, key=key)
        self._settings_option_requests[installation_id, key] = request, snapshot
        return request

    def setting_options_poll(self, installation_id, key, request):
        current = self._settings_option_requests.get((installation_id, key))
        if (not current or current[0] != request or installation_id not in self._loaded
                or current[1] != self.records[installation_id]["settings"]):
            return {"error": True}
        result = self.host.call("setting_options_poll", installation_id=installation_id,
                                key=key, request=request)
        if isinstance(result, dict) and (result.get("loading") is True or _valid_options(result.get("options"))):
            return result
        return {"error": True}

    def save_setting_field(self, installation_id, key, value, request=""):
        fields = {field["key"]: field for field in _settings_rows(self.settings(installation_id))
                  if field["kind"] in _EDITABLE_FIELDS}
        field = fields.get(key) if isinstance(key, str) else None
        if field is None or type(value) is not _EDITABLE_FIELDS[field["kind"]]:
            raise ValueError(tr("Invalid setting field.", "Некорректное поле настройки."))
        for name in ("visible_when", "enabled_when"):
            if field.get(name):
                dependency, expected = field[name]
                if fields[dependency]["value"] != expected:
                    raise ValueError(tr("This field is unavailable.", "Это поле недоступно."))
        kind = field["kind"]
        if kind == "selector" and not 0 <= value < len(field["items"]):
            raise ValueError(tr("Invalid selector value.", "Некорректное значение списка."))
        if kind in _SELECTION_FIELDS:
            options = field["options"]
            if field["dynamic"]:
                options = self.setting_options_poll(installation_id, key, request).get("options")
            selected = value if kind == "multi_selector" else [value]
            if options is None or not _valid_option_ids(selected) or not set(selected).issubset(option[0] for option in options):
                raise ValueError(tr("This choice is unavailable.", "Этот вариант недоступен."))
        if value == field["value"]:
            return value
        self.set_setting(installation_id, key, value)
        if kind == "multi_selector" and field["dynamic"]:
            # Keep this open selector usable. Changes to other fields still stale its options.
            self._settings_option_requests[installation_id, key] = (
                request, copy.deepcopy(self.records[installation_id]["settings"]))
        self.notify_settings_changed(installation_id, {key: value})
        return value

    def reset_settings(self, installation_id):
        fields = [field for field in _settings_rows(self.settings(installation_id))
                  if field["kind"] in _EDITABLE_FIELDS]
        defaults = {field["key"]: field["default"] for field in fields}
        record = self.records[installation_id]
        settings = {**record["settings"], **defaults}
        if settings != record["settings"]:
            self.change_record(installation_id, {**record, "settings": settings})
            self.push_settings(installation_id)
        for key in defaults:
            self._settings_option_requests.pop((installation_id, key), None)
        self.notify_settings_changed(installation_id, {field["key"]: field["default"] for field in fields
                                                        if field["value"] != field["default"]})

    def notify_settings_changed(self, installation_id, values):
        if not values:
            return
        try:
            self.host.call("settings_changed", installation_id=installation_id, values=values)
        except HostError:
            self.logger.warning("Could not notify plugin %s after saving a setting", installation_id)

    def set_language(self, language, base_language=""):
        self.language, self.base_language = _set_i18n_language(language, base_language)
        if self.host.running:
            self.forward("set_language", None, language=self.language, base_language=self.base_language)
        return {
            "language": self.language,
            "base_language": self.base_language,
            "ui_language": ui_language(),
        }

    def describe(self, installation_id):
        record = self.records[installation_id]
        version = record["current"]
        trust = self.distribution.registry.cached(version)
        author_hidden = protected_author(version["metadata"]["author"], trust["status"])
        return {**version["metadata"], "installation_id": installation_id,
                "trust": trust,
                "display_author": tr("Unknown author", "Неизвестный автор") if author_hidden else version["metadata"]["author"],
                "author_hidden": author_hidden,
                "previously_trusted": version.get("trust", {}).get("status") in TRUSTED,
                "update": self.distribution.offer_for(installation_id),
                "updating": self.distribution.pending_update(installation_id) is not None,
                "plugin_id": record["plugin_id"], "enabled": record["enabled"],
                "sha256": version.get("sha256"), "package_type": version.get("package_type"),
                "legacy": version.get("format") == "legacy"}

    def snapshot(self):
        dependencies = self.dependencies.status()
        memory = {}
        try:
            if self.host.running:
                measured = self.host.call("memory")
                if isinstance(measured, dict):
                    memory = {key: value for key, value in measured.items()
                              if type(value) is int and 0 <= value < 2**53}
        except RuntimeError:
            pass
        helpers = self.helpers.memory()
        with self._state_lock:
            errors = dict(self.errors)
            reported = dict(self.reported)
            loaded = set(self._loaded)
        return {
            "sdk_version": SDK_VERSION,
            "disabled": self.disabled,
            "recovery": self.recovery,
            "auto_safe_mode": self.auto_safe_mode,
            "restart_required": self.restart_required,
            "log_path": str(self.root / "plugins.log"),
            "dependencies": dependencies,
            "isolation": self.host.status(),
            "distribution": self.distribution.status(),
            "plugins": [
                {**self.describe(installation_id),
                 "python_bytes": memory.get(installation_id),
                 "helper_bytes": helpers.get(installation_id),
                 "installing": dependencies["installing"] == installation_id,
                 "loaded": installation_id in loaded,
                 "previous": record["previous"] is not None,
                 "instances": len(self.installations_of(record["plugin_id"])),
                 "error": errors.get(installation_id, ""),
                 "error_from_plugin": bool(errors.get(installation_id)) and (
                     errors.get(installation_id) == reported.get(installation_id))}
                for installation_id, record in sorted(
                    self.records.items(), key=lambda item: (item[1]["plugin_id"], item[0]))
            ],
        }

    def dispatch(self, request):
        self.check_thread()
        action = json.loads(request)
        name = action.pop("action")
        self.host.check()
        self.helpers.poll()
        if name in ("snapshot", "poll", "client_event", "ui_event"):
            # A finished dependency installation starts its plugin here, on
            # the main thread and outside of any hook.
            self.dependencies.poll()
            self.distribution.poll()
        allowed = {
            "poll": self.poll_distribution,
            "set_language": self.set_language,
            "helper_command": self.helpers.command,
            "proxy_offers": lambda: list(self.helpers.offers.values()),
            "proxy_routes": lambda: self.proxy_routes,
            "save_proxy_routes": self.save_proxy_routes,
            "prepare_install": self.distribution.prepare,
            "prepared_install": self.distribution.prepared,
            "commit_install": self.distribution.commit,
            "discard_install": self.distribution.discard,
            "check_updates": lambda: self.distribution.start_check(manual=True),
            "distribution_status": self.distribution.status,
            "dismiss_update_notification": self.distribution.dismiss_notification,
            "apply_update": self.distribution.apply_offer,
            "snapshot": self.snapshot, "inspect": self.inspect, "install": self.install,
            "enable": self.enable,
            "disable": self.disable, "rollback": self.rollback, "remove": self.remove,
            "resume": self.resume,
            "set_auto_safe_mode": self.set_auto_safe_mode,
            "begin_shutdown": self.begin_shutdown,
            "settings": self.settings, "save_settings": self.save_settings,
            "settings_opened": self.settings_opened,
            "reset_settings": self.reset_settings,
            "settings_action": self.settings_action, "save_setting_field": self.save_setting_field,
            "setting_options_start": self.setting_options_start, "setting_options_poll": self.setting_options_poll,
            "share_file": self.share_file,
            "installation_plugin_id": lambda installation_id: self.records[installation_id]["plugin_id"],
            "client_reply": lambda request: self.forward("complete", None, request=request),
            "client_pending": lambda request_id, installation_id: bool(self.forward(
                "is_pending", False, request_id=request_id, installation_id=installation_id)),
            "bridge_ready": lambda: self.set_client_ready(True),
            "commands_input": self.commands_input, "commands_key": self.commands_key,
            "commands_pick": self.commands_pick, "commands_submit": self.commands_submit,
            "commands_view": lambda: self.commands_view(self.commands.view()),
            "native_hook": self.native_hook, "client_action": self.client_action,
            "menu_open": self.menu_open,
            "client_event": self.client_event,
            "ui_execute": lambda call_id: self.forward("execute_ui", None, call_id=call_id),
            "ui_event": lambda event: self.forward("ui_event", None, event=event),
        }
        try:
            return json.dumps({"result": allowed[name](**action)}, ensure_ascii=False)
        except HookCancelled as error:
            return json.dumps({"error": str(error), "cancelled": True}, ensure_ascii=False)
        except BaseException as error:
            installation_id = action.get("installation_id", "")
            message = str(error) or type(error).__name__
            if name in ("enable", "load", "disable") and installation_id in self.records and installation_id not in self.errors:
                self.report_error(installation_id, message)
            else:
                self.logger.exception("%s: %s", name, message)
            return json.dumps({"error": message}, ensure_ascii=False)

    def native_hook(self, request):
        unchanged = {"data": request["data"], "error": request.get("error")}
        if not self.hook_mask or not self.host.running:
            return unchanged
        try:
            return self.host.call("native_hook", request=request)
        except HostError as error:
            # A failing or silent plugin must not stop requests and updates.
            self.logger.error("%s: %s", request.get("point"), error)
            return unchanged

    def client_action(self, request):
        if self.hook_mask & (1 << 18) and self.host.running:
            try:
                return self.host.call("client_action", request=request)
            except HostError as error:
                self.logger.warning("%s: %s", request.get("action"), error)
        return {}

    def menu_open(self, request):
        if self.host.running:
            try:
                return self.host.call("menu_open", request=request)
            except HostError as error:
                self.logger.warning("menu_open: %s", error)
        return {"entries": {}}

    def sdk_event(self, point, details, *, installation_id=None):
        bits = {"app_state_changed": 20, "plugin_state_changed": 22, "settings_opened": 23}
        if not self.hook_mask & (1 << bits[point]):
            return
        event = {"point": point, "account_id": "", "details": details,
                 "installation_id": installation_id}
        try:
            self.client_event(event)
        except HostError:
            self.logger.warning("Could not deliver SDK event %s", point)

    def settings_opened(self, installation_id):
        if installation_id in self._loaded:
            self.sdk_event("settings_opened", {}, installation_id=installation_id)

    def client_event(self, event):
        if self.hook_mask:
            self.forward("native_event", None, event=event)

    def shutdown(self):
        self.check_thread()
        with self._state_lock:
            self.closing = True
        self._cancel_marker_timer()
        self.distribution.close()
        self.sdk_event("app_state_changed", {"state": "stopping"})
        # Unloads every plugin in the reverse order and stops their tasks.
        try:
            self.host.close()
        finally:
            for owner in list(self.helpers.children):
                self.helpers.stop(owner)
        with self._state_lock:
            self._loaded.clear()
        # The marker detects crashes: a clean exit removes it, also after a
        # failed unload. Recovery mode and --disable-plugins keep it, so the
        # next start still asks before loading plugins.
        if not (self.recovery or self.disabled):
            self.marker.unlink(missing_ok=True)
            self.startup_crash_marker.unlink(missing_ok=True)
        self.log_handler.close()

    def poll_distribution(self):
        self.distribution.start_check()
        self.distribution.poll()
        notices, self.distribution.notices = self.distribution.notices, []
        return notices


class InProcessManager(Manager):
    """Runs plugins inside the calling process, without any isolation: for
    the SDK tests and tools. The client always uses Manager."""

    def __init__(self, root, disabled=False, registry=None, defer_start=False):
        super().__init__(root, disabled, registry, host=LocalHost, defer_start=defer_start)
