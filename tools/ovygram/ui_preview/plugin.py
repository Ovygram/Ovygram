"""Run a Desktop SDK preview with an isolated plugin host and fake client data."""

import json
import os
from pathlib import Path
import queue
import select
import shutil
import sys
from tempfile import TemporaryDirectory

SDK = Path(__file__).resolve().parents[3] / "Telegram/PluginSDK"
sys.path.insert(0, str(SDK))

from ovygram_hosts import ProcessHost
from ovygram_runtime import Manager

ACCOUNT = {"id": "1", "user_id": 1, "name": "Тестовый аккаунт", "active": True, "test_mode": True}
SAMPLE_REPLIES = {"accounts": [ACCOUNT], "current_chat": None, "compose.get_text": "",
                  "compose.get_state": None, "ui.get_widgets": []}
MESSAGE_MENU_CONTEXT = {"account_id": "1", "window": "1", "topic_id": 7,
                        "message": {"account_id": "1", "chat_id": "777", "id": "9",
                                    "text": "Sample message", "date": 0, "outgoing": False}}


def send(message):
    print(json.dumps(message, ensure_ascii=False), flush=True)


def stage_dependencies(manager, requirements, folder):
    if not requirements:
        return
    if not folder or not Path(folder).is_dir():
        raise ValueError("Подготовьте библиотеки плагина и передайте каталог через --dependencies.")
    target = manager.dependencies.root / "preview"
    shutil.copytree(folder, target, symlinks=True)
    manager.dependencies.state.update(active=target.name, requirements=requirements)
    manager.dependencies.save()


def run(path, selected_menu, selected_setting, dependencies, language="en", scenario=""):
    with TemporaryDirectory(prefix="ovygram-ui-preview-") as temporary:
        manager = Manager(Path(temporary) / "profile", defer_start=True,
                          host=lambda owner: ProcessHost(owner, allow_network=False))
        try:
            manager.set_language(language)
            commands = queue.SimpleQueue()
            manager.sender = commands.put
            manager.set_client_ready(True)
            identity = manager.install(path)
            version = manager.records[identity]["current"]
            stage_dependencies(manager, version["metadata"]["requirements"], dependencies)
            manager.enable(identity)
            fields = manager.settings(identity)
            main_menu = {}
            message_menu = {}
            option_requests = {}

            def deliver():
                while not commands.empty():
                    command = commands.get()
                    method = command.get("method")
                    if method == "ui.menu.add" and command.get("menu") == "main":
                        main_menu[command["text"]] = command["rule_id"]
                    elif method == "ui.menu.add" and command.get("menu") == "message":
                        if not command["kinds"] or "user" in command["kinds"]:
                            message_menu[command["rule_id"]] = command
                    elif method == "ui.menu.remove":
                        message_menu.pop(command["rule_id"], None)
                        for label, rule_id in list(main_menu.items()):
                            if rule_id == command["rule_id"]:
                                del main_menu[label]
                    elif method == "ui.settings.open":
                        send({"method": "preview.settings", "plugin": {**manager.describe(identity), "loaded": True},
                              "fields": manager.settings(identity), "focus_field": command.get("field", "")})
                    elif method in {"ui.show", "ui.update", "ui.close", "ui.clipboard", "ui.menu.info"}:
                        send(command)
                    elif method == "python_ui":
                        manager.forward("execute_ui", None, call_id=command["call_id"])
                        manager.forward("complete", None, request={"id": command["id"], "result": None})
                    elif not method.startswith("ui.") or method.startswith("compose."):
                        reply = {"id": command["id"]}
                        if method == "pick_chats":
                            from desktop import tl
                            import base64
                            reply["result"] = [{"id": "32", "name": "Alex", "kind": "user", "account_id": "1",
                                                "input_peer": base64.b64encode(tl.encode(
                                                    tl.inputPeerUser(user_id=32, access_hash=1))).decode("ascii")}]
                        elif method in SAMPLE_REPLIES:
                            reply["result"] = SAMPLE_REPLIES[method]
                        else:
                            reply["error"] = {"name": "PREVIEW_OFFLINE",
                                              "description": "Only sample data is available in preview."}
                        manager.forward("complete", None, request=reply)

            deliver()
            if selected_menu:
                if selected_menu not in main_menu:
                    raise ValueError(f"Menu item '{selected_menu}' not found. Available: {', '.join(main_menu) or '—'}.")
                manager.forward("ui_event", None, event={
                    "type": "menu_click", "installation_id": identity, "rule_id": main_menu[selected_menu],
                    "value": {"account_id": ACCOUNT["id"]},
                })
            elif selected_setting:
                action = next((item["action_id"] for item in fields
                               if item.get("key") == selected_setting and item["kind"] in {"button", "link"}), None)
                if action is None:
                    raise ValueError(f"Button or link '{selected_setting}' not found.")
                manager.settings_action(identity, action)
            elif scenario == "plugin-message-menu" or scenario.startswith("plugin-selection-"):
                context = dict(MESSAGE_MENU_CONTEXT)
                if version["metadata"]["id"] == "edit_diff":
                    for point, phrase in [("new_message", "В пятницу" if language == "ru" else "On Friday"),
                                          ("edited_message", "В субботу" if language == "ru" else "On Saturday")]:
                        context["message"] = {**context["message"], "text": phrase}
                        manager.forward("native_event", None, event={
                            "point": point, "account_id": "1", "message": context["message"]})
                if scenario == "plugin-selection-text":
                    from desktop import tl
                    import base64
                    sample = "Saturday" if language != "ru" else "Суббота"
                    context["selected_text"] = sample
                    context["selected_rich_text"] = base64.b64encode(tl.encode(tl.textWithEntities(
                        text=sample, entities=[tl.messageEntityBold(offset=0, length=len(sample))]))).decode("ascii")
                if scenario == "plugin-selection-messages":
                    context["selected_messages"] = [{"chat_id": "777", "message_id": 9},
                                                    {"chat_id": "777", "message_id": 10}]
                if scenario == "plugin-selection-protected":
                    context["copy_protected"] = True
                send({"method": "preview.message_menu", "rules": list(message_menu.values()), "context": context})
            else:
                plugin = {**manager.describe(identity), "loaded": True}
                send({"method": "preview.settings", "plugin": plugin, "fields": fields})

            data = b""
            while True:
                manager.host.check()
                deliver()
                for request, (key, actual, ready) in list(option_requests.items()):
                    if not ready:
                        result = manager.setting_options_poll(identity, key, actual)
                        if not result.get("loading"):
                            option_requests[request] = key, actual, True
                            send({"method": "preview.setting_options", "request": request, "result": result})
                if identity in manager.errors:
                    raise RuntimeError(manager.errors[identity])
                if not select.select([sys.stdin], [], [], 0.025)[0]:
                    continue
                block = os.read(sys.stdin.fileno(), 65536)
                if not block:
                    return
                data += block
                while b"\n" in data:
                    line, data = data.split(b"\n", maxsplit=1)
                    event = json.loads(line)
                    kind = event.get("kind")
                    if kind == "reply":
                        manager.forward("complete", None, request=event["request"])
                    elif kind == "setting":
                        manager.settings_action(identity, event["action_id"])
                    elif kind == "reset_settings":
                        manager.reset_settings(identity)
                        option_requests.clear()
                        send({"method": "preview.settings_reset", "fields": manager.settings(identity)})
                    elif kind == "save_field":
                        actual = option_requests.get(event.get("request"), (None, "", True))[1]
                        manager.save_setting_field(identity, event["key"], event["value"], actual)
                    elif kind == "start_options":
                        key = event["key"]
                        option_requests[event["request"]] = key, manager.setting_options_start(identity, key), False
                    else:
                        manager.forward("ui_event", None, event={**event, "installation_id": identity})
        finally:
            manager.shutdown()


if __name__ == "__main__":
    try:
        run(*sys.argv[1:])
    except (RuntimeError, OSError, ValueError) as error:
        send({"method": "preview.error", "message": str(error)})
        sys.exit(1)
