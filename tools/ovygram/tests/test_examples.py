"""Every example plugin must import, load and register what it promises,
localize cleanly in EN and RU, and never touch the network in tests."""

import io
from pathlib import Path
import queue
import sys
import tempfile
import time
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "Telegram/PluginSDK"))

import ovygram_i18n
from ovygram_package import SDK_VERSION
from ovygram_runtime import InProcessManager as Manager, plugin_metadata

EXAMPLES = ROOT / "tools/ovygram/examples"


def example_namespace(name):
    """The module-level code of an example, without running its imports of
    the client-only SDK parts."""
    source = (EXAMPLES / name).read_text(encoding="utf-8")
    namespace = {"__name__": "example"}
    exec(compile(source, name, "exec"), namespace)
    return namespace


def offline(*arguments, **keywords):
    raise OSError("network disabled in tests")


class ExampleTests(unittest.TestCase):
    def setUp(self):
        self.addCleanup(ovygram_i18n.set_language, "en", "")
        ovygram_i18n.set_language("en", "")

    def test_edit_history_is_scoped_and_forgets_deleted_or_protected_messages(self):
        from collections import OrderedDict
        from types import SimpleNamespace
        ns = example_namespace("edit_diff.ovyplugin")
        plugin = ns["EditDiff"].__new__(ns["EditDiff"])
        plugin.versions = OrderedDict()
        message = SimpleNamespace(chat_id=1, id=2, raw=None, text="кот")
        event = SimpleNamespace(account_id="a", chat_id=1, message=message, message_ids=(2,))
        plugin.observe(event)
        event.account_id = "b"
        for message.text in ("кот", "котик", "котик", "котёнок"):
            plugin.observe(event)
        pair = plugin.versions[("b", 1, 2)]
        self.assertEqual(pair, ("котик", "котёнок"))
        self.assertEqual(list(ns["changes"](*pair)),
                         [("− ", "котик", "attention"), ("+ ", "котёнок", "positive")])
        plugin.deleted(event)
        self.assertEqual(list(plugin.versions), [("a", 1, 2)])
        event.account_id = "a"
        message.raw = SimpleNamespace(noforwards=True)
        plugin.observe(event)
        self.assertFalse(plugin.versions)

    def test_every_example_has_supported_localized_metadata_and_readme_entry(self):
        readme = (EXAMPLES / "README.md").read_text(encoding="utf-8")
        examples = sorted(EXAMPLES.glob("*.ovyplugin"))
        self.assertGreaterEqual(len(examples), 28)
        for path in examples:
            with self.subTest(example=path.name):
                metadata = plugin_metadata(path.read_bytes(), path.name)
                self.assertEqual(metadata["platform"], "desktop")
                self.assertIn(metadata["sdk"], range(5, SDK_VERSION + 1))
                self.assertEqual(metadata["author"], "Ovygram")
                self.assertIn("en", metadata["name_i18n"])
                self.assertIn("ru", metadata["name_i18n"])
                self.assertIn("en", metadata["description_i18n"])
                self.assertIn("ru", metadata["description_i18n"])
                self.assertIn(f"({path.name})", readme)
                compile(path.read_text(encoding="utf-8"), path.name, "exec")

    def test_examples_without_libraries_load_offline_in_en_and_ru(self):
        expected = {
            "quick_save.ovyplugin": {"ui.menu.add"},
            "edit_diff.ovyplugin": {"ui.menu.add"},
            "account_events.ovyplugin": set(),
            "away_reply.ovyplugin": {"ui.menu.add"},
            "chat_bar.ovyplugin": set(),
            "chat_stats.ovyplugin": {"ui.menu.add"},
            "chat_style.ovyplugin": {"ui.element.hide", "ui.keys.add"},
            "clean_links.ovyplugin": set(),
            "currency_rates.ovyplugin": {"ui.menu.add"},
            "highlight.ovyplugin": {"ui.keys.add"},
            "lifecycle.ovyplugin": set(),
            "math_autocomplete.ovyplugin": {"ui.compose.watch"},
            "media_transfer.ovyplugin": {"ui.menu.add"},
            "menus.ovyplugin": {"ui.menu.add"},
            "native_events.ovyplugin": {"ui.native.windows", "ui.keys.add"},
            "native_settings.ovyplugin": {"ui.menu.add"},
            "note_draft.ovyplugin": {"ui.menu.add"},
            "notification_filter.ovyplugin": {"ui.notification.add"},
            "panel_buttons.ovyplugin": {"ui.panel.add"},
            "quick_actions.ovyplugin": {"actions.register"},
            "reminders.ovyplugin": {"ui.menu.add"},
            "rpc_hooks.ovyplugin": set(),
            "rss_feed.ovyplugin": set(),
            "search_links.ovyplugin": {"ui.panel.add"},
            "section.ovyplugin": {"ui.menu.add"},
            "selection_menu.ovyplugin": {"ui.menu.add"},
            "settings_button.ovyplugin": {"ui.widgets.rule"},
            "shared_files.ovyplugin": {"ui.menu.add"},
            "text_hooks.ovyplugin": set(),
            "top_bar.ovyplugin": {"ui.element.hide"},
            "ui_widgets.ovyplugin": {"ui.show"},
            "widget_inspector.ovyplugin": {"ui.keys.add"},
            "wiki_summary.ovyplugin": {"ui.menu.add"},
        }
        # Ensure every dependency-free example is covered here.
        no_deps = {
            path.name for path in EXAMPLES.glob("*.ovyplugin")
            if not plugin_metadata(path.read_bytes(), path.name)["requirements"]
        }
        self.assertEqual(set(expected), no_deps)

        menu_texts = {"en": {}, "ru": {}}
        for lang in ("en", "ru"):
            ovygram_i18n.set_language(lang, "")
            with tempfile.TemporaryDirectory() as directory, \
                    mock.patch("urllib.request.urlopen", offline):
                manager = Manager(Path(directory) / "profile")
                commands = queue.Queue()
                manager.runtime.sender = commands.put
                manager.runtime.ready.set()
                try:
                    for name, methods in expected.items():
                        with self.subTest(example=name, lang=lang):
                            plugin_id = manager.install(str(EXAMPLES / name))
                            manager.enable(plugin_id)
                            self.assertIn(plugin_id, manager.loaded, manager.errors.get(plugin_id))
                            # Settings declaration must succeed for both EN and RU.
                            manager.settings(plugin_id)
                            # The first feed check finishes while the network is
                            # still patched out (timers stay, they never finish).
                            instance = manager.loaded[plugin_id][0]
                            for _ in range(300):
                                if not getattr(instance, "checking", False):
                                    break
                                time.sleep(0.01)
                            # Allow brief async startup tasks (e.g. quick_actions) to emit commands.
                            if "actions.register" in methods:
                                time.sleep(0.05)
                            sent = set()
                            menus = []
                            while not commands.empty():
                                cmd = commands.get_nowait()
                                sent.add(cmd.get("method"))
                                if cmd.get("method") == "ui.menu.add":
                                    menus.append(cmd.get("text"))
                            if menus:
                                menu_texts[lang][name] = menus
                            self.assertTrue(methods <= sent, f"{name} ({lang}): {sent}")
                            manager.disable(plugin_id)
                            self.assertNotIn(plugin_id, manager.loaded)
                finally:
                    manager.shutdown()
        # Every plugin that registers menus must localize them differently in EN vs RU.
        for name, en_menus in menu_texts["en"].items():
            with self.subTest(localized_menu=name):
                self.assertNotEqual(en_menus, menu_texts["ru"][name])

    def test_clean_links_keeps_meaningful_parameters(self):
        clean = example_namespace("clean_links.ovyplugin")["clean_text"]
        self.assertEqual(clean("see https://x.com/a?utm_source=tg&id=5."), "see https://x.com/a?id=5.")
        self.assertEqual(clean("https://youtu.be/abc?si=XYZ"), "https://youtu.be/abc")
        self.assertEqual(clean("(https://a.b/c?q=1&fbclid=z)"), "(https://a.b/c?q=1)")
        self.assertEqual(clean("no links here"), "no links here")

    def test_rss_parses_rss_and_atom(self):
        fetch = example_namespace("rss_feed.ovyplugin")["fetch_items"]
        rss = (b"<rss><channel><item><title>One</title><link>https://a/1</link>"
               b"<guid>g1</guid></item></channel></rss>")
        atom = (b'<feed xmlns="http://www.w3.org/2005/Atom"><entry><id>e1</id>'
                b'<title>Two</title><link href="https://a/2"/></entry></feed>')
        for data, item in ((rss, ("g1", "One", "https://a/1")), (atom, ("e1", "Two", "https://a/2"))):
            with mock.patch("urllib.request.urlopen", return_value=io.BytesIO(data)):
                self.assertEqual(fetch("https://feed"), [item])

    def test_chat_stats_chart_scales_bars(self):
        namespace = example_namespace("chat_stats.ovyplugin")
        commands, height = namespace["bar_chart"]([("Alice", 10), ("Bob", 5)])
        bars = [command for command in commands if command["op"] == "rect"]
        self.assertEqual(len(bars), 2)
        self.assertGreater(bars[0]["width"], bars[1]["width"])
        self.assertLessEqual(height, namespace["BARS_HEIGHT"])

    def test_math_autocomplete_evaluates_safely(self):
        evaluate = example_namespace("math_autocomplete.ovyplugin")["evaluate"]
        self.assertEqual(evaluate("1+3"), "4")
        self.assertEqual(evaluate("(10 - 2.5) * 2"), "15")
        with self.assertRaises(ValueError):
            evaluate("42")
        with self.assertRaises(ValueError):
            evaluate("2**100")

    def test_examples_with_pypi_libraries_localize_with_mocked_imports(self):
        class FakeSession:
            def __init__(self):
                self.headers = {}

        fake_requests = type(sys)("requests")
        fake_requests.Session = FakeSession
        fake_requests.RequestException = OSError
        fake_qrcode = type(sys)("qrcode")
        fake_qrcode.make = mock.MagicMock()

        import json
        chat_ctx = {"account_id": "1", "chat_id": "1", "kind": "user"}
        with mock.patch.dict(sys.modules, {"requests": fake_requests, "qrcode": fake_qrcode}):
            weather_titles = {}
            qr_menus = {}
            for lang in ("en", "ru"):
                ovygram_i18n.set_language(lang, "")
                with tempfile.TemporaryDirectory() as directory:
                    manager = Manager(Path(directory) / "profile")
                    commands = queue.Queue()
                    manager.runtime.sender = commands.put
                    manager.runtime.ready.set()
                    try:
                        weather_id = manager.install(str(EXAMPLES / "weather.ovyplugin"))
                        qr_id = manager.install(str(EXAMPLES / "qr_code.ovyplugin"))
                        with mock.patch.object(manager.dependencies, "satisfied", return_value=True):
                            manager.enable(weather_id)
                            manager.enable(qr_id)
                        self.assertIn(weather_id, manager.loaded, manager.errors.get(weather_id))
                        self.assertIn(qr_id, manager.loaded, manager.errors.get(qr_id))

                        view = json.loads(manager.dispatch(json.dumps({
                            "action": "commands_input",
                            "text": "/",
                            "cursor": 1,
                            "context": chat_ctx,
                        })))["result"]
                        weather_titles[lang] = {
                            item["title"]: (item.get("hint"), item.get("description"))
                            for item in view["items"]
                        }
                        self.assertEqual(set(weather_titles[lang]), {"/weather", "/погода"})

                        menus = []
                        while not commands.empty():
                            cmd = commands.get_nowait()
                            if cmd.get("method") == "ui.menu.add":
                                menus.append(cmd.get("text"))
                        self.assertTrue(menus)
                        qr_menus[lang] = menus

                        manager.disable(weather_id)
                        manager.disable(qr_id)
                    finally:
                        manager.shutdown()
            self.assertNotEqual(weather_titles["en"], weather_titles["ru"])
            self.assertNotEqual(qr_menus["en"], qr_menus["ru"])

    def test_language_changed_updates_registered_menus(self):
        import json
        ovygram_i18n.set_language("en", "")
        with tempfile.TemporaryDirectory() as directory:
            manager = Manager(Path(directory) / "profile")
            commands = queue.Queue()
            manager.runtime.sender = commands.put
            manager.runtime.ready.set()
            try:
                plugin_id = manager.install(str(EXAMPLES / "menus.ovyplugin"))
                manager.enable(plugin_id)
                en_menus = []
                while not commands.empty():
                    cmd = commands.get_nowait()
                    if cmd.get("method") == "ui.menu.add":
                        en_menus.append((cmd.get("menu"), cmd.get("text")))
                self.assertEqual({menu for menu, _ in en_menus}, {"main", "chat", "profile", "message"})

                manager.dispatch(json.dumps({
                    "action": "set_language",
                    "language": "ru",
                    "base_language": "",
                }))
                manager.dispatch(json.dumps({
                    "action": "client_event",
                    "event": {
                        "point": "language_changed",
                        "account_id": "",
                        "details": {"language": "ru", "base_language": "", "ui_language": "ru"},
                    },
                }))
                ru_menus = []
                while not commands.empty():
                    cmd = commands.get_nowait()
                    if cmd.get("method") == "ui.menu.add":
                        ru_menus.append((cmd.get("menu"), cmd.get("text")))
                self.assertEqual({menu for menu, _ in ru_menus}, {"main", "chat", "profile", "message"})
                self.assertNotEqual(en_menus, ru_menus)
                manager.disable(plugin_id)
            finally:
                manager.shutdown()


if __name__ == "__main__":
    unittest.main()
