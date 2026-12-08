"""Regression checks for the SDK 7 selection, native hooks and settings."""

import base64
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "Telegram/PluginSDK"))

from desktop import tl, formatting
from desktop.ui import _menu_context
from ovygram_runtime import InProcessManager


PLUGIN = '''from dataclasses import replace
from base_plugin import BasePlugin
from desktop import actions, ui
from hook_utils import CANCEL, MODIFY, HookResult

__id__ = "sdk7_test"
__name__ = "SDK 7 test"
__description__ = "Test"
__author__ = "Tests"
__version__ = "1"
__platform__ = "desktop"
__desktop_sdk__ = 7
__release__ = False

class Sample(BasePlugin):
    def on_plugin_load(self):
        actions.before("open_attachment", lambda ctx: HookResult(CANCEL))
        actions.before("copy_text", lambda ctx: HookResult(MODIFY, replace(ctx, text="edited")))
        ui.add_menu_item("message", "Text", self.clicked, when="text_selected")
        self.subscribe("app_state_changed", lambda event: self.set_setting("state", event.details["state"]))
        self.subscribe("settings_opened", lambda event: self.set_setting("opened", True))

    def clicked(self, menu):
        self.set_setting("selection", [menu.selected_text, len(menu.selected_entities)])
'''


class Sdk7Tests(unittest.TestCase):
    def setUp(self):
        directory = self.enterContext(TemporaryDirectory())
        root = Path(directory)
        source = root / "sdk7_test.ovyplugin"
        source.write_text(PLUGIN, encoding="utf-8")
        self.manager = InProcessManager(root / "profile")
        self.addCleanup(self.manager.shutdown)
        self.commands = []
        self.manager.runtime.sender = self.commands.append
        self.identity = self.manager.install(str(source))
        self.manager.enable(self.identity)

    def test_native_hook_can_cancel_and_replace_only_its_action(self):
        request = {"action": "copy_text", "account_id": "1", "chat_id": "2", "text": "original"}
        self.assertEqual(self.manager.client_action(request), {"text": "edited"})
        self.assertEqual(self.manager.client_action({**request, "action": "forward"}), {})
        self.assertEqual(self.manager.client_action({**request, "action": "open_attachment"}),
                         {"cancelled": True, "installation_id": self.identity})

    def test_menu_context_carries_detached_rich_selection(self):
        command = next(item for item in self.commands if item["method"] == "ui.menu.add")
        self.assertEqual(command["when"], "text_selected")
        rich = tl.textWithEntities(text="🙂 test", entities=[tl.messageEntityBold(offset=0, length=2)])
        payload = {"selected_text": rich.text, "selected_rich_text": base64.b64encode(tl.encode(rich)).decode()}
        self.manager.forward("ui_event", None, event={
            "type": "menu_click", "installation_id": self.identity,
            "rule_id": command["rule_id"], "value": payload,
        })
        record = self.manager.records[self.identity]
        self.assertEqual(record["settings"]["selection"], ["🙂 test", 1])
        protected = _menu_context("message", {**payload, "selected_text": ""})
        self.assertEqual(protected.selected_entities, ())

    def test_settings_snapshot_import_is_atomic_and_owner_scoped(self):
        self.manager.settings_opened(self.identity)
        settings = self.manager.records[self.identity]["settings"]
        self.assertEqual(settings["state"], "ready")
        self.assertTrue(settings["opened"])
        snapshot = {"settings": {"value": 42}, "account_settings": {"1": {"label": "local"}}}
        self.manager.host_import_settings(self.identity, snapshot)
        with self.assertRaises(ValueError):
            self.manager.host_import_settings(self.identity, {**snapshot, "account_settings": {"bad": {}}})
        self.assertEqual(self.manager.records[self.identity]["settings"], snapshot["settings"])
        self.assertEqual(self.manager.records[self.identity]["account_settings"], snapshot["account_settings"])
        self.assertEqual(json.loads(self.manager.dispatch(json.dumps({
            "action": "settings_opened", "installation_id": self.identity,
        })))["result"], None)

    def test_formatting_offsets_follow_utf16(self):
        value = formatting.parse_html('<strong>🙂 OK</strong> <a href="https://example.org">link</a>')
        self.assertEqual(value.text, "🙂 OK link")
        self.assertEqual([(entity.offset, entity.length) for entity in value.entities], [(0, 5), (6, 4)])
        self.assertEqual(formatting.parse_markdown(formatting.to_markdown(value)), value)
        self.assertEqual(formatting.parse_html(formatting.to_html(value)), value)
