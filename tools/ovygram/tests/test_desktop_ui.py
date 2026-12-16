import json
from pathlib import Path
import queue
import sys
import tempfile
import threading
import unittest


ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "Telegram/PluginSDK"))

import base64

from desktop import tl, ui
from desktop._runtime import _current
from desktop.models import Event, Message
from ovygram_runtime import InProcessManager as Manager


class DesktopUiTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.manager = Manager(self.root / "profile")
        self.addCleanup(self.manager.shutdown)
        self.runtime = self.manager.runtime
        self.commands = queue.Queue()
        self.runtime.sender = self.commands.put
        self.runtime.ready.set()
        self.owners = {}
        # Plugins plugin_a and plugin_b; their installations are self.a, self.b.
        for name in ("a", "b"):
            source = self.root / f"plugin_{name}.ovyplugin"
            source.write_text(
                'from base_plugin import BasePlugin\n'
                f'__id__ = "plugin_{name}"\n__name__ = "Test"\n__version__ = "1.0"\n'
                '__author__ = "Test"\n__description__ = "Test"\n__release__ = False\n'
                '__platform__ = "desktop"\n__desktop_sdk__ = 1\n'
                'class TestPlugin(BasePlugin):\n    pass\n', encoding="utf-8")
            installation_id = self.manager.install(str(source))
            setattr(self, name, installation_id)
            self.manager.enable(installation_id)
            self.owners[installation_id] = self.manager.loaded[installation_id][1]

    def as_plugin(self, identity, function):
        token = _current.set(self.owners[identity])
        try:
            return function()
        finally:
            _current.reset(token)

    def event(self, **event):
        response = json.loads(self.manager.dispatch(json.dumps({"action": "ui_event", "event": event})))
        self.assertIn("result", response, response)

    def commands_list(self):
        result = []
        while not self.commands.empty():
            result.append(self.commands.get_nowait())
        return result

    def test_search_page_predicate_runs_outside_event_dispatch(self):
        from desktop import search
        import asyncio

        async def keep(row):
            await asyncio.sleep(0)
            self.assertEqual(row.account_id, "17")
            return row.links >= 2

        rule = self.as_plugin(self.a, lambda: search.add_filter("71", "17", keep, media="url"))
        command = self.commands_list()[-1]
        self.assertEqual((command["target"], command["media"]), ("71", "url"))
        row = {"id": 12, "chat_id": "91", "sender_id": "4", "text": "links",
               "date": 123, "outgoing": False, "has_media": False}
        for page, counts in enumerate(((1, 0), (0, 1), (3, 0))):
            self.event(installation_id=self.a, rule_id=rule.id, type="search_page",
                       value={"token": str(page), "rows": [dict(row, links=n) for n in counts]})
            reply = self.commands.get(timeout=2)
            self.assertEqual(reply["token"], str(page))
            self.assertEqual(reply["hidden"], [i for i, n in enumerate(counts) if n < 2])
        rule.more()
        rule.remove()
        self.assertEqual([cmd["method"] for cmd in self.commands_list()], ["ui.search.more", "ui.search.remove"])

    def test_dialog_tree_is_sent_and_callbacks_run(self):
        clicks, changes = [], []
        button = ui.Button("Нажми", on_click=lambda: clicks.append(True))
        field = ui.Input("а", on_change=changes.append)
        dialog = self.as_plugin(self.a, lambda: ui.show_dialog(
            ui.Column("Заголовок", ui.Row(button, field)), title="Тест"))
        command = self.commands_list()[-1]
        self.assertEqual(command["method"], "ui.show")
        self.assertEqual(command["installation_id"], self.a)
        self.assertEqual(command["kind"], "dialog")
        tree = command["tree"]
        self.assertEqual([child["type"] for child in tree["children"]], ["text", "row"])
        self.assertEqual(tree["children"][1]["children"][0]["id"], button.id)
        self.event(installation_id=self.a, object_id=dialog.id, node_id=button.id, type="click")
        self.event(installation_id=self.a, object_id=dialog.id, node_id=field.id, type="change", value="аб")
        self.assertEqual(clicks, [True])
        self.assertEqual(changes, ["аб"])
        self.assertEqual(field.props["text"], "аб")

    def test_multiline_input_preserves_line_breaks(self):
        changes = []
        field = ui.Input("One\n\nTwo", on_change=changes.append, multiline=True)
        dialog = self.as_plugin(self.a, lambda: ui.Dialog(ui.Column(field, ui.Input(search=True))).show())
        multiline, search = self.commands_list()[-1]["tree"]["children"]
        self.assertIs(multiline["multiline"], True)
        self.assertEqual(multiline["text"], "One\n\nTwo")
        self.assertNotIn("multiline", search)
        value = "  First line\n\nSecond line\n"
        self.event(installation_id=self.a, object_id=dialog.id, node_id=field.id, type="change", value=value)
        self.assertEqual(changes, [value])
        self.assertEqual(field.props["text"], value)
        with self.assertRaises(ValueError):
            ui.Input(search=True, multiline=True)

    def test_events_from_another_plugin_are_ignored(self):
        clicks = []
        button = ui.Button("x", on_click=lambda: clicks.append(True))
        dialog = self.as_plugin(self.a, lambda: ui.show_dialog(button))
        self.event(installation_id=self.b, object_id=dialog.id, node_id=button.id, type="click")
        self.assertEqual(clicks, [])

    def test_local_colors_are_validated_and_can_be_reset(self):
        button = ui.Button("x", colors={"text": "#a1b2c3"})
        label = ui.Text("y", tone="accent", color="#a0b1c2")
        dialog = self.as_plugin(self.a, lambda: ui.show_dialog(ui.Row(button, label)))
        tree = self.commands_list()[-1]["tree"]["children"]
        self.assertEqual(tree[0]["colors"], {"text": "#A1B2C3"})
        self.assertEqual(tree[1]["color"], "#A0B1C2")
        with self.assertRaises(ValueError):
            dialog.update(button, colors={"background": "blue"})
        self.assertEqual(button.props["colors"], {"text": "#A1B2C3"})
        with self.assertRaises(ValueError):
            ui.Button("x", colors={"unexpected": "#FFFFFF"})
        dialog.update(button, colors=None)
        dialog.update(label, color=None)
        changes = self.commands_list()
        self.assertEqual(changes[0]["props"], {"colors": {}})
        self.assertEqual(changes[1]["props"], {"color": None})

    def test_button_variants_are_clean_native_set(self):
        expected_variants = (
            "primary", "tonal", "tonal_accent",
            "text", "text_muted", "text_danger", "danger",
            "action_row", "link", "choice", "chip", "code", "settings_row",
        )
        for variant in expected_variants:
            with self.subTest(variant=variant):
                button = ui.Button("x", variant=variant, detail="Action")
                self.assertEqual(button.props["variant"], variant)
                if variant in ("choice", "action_row"):
                    self.assertEqual(button.props["detail"], "Action")
                else:
                    self.assertNotIn("detail", button.props)
        removed_variants = (
            "secondary", "subtle", "install", "install_secondary",
            "proxy_selector", "proxy_reset", "dialog", "dialog_danger",
            "native_primary", "cancel", "save_settings", "settings_link",
            "file_details", "card_title", "card_action", "card_danger",
            "menu_action", "menu_danger", "popup_item", "trash", "close",
            "back", "search_clear",
        )
        for variant in removed_variants:
            with self.subTest(removed=variant):
                with self.assertRaises(ValueError):
                    ui.Button("x", variant=variant)
        self.assertFalse(hasattr(ui, "get_style_palette"))
        with self.assertRaises(TypeError):
            ui.Button("x", palette="ovygram")

    def test_button_radii_and_state_colors_can_be_overridden_and_reset(self):
        for variant in ("tonal", "tonal_accent", "text", "text_muted", "text_danger", "action_row", "choice"):
            with self.subTest(variant=variant):
                button = ui.Button("x", variant=variant, radius=0, colors={"hover_background": "#1a2b3c"})
                dialog = self.as_plugin(self.a, lambda: ui.show_dialog(button))
                tree = self.commands_list()[-1]["tree"]
                self.assertEqual(tree["radius"], 0)
                self.assertEqual(tree["colors"], {"hover_background": "#1A2B3C"})
                for invalid in (True, -1, 10.5, 65):
                    with self.assertRaises(ValueError):
                        dialog.update(button, radius=invalid)
                dialog.update(button, radius=18)
                dialog.update(button, radius=None)
                self.assertEqual([command["props"] for command in self.commands_list()],
                                 [{"radius": 18}, {"radius": None}])

    def test_native_toggle_text_typography_card_dot_and_container_enabled(self):
        toggled = []
        toggle_row = ui.Toggle("Auto-start", value=True, on_toggle=toggled.append)
        compact_toggle = ui.Toggle(value=False, width="fit")
        switch_toggle = ui.Switch("Switch", value=True, style="toggle")
        checkbox = ui.Switch("Check", value=False)
        title = ui.Text("MCP Server", size="title", bold=True, selectable=True)
        code = ui.Text("http://127.0.0.1:8765", size="caption", mono=True, tone="muted", selectable=True)
        dot = ui.Dot(tone="warning", size=8)
        card = ui.Card(
            ui.Row(dot, title, compact_toggle, enabled=False),
            code,
            toggle_row,
            switch_toggle,
            checkbox,
            padding=14,
            radius=10,
            bordered=True,
            enabled=True,
        )
        dialog = self.as_plugin(self.a, lambda: ui.show_dialog(card))
        tree = self.commands_list()[-1]["tree"]
        self.assertEqual(tree["type"], "card")
        self.assertEqual(tree["padding"], 14)
        self.assertEqual(tree["radius"], 10)
        self.assertTrue(tree["bordered"])
        self.assertTrue(tree["enabled"])
        row_json = tree["children"][0]
        self.assertFalse(row_json["enabled"])
        self.assertEqual(row_json["children"][0]["type"], "dot")
        self.assertEqual(row_json["children"][0]["tone"], "warning")
        self.assertEqual(row_json["children"][0]["size"], 8)
        self.assertEqual(row_json["children"][1]["size"], "title")
        self.assertTrue(row_json["children"][1]["selectable"])
        self.assertEqual(row_json["children"][2]["type"], "switch")
        self.assertEqual(row_json["children"][2]["style"], "toggle")
        self.assertEqual(row_json["children"][2]["width"], "fit")
        self.assertEqual(tree["children"][1]["size"], "caption")
        self.assertTrue(tree["children"][1]["mono"])
        self.assertEqual(tree["children"][2]["style"], "toggle")
        self.assertEqual(tree["children"][3]["style"], "toggle")
        self.assertNotIn("style", tree["children"][4])

        self.event(installation_id=self.a, object_id=dialog.id, node_id=toggle_row.id, type="toggle", value=False)
        self.assertEqual(toggled, [False])
        self.assertFalse(toggle_row.props["value"])

        dialog.update(dot, tone="positive", color="#00ff88")
        dialog.update(card, bordered=False, enabled=False)
        updates = [cmd["props"] for cmd in self.commands_list()]
        self.assertEqual(updates[0], {"tone": "positive", "color": "#00FF88"})
        self.assertEqual(updates[1], {"bordered": False, "enabled": False})

        with self.assertRaises(ValueError):
            ui.Text("x", size="huge")
        with self.assertRaises(ValueError):
            ui.Switch("x", style="radio")
        with self.assertRaises(ValueError):
            ui.Card(padding=64)
        with self.assertRaises(ValueError):
            ui.Dot(size=2)

    def test_webview_is_restricted_to_section_and_window_and_bridges_messages(self):
        received = []
        web = ui.WebView("<div>Hello</div>", height=360, on_message=received.append)
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: ui.Dialog(web))
        with self.assertRaises(ValueError):
            ui.WebView("x" * (2 * 1024 * 1024 + 1))
        with self.assertRaises(ValueError):
            ui.WebView("<p>hi</p>", height=20)

        window = self.as_plugin(self.a, lambda: ui.Window(web, title="Board").show())
        shown = self.commands_list()[-1]
        self.assertEqual(shown["kind"], "window")
        self.assertEqual(shown["tree"]["type"], "webview")
        self.assertEqual(shown["tree"]["height"], 360)

        # Lists and dicts arrive as a single payload argument without unpacking.
        self.event(installation_id=self.a, object_id=window.id, node_id=web.id,
                   type="message", value={"action": "move", "ids": [1, 2]})
        self.event(installation_id=self.a, object_id=window.id, node_id=web.id,
                   type="message", value=[1, 2, 3])
        self.assertEqual(received, [{"action": "move", "ids": [1, 2]}, [1, 2, 3]])

        self.as_plugin(self.a, lambda: window.post_message(web, {"theme": "dark"}))
        self.as_plugin(self.a, lambda: window.update(web, html="<p>Updated</p>"))
        cmds = self.commands_list()
        self.assertEqual(cmds[0]["method"], "ui.update")
        self.assertEqual(cmds[0]["props"], {"message": {"theme": "dark"}})
        self.assertEqual(cmds[1]["props"], {"html": "<p>Updated</p>"})

        section = self.as_plugin(self.a, lambda: ui.Section(ui.WebView("<p>ok</p>"), title="Sec").show())
        self.assertEqual(self.commands_list()[-1]["kind"], "section")
        self.assertFalse(section.closed)

    def test_closed_surface_raises_object_destroyed(self):
        closed = []
        label = ui.Text("x")
        dialog = self.as_plugin(self.a, lambda: ui.show_dialog(label, on_close=lambda: closed.append(1)))
        self.event(installation_id=self.a, object_id=dialog.id, node_id="", type="closed")
        self.assertTrue(dialog.closed)
        self.assertEqual(closed, [1])
        with self.assertRaises(ui.ObjectDestroyed):
            self.as_plugin(self.a, lambda: dialog.update(label, text="y"))

    def test_show_error_closes_the_surface_and_reports(self):
        dialog = self.as_plugin(self.a, lambda: ui.show_dialog("x"))
        self.event(installation_id=self.a, object_id=dialog.id, type="error", value="bad tree", closed=True)
        self.assertTrue(dialog.closed)
        self.assertEqual(self.manager.errors[self.a], "bad tree")

    def test_callback_error_is_reported_without_breaking_dispatch(self):
        button = ui.Button("x", on_click=lambda: 1 / 0)
        dialog = self.as_plugin(self.a, lambda: ui.show_dialog(button))
        self.event(installation_id=self.a, object_id=dialog.id, node_id=button.id, type="click")
        self.assertIn("division", self.manager.errors[self.a])

    def test_canvas_click_and_draw(self):
        points = []
        canvas = ui.Canvas(100, [ui.fill_rect(0, 0, 10, 10, "#ff0000")], on_click=lambda x, y: points.append((x, y)))
        window = self.as_plugin(self.a, lambda: ui.Window(canvas, "Холст").show())
        self.assertEqual(self.commands_list()[-1]["kind"], "window")
        self.event(installation_id=self.a, object_id=window.id, node_id=canvas.id, type="click", value=[3, 4])
        self.assertEqual(points, [(3, 4)])
        self.as_plugin(self.a, lambda: window.draw(canvas, [ui.line(0, 0, 5, 5, "#00ff00")]))
        command = self.commands_list()[-1]
        self.assertEqual(command["method"], "ui.update")
        self.assertEqual(command["props"]["commands"][0]["op"], "line")

    def test_foreign_node_is_rejected(self):
        dialog = self.as_plugin(self.a, lambda: ui.show_dialog("x"))
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: dialog.update(ui.Text("other"), text="y"))

    def test_unload_closes_plugin_surfaces_and_tells_the_client(self):
        dialog = self.as_plugin(self.a, lambda: ui.show_dialog("x"))
        other = self.as_plugin(self.b, lambda: ui.show_dialog("y"))
        self.commands_list()
        self.manager.disable(self.a)
        self.assertTrue(dialog.closed)
        self.assertFalse(other.closed)
        sent = self.commands_list()
        self.assertIn({"method": "ui.close_plugin", "installation_id": self.a},
                      [{"method": item["method"], "installation_id": item["installation_id"]} for item in sent])
        self.manager.enable(self.a)
        self.assertEqual([key for key, value in self.runtime.surfaces.items()
                          if value.owner.installation_id == self.a], [])

    def test_background_thread_can_show_and_callbacks_stay_on_dispatch_thread(self):
        threads = []
        button = ui.Button("x", on_click=lambda: threads.append(threading.get_ident()))
        result = {}

        def background():
            result["dialog"] = self.as_plugin(self.a, lambda: ui.show_dialog(button))

        worker = threading.Thread(target=background)
        worker.start()
        worker.join()
        dialog = result["dialog"]
        self.assertEqual(self.commands_list()[-1]["object_id"], dialog.id)
        self.event(installation_id=self.a, object_id=dialog.id, node_id=button.id, type="click")
        self.assertEqual(threads, [threading.get_ident()])

    def test_unloaded_plugin_cannot_create_ui(self):
        owner = self.owners[self.a]
        self.manager.disable(self.a)
        token = _current.set(owner)
        try:
            with self.assertRaises(RuntimeError):
                ui.show_dialog("x")
        finally:
            _current.reset(token)

    def test_example_plugin_shows_window_and_redraws_on_click(self):
        example = ROOT / "tools/ovygram/examples/ui_widgets.ovyplugin"
        plugin_id = self.manager.install(str(example))
        self.commands_list()
        self.manager.enable(plugin_id)
        show = [item for item in self.commands_list() if item["method"] == "ui.show"]
        self.assertEqual([item["kind"] for item in show], ["window"])
        window = next(iter(value for value in self.runtime.surfaces.values()
                           if value.owner.installation_id == plugin_id))
        canvas = next(node for node in window.nodes.values() if isinstance(node, ui.Canvas))
        self.event(installation_id=plugin_id, object_id=window.id, node_id=canvas.id, type="click", value=[20, 30])
        update = self.commands_list()[-1]
        self.assertEqual(update["method"], "ui.update")
        self.assertIn({"op": "ellipse", "x": 15, "y": 25, "width": 10, "height": 10, "color": "#4fc3f7"},
                      update["props"]["commands"])
        self.assertNotIn(plugin_id, self.manager.errors)
        self.manager.disable(plugin_id)
        self.assertTrue(window.closed)

    def test_placement_tracks_windows_and_releases_each_surface(self):
        from desktop import supports
        self.assertTrue(supports("ui.Placement"))
        self.assertFalse(supports("ui._handle"))
        self.assertFalse(supports("ui.context"))
        rule = self.as_plugin(self.a, lambda: ui.Placement(
            lambda handle: ui.Button(handle), name="settings.main"))
        self.commands_list()
        for owner, handle in ((self.a, "1"), (self.b, "2"), (self.a, "1"), (self.a, "3")):
            self.event(installation_id=owner, type="widget_available", rule_id=rule.id, value=handle)
        shown = self.commands_list()
        self.assertEqual([(item["target"], item["position"]) for item in shown],
                         [("1", "inside"), ("3", "inside")])
        self.as_plugin(self.a, rule.remove)
        self.assertEqual({item["object_id"] for item in self.commands_list() if item["method"] == "ui.close"},
                         {item["object_id"] for item in shown})

    def test_contextual_placement_and_settings_link_use_the_source_window(self):
        observed = []
        def factory(target):
            observed.append(target)
            return ui.Button("Настройки", on_click=lambda: ui.open_settings(window=target.window, field="mode"))
        rule = self.as_plugin(self.a, lambda: ui.Placement(
            factory, name="profile.before_media", with_context=True))
        self.assertIs(self.commands_list()[-1]["contextual"], True)
        self.event(installation_id=self.a, type="widget_available", rule_id=rule.id, value={
            "handle": "5", "window": "12", "account_id": "42", "chat": self.native_chat(),
            "name": "profile.before_media", "topic_id": 6})
        target = observed[0]
        self.assertEqual((target.chat.id, target.window, target.topic_id), (777, "12", 6))
        self.assertEqual(self.commands_list()[-1]["target"], "5")
        self.as_plugin(self.a, lambda: ui.open_settings(window=target.window, field="mode"))
        command = self.commands_list()[-1]
        self.assertEqual((command["method"], command["window"], command["field"]),
                         ("ui.settings.open", "12", "mode"))

    def test_dynamic_menu_info_returns_text_for_the_request(self):
        async def load(ctx):
            self.assertEqual(ctx.menu, "send")
            return f"Тема {ctx.topic_id}"
        row = self.as_plugin(self.a, lambda: ui.add_menu_info(
            "send", "Загрузка", after="silent", on_open=load))
        self.assertIs(self.commands_list()[-1]["dynamic"], True)
        self.event(installation_id=self.a, type="menu_info_open", rule_id=row.id,
                   value={"account_id": "42", "topic_id": 7, "request": "10"})
        command = self.commands.get(timeout=2)
        self.assertEqual((command["method"], command["request"], command["text"]),
                         ("ui.menu.info", "10", "Тема 7"))

    def test_menu_submenu_routes_only_the_selected_action_with_source_context(self):
        observed = []
        submenu = self.as_plugin(self.a, lambda: ui.add_menu_submenu("send", "Options", [
            ("First", lambda context: observed.append(("first", context))),
            ("Second", lambda context: observed.append(("second", context))),
        ], after="schedule"))
        command = self.commands_list()[-1]
        self.assertEqual((command["submenu"], command["anchor"], command["after"]),
                         (["First", "Second"], "schedule", True))
        context = {"account_id": "42", "window": "7", "topic_id": 11, "chat": self.native_chat()}
        for owner, index in ((self.b, 0), (self.a, True), (self.a, 2), (self.a, 1)):
            self.event(installation_id=owner, type="menu_click", rule_id=submenu.id,
                       value=dict(context, submenu_index=index))
        [(action, source)] = observed
        self.assertEqual((action, source.account_id, source.window, source.chat.id, source.topic_id),
                         ("second", "42", "7", 777, 11))

    def test_list_visibility_rules_use_chat_scope_and_remove_by_rule(self):
        from desktop import lists
        from desktop.models import chat_from_native

        chat = chat_from_native(self.native_chat())
        first = self.as_plugin(self.a, lambda: lists.hide_members(chat, [8, 8, 4]))
        second = self.as_plugin(self.b, lambda: lists.hide_shared_media(chat, [95]))
        sent = self.commands_list()
        self.assertEqual([(item["list"], item["ids"]) for item in sent],
                         [("members", ["4", "8"]), ("media", ["95"])])
        self.assertEqual([(item["account_id"], item["chat_id"]) for item in sent],
                         [("42", "777"), ("42", "777")])
        self.as_plugin(self.a, first.remove)
        self.assertEqual(self.commands_list()[-1]["rule_id"], first.id)
        self.assertFalse(second.removed)
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: lists.hide_members(chat, [True]))

    def native_chat(self, account="42", chat_id=777, name="Друзья"):
        return {"account_id": account, "id": str(chat_id), "name": name, "kind": "chat",
                "input_peer": base64.b64encode(tl.encode(tl.inputPeerSelf())).decode("ascii")}

    def test_chat_bar_carries_account_and_chat(self):
        from desktop.models import chat_from_native
        chat = chat_from_native(self.native_chat())
        bar = self.as_plugin(self.a, lambda: ui.ChatBar(chat, ui.Text("x")).show())
        command = self.commands_list()[-1]
        self.assertEqual((command["kind"], command["account_id"], command["chat_id"]), ("chat_bar", "42", "777"))
        self.assertEqual(command["object_id"], bar.id)
        with self.assertRaises(TypeError):
            self.as_plugin(self.a, lambda: ui.ChatBar("777", ui.Text("x")))

    def test_chat_bar_example_follows_chat_and_counts_its_messages(self):
        plugin_id = self.manager.install(str(ROOT / "tools/ovygram/examples/chat_bar.ovyplugin"))
        self.manager.enable(plugin_id)
        self.commands_list()
        self.runtime.native_event({"point": "chat_changed", "account_id": "42", "chat": self.native_chat()})
        shown = [item for item in self.commands_list() if item["method"] == "ui.show"]
        self.assertEqual([(item["kind"], item["chat_id"]) for item in shown], [("chat_bar", "777")])
        bar = self.runtime.surfaces[shown[0]["object_id"]]
        counter = next(node for node in bar.nodes.values() if isinstance(node, ui.Text))
        for account, chat_id in (("42", 777), ("43", 777), ("42", 5)):
            self.runtime.emit("new_message", Event(account, Message(account, 1, chat_id, "hi", 0, False)))
        updates = [item for item in self.commands_list() if item["method"] == "ui.update"]
        self.assertEqual([item["props"]["text"] for item in updates], ["🧩 Друзья: 1 new messages"])
        self.assertEqual(updates[0]["node_id"], counter.id)
        self.runtime.native_event({"point": "chat_changed", "account_id": "42", "chat": self.native_chat(chat_id=5, name="Другой")})
        sent = self.commands_list()
        self.assertEqual([item["method"] for item in sent if item["method"].startswith("ui.")], ["ui.close", "ui.show"])
        self.assertNotIn(plugin_id, self.manager.errors)

    def test_layout_options_are_sent_and_validated(self):
        tree = ui.Row(ui.Text("a", align="center", stretch=2), ui.Button("b", width="fit"),
                      ui.Spacer(4, width=12), align="bottom", spacing=4).to_json()
        self.assertEqual((tree["align"], tree["spacing"]), ("bottom", 4))
        self.assertEqual([(child.get("width"), child.get("stretch")) for child in tree["children"]],
                         [(None, 2), ("fit", None), (12, None)])
        self.assertEqual(tree["children"][0]["align"], "center")
        self.assertEqual(ui.Row().to_json()["align"], "center")
        for bad in (lambda: ui.Row(align="middle"), lambda: ui.Text("x", align="justify"),
                    lambda: ui.Button("x", width="auto"), lambda: ui.Button("x", width=-1),
                    lambda: ui.Text("x", stretch=101), lambda: ui.Row(spacing=-1)):
            with self.assertRaises(ValueError):
                bad()

    def test_elements_send_rules_route_clicks_and_clean_up(self):
        clicks = []
        call = self.as_plugin(self.a, lambda: ui.element("chat.top_bar.call"))
        self.as_plugin(self.a, call.hide)
        self.as_plugin(self.a, lambda: call.on_click(lambda: clicks.append(1), replace=True))
        sent = [(item["method"], item.get("hidden"), item.get("replace")) for item in self.commands_list()]
        self.assertEqual(sent, [("ui.element.hide", True, None), ("ui.element.click", None, True)])
        self.event(installation_id=self.a, type="element_click", element="chat.top_bar.call")
        self.event(installation_id=self.b, type="element_click", element="chat.top_bar.call")
        self.assertEqual(clicks, [1])
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: ui.element("chat.top_bar.unknown"))
        self.manager.disable(self.a)
        self.assertEqual(self.runtime.element_handlers, {})

    def test_palette_commands_and_errors_without_surface(self):
        self.as_plugin(self.a, lambda: ui.set_colors({"windowBg": "#101820"}))
        self.as_plugin(self.a, ui.reset_colors)
        sent = self.commands_list()
        self.assertEqual([(item["method"], item.get("colors"), item.get("reset")) for item in sent],
                         [("ui.palette", {"windowBg": "#101820"}, None), ("ui.palette", None, True)])
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: ui.set_colors({"windowBg": "red"}))
        self.event(installation_id=self.a, type="error", value="Unknown palette color: x")
        self.assertEqual(self.manager.errors[self.a], "Unknown palette color: x")

    def test_top_bar_example_hides_call_by_default(self):
        plugin_id = self.manager.install(str(ROOT / "tools/ovygram/examples/top_bar.ovyplugin"))
        self.commands_list()
        self.manager.enable(plugin_id)
        methods = [(item["method"], item.get("element"), item.get("hidden")) for item in self.commands_list()]
        self.assertIn(("ui.element.hide", "chat.top_bar.call", True), methods)
        self.assertNotIn(plugin_id, self.manager.errors)

    def test_widget_rules_keys_and_cleanup(self):
        clicks, keys = [], []
        hide = self.as_plugin(self.a, lambda: ui.hide_widgets(
            cls="Ui::IconButton", ancestor="HistoryView::TopBarWidget", index=1))
        click = self.as_plugin(self.a, lambda: ui.on_widget_click(
            lambda: clicks.append(1), replace=True, accessible="Call"))
        key = self.as_plugin(self.a, lambda: ui.on_key("Ctrl+Shift+K", lambda: keys.append(1)))
        sent = self.commands_list()
        self.assertEqual([item["method"] for item in sent], ["ui.widgets.rule", "ui.widgets.rule", "ui.keys.add"])
        self.assertEqual(sent[0]["selector"], {"cls": "Ui::IconButton",
                                               "ancestor": "HistoryView::TopBarWidget", "index": 1})
        self.assertEqual((sent[1]["action"], sent[1]["replace"]), ("click", True))
        self.event(installation_id=self.a, type="widget_click", rule_id=click.id)
        self.event(installation_id=self.b, type="widget_click", rule_id=click.id)
        self.event(installation_id=self.a, type="key", rule_id=key.id)
        self.assertEqual((clicks, keys), ([1], [1]))
        self.as_plugin(self.a, hide.remove)
        last = self.commands_list()[-1]
        self.assertEqual((last["method"], last["rule_id"]), ("ui.widgets.unrule", hide.id))
        self.manager.disable(self.a)
        self.assertEqual(self.runtime.widget_rules, {})

    def test_selector_validation(self):
        for bad in (lambda: ui.hide_widgets(), lambda: ui.hide_widgets(index=1),
                    lambda: ui.hide_widgets(cls="X", color="red"), lambda: ui.hide_widgets(cls="X", index=-1),
                    lambda: ui.on_key("", lambda: None), lambda: ui.Overlay("abc", ui.Canvas(10))):
            with self.assertRaises(ValueError):
                self.as_plugin(self.a, bad)

    def test_overlay_and_tree_requests(self):
        canvas = ui.Canvas(20, on_click=lambda x, y: None)
        overlay = self.as_plugin(self.a, lambda: ui.Overlay({"handle": "17"}, canvas).show())
        command = self.commands_list()[-1]
        self.assertEqual((command["kind"], command["target"], command["clickable"]), ("overlay", "17", True))
        self.assertEqual(command["object_id"], overlay.id)

        async def tree():
            return await ui.widget_tree(depth=3)

        future = self.runtime.schedule(self.owners[self.a], tree())
        request = self.commands.get(timeout=2)
        self.assertEqual((request["method"], request["depth"], request["root"]), ("widgets.tree", 3, None))
        self.runtime.complete({"id": request["id"], "result": {"handle": "1", "cls": "Window"}})
        self.assertEqual(future.result(timeout=2)["cls"], "Window")

    def test_clipboard_command(self):
        self.as_plugin(self.a, lambda: ui.set_clipboard("дерево"))
        command = self.commands_list()[-1]
        self.assertEqual((command["method"], command["text"]), ("ui.clipboard", "дерево"))

    def test_chat_decorations(self):
        from desktop.models import chat_from_native
        chat = chat_from_native(self.native_chat())
        mark = self.as_plugin(self.a, lambda: ui.decorate_chat(
            chat, [ui.ellipse(-22, 10, 10, 10, "#00bcd4")], background="#1500bcd4"))
        command = self.commands_list()[-1]
        self.assertEqual((command["method"], command["account_id"], command["chat_id"], command["background"]),
                         ("ui.decoration.set", "42", "777", "#1500bcd4"))
        self.assertEqual(command["commands"][0]["x"], -22)
        self.as_plugin(self.a, lambda: mark.update([], background=None))
        self.as_plugin(self.a, mark.remove)
        self.assertEqual([item["method"] for item in self.commands_list()],
                         ["ui.decoration.set", "ui.decoration.remove"])
        every = self.as_plugin(self.a, lambda: ui.decorate_chat("*", account="42"))
        self.assertEqual(self.commands_list()[-1]["chat_id"], "*")
        for bad in (lambda: ui.decorate_chat("*"), lambda: ui.decorate_chat("777"),
                    lambda: ui.decorate_chat(chat, background="red")):
            with self.assertRaises((ValueError, TypeError)):
                self.as_plugin(self.a, bad)

    def test_compose_field_api(self):
        self.as_plugin(self.a, lambda: ui.set_compose_text("Привет"))
        self.as_plugin(self.a, lambda: ui.insert_compose_text("!"))
        self.assertEqual([(item["method"], item["text"]) for item in self.commands_list()],
                         [("ui.compose.set", "Привет"), ("ui.compose.insert", "!")])
        self.as_plugin(self.a, lambda: ui.element("compose.emoji").hide())

        async def read():
            return await ui.compose_text()

        future = self.runtime.schedule(self.owners[self.a], read())
        while True:
            request = self.commands.get(timeout=2)
            if request["method"] == "compose.get_text":
                break
        self.runtime.complete({"id": request["id"], "result": "текст"})
        self.assertEqual(future.result(timeout=2), "текст")

    def test_chat_style_example_loads(self):
        plugin_id = self.manager.install(str(ROOT / "tools/ovygram/examples/chat_style.ovyplugin"))
        self.commands_list()
        self.manager.enable(plugin_id)
        methods = [item["method"] for item in self.commands_list()]
        self.assertIn("ui.element.hide", methods)
        self.assertIn("ui.keys.add", methods)
        self.runtime.native_event({"point": "chat_changed", "account_id": "42", "chat": self.native_chat()})
        self.assertEqual(self.commands_list()[-1]["method"], "ui.decoration.set")
        self.assertNotIn(plugin_id, self.manager.errors)

    def test_menu_item_click_gets_chat_and_message(self):
        clicks = []
        item = self.as_plugin(self.a, lambda: ui.add_menu_item(
            "message", "Скопировать", clicks.append, kinds=["user", "chat"]))
        command = self.commands_list()[-1]
        self.assertEqual((command["method"], command["menu"], command["text"], command["kinds"]),
                         ("ui.menu.add", "message", "Скопировать", ["user", "chat"]))
        self.event(installation_id=self.a, type="menu_click", rule_id=command["rule_id"], value={
            "account_id": "42", "chat": self.native_chat(),
            "message": {"account_id": "42", "id": "9", "chat_id": "777", "text": "привет",
                        "date": 0, "outgoing": False},
            "window": "12", "topic_id": 4,
            "selected_messages": [{"chat_id": "777", "message_id": 9},
                                  {"chat_id": "778", "message_id": 9}]})
        self.assertEqual(len(clicks), 1)
        menu = clicks[0]
        self.assertEqual((menu.account_id, menu.chat.id, menu.message.id, menu.message.text),
                         ("42", 777, 9, "привет"))
        self.assertEqual((menu.menu, menu.window, menu.topic_id, menu.selected_text),
                         ("message", "12", 4, ""))
        self.assertEqual(menu.selected_messages, (ui.MenuMessageRef(777, 9), ui.MenuMessageRef(778, 9)))
        self.event(installation_id=self.a, type="menu_click", rule_id=command["rule_id"], value={
            "account_id": "42", "window": "37", "topic_id": 0, "selected_text": "привет 👋"})
        self.assertEqual((clicks[1].window, clicks[1].topic_id, clicks[1].selected_text),
                         ("37", None, "привет 👋"))
        self.assertEqual(clicks[1].selected_messages, ())
        self.as_plugin(self.a, item.remove)
        self.assertEqual([item["method"] for item in self.commands_list()], ["ui.menu.remove"])
        self.event(installation_id=self.a, type="menu_click", rule_id=command["rule_id"],
                   value={"account_id": "42"})
        self.assertEqual(len(clicks), 2)

    def test_move_message_item_preserves_registration(self):
        rule = self.as_plugin(self.a, lambda: ui.add_menu_item(
            "message", "Notes", lambda _: None, after="select"))
        command = self.commands_list()[-1]
        self.assertEqual(command["anchor"], "select")
        self.as_plugin(self.a, lambda: rule.move(before="send_to_saved"))
        moved = self.commands_list()[-1]
        self.assertEqual((moved["method"], moved["rule_id"], moved["anchor"], moved["after"]),
                         ("ui.menu.move", command["rule_id"], "send_to_saved", False))
        self.as_plugin(self.a, rule.move)
        self.assertNotIn("anchor", self.commands_list()[-1])

    def test_main_menu_item_and_validation(self):
        clicks = []
        self.as_plugin(self.a, lambda: ui.add_menu_item("main", "Сводка", clicks.append))
        command = self.commands_list()[-1]
        self.event(installation_id=self.a, type="menu_click", rule_id=command["rule_id"],
                   value={"account_id": "42"})
        self.assertEqual((clicks[0].account_id, clicks[0].chat, clicks[0].message), ("42", None, None))
        self.assertEqual((clicks[0].menu, clicks[0].window, clicks[0].topic_id), ("main", "", None))
        for arguments in (("sidebar", "x"), ("main", ""), ("main", "x" * 65)):
            with self.assertRaises(ValueError):
                self.as_plugin(self.a, lambda: ui.add_menu_item(*arguments, print))
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: ui.add_menu_item("main", "x", print, kinds=["user"]))
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: ui.add_menu_item("chat", "x", print, kinds=["bot"]))

    def test_message_menu_info_has_no_click_handler_and_can_be_removed(self):
        row = self.as_plugin(self.a, lambda: ui.add_menu_info("message", "Сведения", kinds=["chat"]))
        command = self.commands_list()[-1]
        self.assertEqual((command["method"], command["menu"], command["text"], command["kinds"],
                          command["informational"]), ("ui.menu.add", "message", "Сведения", ["chat"], True))
        self.assertNotIn(row.id, self.runtime.widget_rules)
        self.as_plugin(self.a, row.remove)
        self.assertEqual([item["method"] for item in self.commands_list()], ["ui.menu.remove"])
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: ui.add_menu_info("main", "Сведения"))

    def test_message_menu_edits_and_anchor_commands(self):
        clicks = []
        self.as_plugin(self.a, lambda: ui.add_menu_info("message", "Note", after="copy_text"))
        self.as_plugin(self.a, lambda: ui.add_menu_item("message", "Copy", print, before="reply"))
        self.as_plugin(self.a, lambda: ui.modify_menu_item("message", "forward", hide=True))
        edit = self.as_plugin(self.a, lambda: ui.modify_menu_item(
            "message", "reply", text="Reply from template", before="copy_text",
            on_click=clicks.append, kinds=["user"]))
        info, item, hidden, replacement = self.commands_list()
        self.assertEqual((info["anchor"], info["after"], info["informational"]), ("copy_text", True, True))
        self.assertEqual((item["anchor"], item["after"]), ("reply", False))
        self.assertEqual((hidden["target"], hidden["hide"], hidden["text"]), ("forward", True, ""))
        self.assertNotIn(hidden["rule_id"], self.runtime.widget_rules)
        self.assertEqual((replacement["target"], replacement["text"], replacement["anchor"],
                          replacement["after"], replacement["replace"], replacement["kinds"]),
                         ("reply", "Reply from template", "copy_text", False, True, ["user"]))
        value = {"account_id": "42", "window": "33", "chat": self.native_chat()}
        self.event(installation_id=self.a, type="menu_click", rule_id=edit.id, value=value)
        self.assertEqual((clicks[0].menu, clicks[0].window, clicks[0].chat.id), ("message", "33", 777))
        self.as_plugin(self.a, edit.remove)
        self.assertEqual(self.commands_list()[-1]["method"], "ui.menu.remove")
        self.event(installation_id=self.a, type="menu_click", rule_id=edit.id, value=value)
        self.assertEqual(len(clicks), 1)

    def test_invalid_message_menu_edits(self):
        for menu, action, changes in (("profile", "reply", {"hide": True}),
                                     ("message", "unknown", {"hide": True}),
                                     ("message", "reply", {}),
                                     ("message", "reply", {"hide": True, "text": "Reply"}),
                                     ("message", "reply", {"before": "reply"}),
                                     ("message", "reply", {"before": "forward", "after": "edit"})):
            with self.assertRaises(ValueError):
                self.as_plugin(self.a, lambda: ui.modify_menu_item(menu, action, **changes))
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: ui.add_menu_item("main", "Copy", print, after="reply"))

    def test_profile_menu_carries_profile_account_and_unloads_its_handler(self):
        clicks = []
        self.as_plugin(self.a, lambda: ui.add_menu_item("profile", "Профиль", clicks.append, kinds=["user"]))
        command = self.commands_list()[-1]
        self.assertEqual((command["method"], command["menu"]), ("ui.menu.add", "profile"))
        value = {"account_id": "42", "chat": self.native_chat()}
        self.event(installation_id=self.a, type="menu_click", rule_id=command["rule_id"], value=value)
        self.assertEqual((clicks[0].account_id, clicks[0].chat.id, clicks[0].message), ("42", 777, None))
        self.manager.disable(self.a)
        self.event(installation_id=self.a, type="menu_click", rule_id=command["rule_id"], value=value)
        self.assertEqual(len(clicks), 1)

    def test_panel_button_uses_clicked_account_and_checks_owner(self):
        from desktop._runtime import context
        clicks = []
        button = self.as_plugin(self.a, lambda: ui.add_panel_button(
            "chat.top_bar", "★", lambda value: clicks.append((context().installation_id, value)),
            tooltip="Действие в чате", priority=10, width=48))
        command = self.commands_list()[-1]
        self.assertEqual((command["method"], command["panel"], command["installation_id"], command["width"]),
                         ("ui.panel.add", "chat.top_bar", self.a, 48))
        value = {"panel": "chat.top_bar", "account_id": "99", "chat": self.native_chat("99", 888)}
        self.event(installation_id=self.b, type="panel_button_click", rule_id=button.id, value=value)
        self.assertEqual(clicks, [])
        self.event(installation_id=self.a, type="panel_button_click", rule_id=button.id, value=value)
        self.assertEqual((clicks[0][0], clicks[0][1].account_id, clicks[0][1].chat.id, clicks[0][1].panel),
                         (self.a, "99", 888, "chat.top_bar"))
        self.manager.disable(self.a)
        self.event(installation_id=self.a, type="panel_button_click", rule_id=button.id, value=value)
        self.assertEqual(len(clicks), 1)
        with self.assertRaises(ui.ObjectDestroyed):
            button.update(text="Old")

    def test_panel_button_updates_and_drops_disabled_or_hidden_clicks(self):
        clicks = []
        button = self.as_plugin(self.a, lambda: ui.add_panel_button("compose", "+", clicks.append))
        self.commands_list()
        value = {"panel": "compose", "account_id": "42", "chat": self.native_chat()}
        button.update(text="✓", tooltip="Готово", enabled=False, width=64)
        updated = self.commands_list()[-1]
        self.assertEqual((updated["rule_id"], updated["text"], updated["width"], updated["enabled"]),
                         (button.id, "✓", 64, False))
        self.assertNotIn("icon", updated)
        self.event(installation_id=self.a, type="panel_button_click", rule_id=button.id, value=value)
        self.assertEqual(clicks, [])
        button.update(enabled=True)
        button.hide()
        self.event(installation_id=self.a, type="panel_button_click", rule_id=button.id, value=value)
        self.assertEqual(clicks, [])
        button.show()
        self.event(installation_id=self.a, type="panel_button_click", rule_id=button.id, value=value)
        self.assertEqual(len(clicks), 1)
        self.commands_list()
        button.remove()
        button.remove()
        self.assertEqual([item["method"] for item in self.commands_list()], ["ui.panel.remove"])
        self.event(installation_id=self.a, type="panel_button_click", rule_id=button.id, value=value)
        self.assertEqual(len(clicks), 1)
        with self.assertRaises(ui.ObjectDestroyed):
            button.show()

    def test_panel_button_keeps_its_native_icon_when_the_label_changes(self):
        button = self.as_plugin(self.a, lambda: ui.add_panel_button(
            "chat.top_bar", "Notes", lambda _: None, icon="notes"))
        self.assertEqual(self.commands_list()[-1]["icon"], "notes")
        button.update(text="Заметки", tooltip="Заметки")
        updated = self.commands_list()[-1]
        self.assertEqual((updated["icon"], updated["text"]), ("notes", "Заметки"))
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: ui.add_panel_button(
                "compose", "Notes", lambda _: None, icon="notes"))

    def test_panel_buttons_of_same_plugin_installations_are_independent(self):
        other = self.manager.install(str(self.root / "plugin_a.ovyplugin"), separate=True)
        self.manager.enable(other)
        self.owners[other] = self.manager.loaded[other][1]
        first_clicks, second_clicks = [], []
        first = self.as_plugin(self.a, lambda: ui.add_panel_button("compose", "1", first_clicks.append))
        second = self.as_plugin(other, lambda: ui.add_panel_button("compose", "2", second_clicks.append))
        self.assertEqual(self.manager.records[self.a]["plugin_id"], self.manager.records[other]["plugin_id"])
        value = {"panel": "compose", "account_id": "42", "chat": self.native_chat()}
        self.manager.disable(self.a)
        self.event(installation_id=self.a, type="panel_button_click", rule_id=first.id, value=value)
        self.event(installation_id=other, type="panel_button_click", rule_id=second.id, value=value)
        self.assertEqual(first_clicks, [])
        self.assertEqual(len(second_clicks), 1)

    def test_panel_button_scope_and_kind_filters_reject_unrelated_chats(self):
        from desktop.models import chat_from_native
        clicks = []
        button = self.as_plugin(self.a, lambda: ui.add_panel_button(
            "compose", "★", clicks.append, chat=chat_from_native(self.native_chat()), kinds=["chat"]))
        command = self.commands_list()[-1]
        self.assertEqual((command["account_id"], command["chat_id"], command["kinds"]), ("42", "777", ["chat"]))
        for account, chat_id in (("99", 777), ("42", 888)):
            self.event(installation_id=self.a, type="panel_button_click", rule_id=button.id,
                       value={"panel": "compose", "account_id": account, "chat": self.native_chat(account, chat_id)})
        self.assertEqual(clicks, [])
        self.event(installation_id=self.a, type="panel_button_click", rule_id=button.id,
                   value={"panel": "compose", "account_id": "42", "chat": {**self.native_chat(), "kind": "user"}})
        self.assertEqual(clicks, [])
        self.event(installation_id=self.a, type="panel_button_click", rule_id=button.id,
                   value={"panel": "compose", "account_id": "42", "chat": self.native_chat()})
        self.assertEqual(len(clicks), 1)

    def test_panel_button_validates_before_queuing_and_keeps_previous_state(self):
        button = self.as_plugin(self.a, lambda: ui.add_panel_button("compose", "★", print))
        self.commands_list()
        for changes in ({"width": 0}, {"width": True}, {"enabled": 1}, {"priority": 10001}, {"text": "x" * 33}):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                button.update(**changes)
        self.assertEqual(self.commands_list(), [])
        for changes in ({"panel": "settings"}, {"kinds": "user"}, {"kinds": ["bot"]}, {"visible": 1}):
            parameters = {"panel": "compose", "text": "★", "callback": print, **changes}
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                self.as_plugin(self.a, lambda: ui.add_panel_button(**parameters))
        self.assertEqual(self.commands_list(), [])

    def test_async_panel_callback_keeps_its_plugin_context(self):
        from desktop._runtime import context
        done, owners = threading.Event(), []

        async def clicked(value):
            import asyncio
            await asyncio.sleep(0)
            owners.append((context().installation_id, value.account_id))
            done.set()

        button = self.as_plugin(self.a, lambda: ui.add_panel_button("compose", "★", clicked))
        self.event(installation_id=self.a, type="panel_button_click", rule_id=button.id,
                   value={"panel": "compose", "account_id": "42", "chat": self.native_chat()})
        self.assertTrue(done.wait(timeout=2))
        self.assertEqual(owners, [(self.a, "42")])

    def test_menus_example_registers_its_items(self):
        plugin_id = self.manager.install(str(ROOT / "tools/ovygram/examples/menus.ovyplugin"))
        self.manager.enable(plugin_id)
        menus = [item["menu"] for item in self.commands_list() if item["method"] == "ui.menu.add"]
        self.assertEqual(menus, ["main", "chat", "profile", "message", "message"])
        self.manager.disable(plugin_id)
        self.assertIn("ui.close_plugin", [item["method"] for item in self.commands_list()])

    def test_section_is_shown_and_closed_by_the_window(self):
        closed = []
        section = self.as_plugin(self.a, lambda: ui.Section(
            ui.Column(ui.Text("x")), title="Страница", on_close=lambda: closed.append(True)).show())
        command = self.commands_list()[-1]
        self.assertEqual((command["method"], command["kind"], command["title"]),
                         ("ui.show", "section", "Страница"))
        # The window history dropped the section.
        self.event(installation_id=self.a, object_id=section.id, type="closed")
        self.assertTrue(section.closed)
        self.assertEqual(closed, [True])
        with self.assertRaises(ui.ObjectDestroyed):
            section.update(section.content.children[0], text="y")

    def test_section_example_opens_from_the_main_menu(self):
        plugin_id = self.manager.install(str(ROOT / "tools/ovygram/examples/section.ovyplugin"))
        self.manager.enable(plugin_id)
        menus = [item for item in self.commands_list() if item["method"] == "ui.menu.add"]
        self.assertEqual([item["menu"] for item in menus], ["main"])

    def test_native_window_events_and_signals(self):
        from desktop import native
        windows, titles = [], []
        watch = self.as_plugin(self.a, lambda: native.on_window(windows.append))
        command = self.commands_list()[-1]
        self.assertEqual((command["method"], command["enabled"]), ("ui.native.windows", True))
        event = {"event": "shown", "handle": "5", "cls": "Ui::PopupMenu", "kind": "popup", "title": ""}
        self.event(installation_id=self.a, type="native_window", rule_id=command["rule_id"], value=event)
        self.assertEqual(windows, [event])
        connection = self.as_plugin(self.a, lambda: native.connect(
            {"handle": "7"}, "windowTitleChanged", titles.append))
        command = self.commands_list()[-1]
        self.assertEqual((command["method"], command["handle"], command["signal"]),
                         ("ui.native.connect", "7", "windowTitleChanged"))
        self.event(installation_id=self.a, type="native_signal", rule_id=command["rule_id"],
                   value=["Telegram (3)"])
        self.assertEqual(titles, ["Telegram (3)"])
        self.as_plugin(self.a, watch.remove)
        self.as_plugin(self.a, connection.remove)
        self.assertEqual([item["method"] for item in self.commands_list()],
                         ["ui.native.disconnect", "ui.native.disconnect"])

    def test_native_invoke_sends_a_request(self):
        from desktop import native
        future = self.runtime.schedule(self.owners[self.a],
                                       native.invoke("12", "setWindowTitle", "x"))
        request = self.wait_for("native.invoke")[0]
        self.assertEqual((request["handle"], request["name"], request["args"]),
                         ("12", "setWindowTitle", ["x"]))
        self.runtime.complete({"id": request["id"], "result": None})
        self.assertIsNone(future.result(timeout=2))

    def test_native_example_watches_windows(self):
        plugin_id = self.manager.install(str(ROOT / "tools/ovygram/examples/native_events.ovyplugin"))
        self.manager.enable(plugin_id)
        methods = {item["method"] for item in self.commands_list()}
        self.assertTrue({"ui.native.windows", "ui.keys.add"} <= methods)
        self.manager.disable(plugin_id)

    def load_math(self):
        plugin_id = self.manager.install(str(ROOT / "tools/ovygram/examples/math_autocomplete.ovyplugin"))
        self.manager.enable(plugin_id)
        watch = [item for item in self.commands_list() if item["method"] == "ui.compose.watch"]
        self.assertEqual(len(watch), 1)
        instance = self.manager.loaded[plugin_id][0]
        return plugin_id, instance, watch[0]["rule_id"]

    def change(self, plugin_id, rule_id, text, cursor, selection=None):
        start, end = selection or (cursor, cursor)
        self.event(installation_id=plugin_id, type="compose_changed", rule_id=rule_id,
                   value={"text": text, "cursor": cursor, "selection_start": start, "selection_end": end})

    def answer_state(self, text, cursor, selection=None):
        start, end = selection or (cursor, cursor)
        while True:
            request = self.commands.get(timeout=2)
            if request["method"] == "compose.get_state":
                break
        self.runtime.complete({"id": request["id"], "result": {
            "text": text, "cursor": cursor, "selection_start": start, "selection_end": end}})

    def wait_for(self, method):
        for _ in range(200):
            items = [item for item in self.commands_list() if item["method"] == method]
            if items:
                return items
            __import__("time").sleep(0.01)
        self.fail(f"{method} was not sent")

    def test_math_evaluation(self):
        namespace = {}
        source = (ROOT / "tools/ovygram/examples/math_autocomplete.ovyplugin").read_text(encoding="utf-8")
        exec(compile(source.split("class MathAutocompletePlugin")[0].replace(
            "from base_plugin import BasePlugin\nfrom desktop import ui\n", ""), "math", "exec"), namespace)
        evaluate = namespace["evaluate"]
        self.assertEqual(evaluate("1+3"), "4")
        self.assertEqual(evaluate("2*(3+4)"), "14")
        self.assertEqual(evaluate("7/2"), "3.5")
        self.assertEqual(evaluate("1,5*2"), "3")
        self.assertEqual(evaluate("-2**3"), "-8")
        for bad in ("5", "__import__('os')", "2**1000", "a+1"):
            with self.assertRaises((ValueError, SyntaxError)):
                evaluate(bad)

    def test_math_suggestion_accept_and_backspace(self):
        plugin_id, instance, rule_id = self.load_math()
        self.change(plugin_id, rule_id, "1+3=", 4)
        sent = self.commands_list()
        replace = [item for item in sent if item["method"] == "ui.compose.replace"][0]
        self.assertEqual((replace["start"], replace["end"], replace["text"], replace["select"]), (4, 4, "4", True))
        space = [item for item in sent if item["method"] == "ui.keys.add"][0]
        self.assertEqual((space["sequence"], space["element"], space["replace"]), ("Space", "compose.field", True))
        # The client doesn't report the plugin's own edits back.
        self.assertEqual(instance.suggestion, (4, 5))
        self.event(installation_id=plugin_id, type="key", rule_id=space["rule_id"])
        self.answer_state("1+3=4", 5, (4, 5))
        accept = self.wait_for("ui.compose.replace")[0]
        self.assertEqual((accept["start"], accept["end"], accept["text"]), (5, 5, " "))
        self.assertEqual(instance.accepted, (4, 6))
        backspace = [item for item in self.commands_list() if item["method"] == "ui.keys.add"]
        self.assertIsNotNone(instance.backspace_rule)
        self.event(installation_id=plugin_id, type="key", rule_id=instance.backspace_rule.id)
        self.answer_state("1+3=4 ", 6)
        removal = self.wait_for("ui.compose.replace")[0]
        self.assertEqual((removal["start"], removal["end"], removal["text"]), (4, 6, ""))
        self.assertNotIn(plugin_id, self.manager.errors)

    def test_math_suggestion_dropped_by_typing(self):
        plugin_id, instance, rule_id = self.load_math()
        self.change(plugin_id, rule_id, "2*5=", 4)
        self.assertEqual(instance.suggestion, (4, 6))
        self.change(plugin_id, rule_id, "2*5=x", 5)  # A typed char replaced the selection.
        self.assertIsNone(instance.suggestion)
        self.assertIn("ui.widgets.unrule", [item["method"] for item in self.commands_list()])

    def test_lock_chat_handle_opens_its_own_rule_until_removed(self):
        from desktop.models import chat_from_native
        chat = chat_from_native(self.native_chat("42", 777))
        gate = self.as_plugin(self.a, lambda: ui.lock_chat(chat))
        command, = self.commands_list()
        self.assertTrue(command["locked"])
        self.assertEqual(command["chat_ids"], ["777"])
        self.as_plugin(self.a, lambda: gate.open(window="w1"))
        self.as_plugin(self.a, gate.remove)
        self.as_plugin(self.a, gate.open)
        opened, removed = self.commands_list()
        self.assertEqual((opened["method"], opened["window"]), ("ui.chat_list.open", "w1"))
        self.assertEqual(removed["method"], "ui.chat_list.unhide")
        for action in (opened, removed):
            self.assertEqual(action["rule_id"], command["rule_id"])

    def test_hide_chats_and_message_decorations(self):
        from desktop.models import chat_from_native
        first = chat_from_native(self.native_chat("42", 777))
        second = chat_from_native(self.native_chat("43", 5))
        hidden = self.as_plugin(self.a, lambda: ui.hide_chats([first, second]))
        sent = sorted((item["account_id"], tuple(item["chat_ids"])) for item in self.commands_list())
        self.assertEqual(sent, [("42", ("777",)), ("43", ("5",))])
        self.as_plugin(self.a, hidden.remove)
        self.assertEqual({item["method"] for item in self.commands_list()}, {"ui.chat_list.unhide"})
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: ui.hide_chats([]))
        message = Message("42", 9, 777, "text", 0, False)
        mark = self.as_plugin(self.a, lambda: ui.decorate_message(
            message, [ui.text(-58, 16, "★", "#ff9800")], background="#22ff9800"))
        command = self.commands_list()[-1]
        self.assertEqual((command["method"], command["chat_id"], command["message_id"]),
                         ("ui.message_decoration.set", "777", 9))
        self.as_plugin(self.a, mark.remove)
        self.assertEqual(self.commands_list()[-1]["method"], "ui.message_decoration.remove")

    def test_editor_commands_include_the_exact_account_chat_and_snapshot(self):
        from desktop.models import chat_from_native

        owner = self.owners[self.a]
        chat = chat_from_native(self.native_chat("43", 777))
        future = self.runtime.schedule(owner, ui.editor_snapshot(chat, kind="album"))
        request = self.wait_for("compose.snapshot")[0]
        self.assertEqual((request["account_id"], request["chat_id"], request["kind"]),
                         ("43", "777", "album"))
        snapshot = {"field": "17", "account_id": "43", "chat_id": "777",
                    "kind": "album", "revision": 3, "text": "🙂",
                    "selection": [2, 2], "files": [{"name": "a"}, {"name": "b"}]}
        self.runtime.complete({"id": request["id"], "result": snapshot})
        observed = future.result(timeout=2)
        operations = (
            (ui.reorder_attachments(observed, [1, 0]), "album_order", {"order": [1, 0]}),
            (ui.set_attachment_caption(observed, 1, "caption"), "album_caption",
             {"index": 1, "caption": "caption"}),
            (ui.choose_attachments(observed), "attachments", {}),
            (ui.set_draft(observed, "🙂", [{"offset": 0, "length": 2, "id": "**"}]),
             "text", {"tags": [{"offset": 0, "length": 2, "id": "**"}]}),
            (ui.suggest_draft(observed, "suggestion"), "suggestion", {"text": "suggestion"}),
        )
        for coroutine, operation, parameters in operations:
            future = self.runtime.schedule(owner, coroutine)
            request = self.wait_for("compose.apply")[0]
            self.assertEqual(request["installation_id"], self.a)
            self.assertEqual(request["expected"], snapshot)
            self.assertEqual(request["op"], operation)
            for key, value in parameters.items():
                self.assertEqual(request[key], value)
            self.runtime.complete({"id": request["id"], "result": True})
            self.assertTrue(future.result(timeout=2))

    def test_chat_and_message_footers_send_explicit_height(self):
        from desktop.models import chat_from_native

        chat = chat_from_native(self.native_chat("42", 777))
        message = Message("42", 9, 777, "text", 0, False)
        self.as_plugin(self.a, lambda: ui.decorate_chat(chat, footer_height=24))
        self.as_plugin(self.a, lambda: ui.decorate_message(message, footer_height=16))
        self.assertEqual([command["footer_height"] for command in self.commands_list()], [24, 16])
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: ui.decorate_chat("*", account="42", footer_height=24))
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: ui.decorate_message(message, footer_height=257))

    def test_highlight_example(self):
        plugin_id = self.manager.install(str(ROOT / "tools/ovygram/examples/highlight.ovyplugin"))
        self.manager.enable(plugin_id)
        self.commands_list()
        self.runtime.emit("new_message", Event("42", Message("42", 3, 777, "Привет, Ovygram!", 0, False)))
        self.runtime.emit("new_message", Event("42", Message("42", 4, 777, "без слова", 0, False)))
        sent = [item for item in self.commands_list() if item["method"] == "ui.message_decoration.set"]
        self.assertEqual([item["message_id"] for item in sent], [3])
        self.assertNotIn(plugin_id, self.manager.errors)

    def test_dynamic_menu_provider_adds_edits_and_dispatches_clicks(self):
        clicks = []
        captured_builders = []

        def build(ctx, menu):
            captured_builders.append(menu)
            if ctx.message and ctx.message.edited:
                menu.add_item("Compare edits", lambda click_ctx: clicks.append(("item", click_ctx.message.id)),
                              after="copy_text")
                menu.add_info(f"Edited at {ctx.message.edit_date}")
                menu.add_submenu("Tools", [
                    ("First", lambda click_ctx: clicks.append(("sub0", click_ctx.message.text))),
                    ("Second", lambda click_ctx: clicks.append(("sub1", click_ctx.menu))),
                ])
                menu.modify_item("reply", text="Reply edited",
                                 on_click=lambda click_ctx: clicks.append(("reply", click_ctx.message.edited)))
                menu.hide_item("forward")

        rule = self.as_plugin(self.a, lambda: ui.on_menu_open("message", build, kinds=["user"]))
        command = self.commands_list()[-1]
        self.assertEqual((command["method"], command["menu"], command["provider"], command["kinds"]),
                         ("ui.menu.add", "message", True, ["user"]))

        unedited_value = {
            "account_id": "42", "chat": self.native_chat(),
            "message": {"account_id": "42", "id": "10", "chat_id": "777", "text": "plain",
                        "date": 100, "outgoing": False},
        }
        empty = self.manager.menu_open({
            "menu": "message", "menu_id": "1", "rules": [rule.id], "value": unedited_value,
        })
        self.assertEqual(empty, {"entries": {}})

        # Builder is frozen after on_menu_open returns.
        with self.assertRaises(RuntimeError):
            captured_builders[-1].add_info("late")

        edited_value = {
            "account_id": "42", "chat": self.native_chat(),
            "message": {"account_id": "42", "id": "11", "chat_id": "777", "text": "changed",
                        "date": 100, "edit_date": 200, "outgoing": False},
        }
        opened = self.manager.menu_open({
            "menu": "message", "menu_id": "2", "rules": [rule.id], "value": edited_value,
        })
        entries = opened["entries"][rule.id]
        self.assertEqual(len(entries), 5)
        self.assertEqual((entries[0]["text"], entries[0]["anchor"], entries[0]["after"]),
                         ("Compare edits", "copy_text", True))
        self.assertEqual((entries[1]["text"], entries[1]["informational"]), ("Edited at 200", True))
        self.assertEqual((entries[2]["text"], entries[2]["submenu"]), ("Tools", ["First", "Second"]))
        self.assertEqual((entries[3]["target"], entries[3]["text"], entries[3]["replace"]),
                         ("reply", "Reply edited", True))
        self.assertEqual((entries[4]["target"], entries[4]["hide"]), ("forward", True))

        self.event(installation_id=self.a, type="menu_dynamic_click", rule_id=rule.id,
                   value={**edited_value, "menu_id": "2", "action_id": entries[0]["action_id"]})
        self.event(installation_id=self.a, type="menu_dynamic_click", rule_id=rule.id,
                   value={**edited_value, "menu_id": "2", "action_id": entries[2]["action_id"], "submenu_index": 1})
        self.event(installation_id=self.a, type="menu_dynamic_click", rule_id=rule.id,
                   value={**edited_value, "menu_id": "2", "action_id": entries[3]["action_id"]})
        # Wrong installation ID cannot trigger plugin A's dynamic action.
        self.event(installation_id=self.b, type="menu_dynamic_click", rule_id=rule.id,
                   value={**edited_value, "menu_id": "2", "action_id": entries[0]["action_id"]})
        self.assertEqual(clicks, [("item", 11), ("sub1", "message"), ("reply", True)])

        # Unloading clears stored dynamic menu callbacks.
        self.manager.disable(self.a)
        self.event(installation_id=self.a, type="menu_dynamic_click", rule_id=rule.id,
                   value={**edited_value, "menu_id": "2", "action_id": entries[0]["action_id"]})
        self.assertEqual(len(clicks), 3)

    def test_dynamic_menu_provider_validation_and_error_isolation(self):
        async def async_handler(_ctx, _menu):
            return None

        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: ui.on_menu_open("main", lambda _c, _m: None))
        with self.assertRaises(TypeError):
            self.as_plugin(self.a, lambda: ui.on_menu_open("message", async_handler))
        with self.assertRaises(ValueError):
            self.as_plugin(self.a, lambda: ui.on_menu_open("chat", lambda _c, _m: None, when="text_selected"))

        def broken(_ctx, _menu):
            raise RuntimeError("boom")

        def healthy(_ctx, menu):
            menu.add_item("OK", lambda _c: None)

        bad_rule = self.as_plugin(self.a, lambda: ui.on_menu_open("message", broken))
        good_rule = self.as_plugin(self.b, lambda: ui.on_menu_open("message", healthy))
        result = self.manager.menu_open({
            "menu": "message", "menu_id": "9", "rules": [bad_rule.id, good_rule.id],
            "value": {"account_id": "42", "chat": self.native_chat()},
        })
        self.assertNotIn(bad_rule.id, result["entries"])
        self.assertEqual(result["entries"][good_rule.id][0]["text"], "OK")
        self.assertIn(self.a, self.manager.errors)
        self.assertNotIn(self.b, self.manager.errors)

    def test_on_menu_open_callback_error_is_localized(self):
        import ovygram_i18n
        previous = ovygram_i18n.get_language()
        try:
            ovygram_i18n.set_language("en")
            with self.assertRaises(TypeError) as en_err:
                self.as_plugin(self.a, lambda: ui.on_menu_open("message", 123))
            self.assertIn("callback must be callable", str(en_err.exception))

            ovygram_i18n.set_language("ru")
            with self.assertRaises(TypeError) as ru_err:
                self.as_plugin(self.a, lambda: ui.on_menu_open("message", 123))
            self.assertIn("callback должен быть функцией", str(ru_err.exception))
        finally:
            ovygram_i18n.set_language(previous)


if __name__ == "__main__":
    unittest.main()
