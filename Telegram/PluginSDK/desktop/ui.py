"""Plugin dialogs, windows and widgets described by a tree of nodes.

Every call only queues a command for the client, so it can be made from
on_plugin_load, a hook or a background task. The client builds the widgets
on the main thread, and widget callbacks always run on the main thread.
"""

import base64
import inspect
import re
import uuid
from dataclasses import dataclass

from ovygram_i18n import tr

from ._runtime import context


class ObjectDestroyed(RuntimeError):
    """The dialog or window was closed, or its plugin was unloaded."""


def _identity():
    return uuid.uuid4().hex


def _layout(width=None, stretch=None):
    """Size of a node inside a Row: a fixed width in pixels, "fit" for its
    natural width, or a share of the remaining width (stretch, default 1)."""
    result = {}
    if width is not None:
        if width != "fit" and (type(width) is not int or width < 0):
            raise ValueError('width должен быть числом пикселей или "fit".')
        result["width"] = width
    if stretch is not None:
        if type(stretch) is not int or not 0 <= stretch <= 100:
            raise ValueError("stretch должен быть целым от 0 до 100.")
        result["stretch"] = stretch
    return result


def _choice(value, allowed, name):
    if value not in allowed:
        raise ValueError(f"{name} должен быть одним из: {', '.join(allowed)}.")
    return value


def _hex_color(value):
    if not isinstance(value, str) or not re.fullmatch(r"#[0-9A-Fa-f]{6}", value):
        raise ValueError("Цвет задаётся в формате #RRGGBB.")
    return value.upper()


def _button_colors(colors):
    if colors is None:
        return {}
    fields = {"text", "background", "border", "hover_text", "hover_background", "ripple"}
    if not isinstance(colors, dict) or colors.keys() - fields:
        raise ValueError("Неизвестная роль цвета кнопки.")
    return {role: _hex_color(color) for role, color in colors.items()}


def _button_radius(radius):
    if radius is not None and (type(radius) is not int or not 0 <= radius <= 64):
        raise ValueError("Скругление кнопки задаётся целым числом от 0 до 64.")
    return radius


_BUTTON_VARIANTS = (
    "primary",
    "tonal",
    "tonal_accent",
    "text",
    "text_muted",
    "text_danger",
    "danger",
    "action_row",
    "link",
    "choice",
    "chip",
    "code",
    "settings_row",
)
_TEXT_TONES = ("normal", "muted", "accent", "positive", "attention")
_DOT_TONES = ("normal", "muted", "accent", "positive", "attention", "warning")
_TEXT_SIZES = ("caption", "body", "subtitle", "title")
_MAX_WEBVIEW_HTML_BYTES = 2 * 1024 * 1024


def _slider_value(value, minimum, maximum):
    if type(value) is not int or not minimum <= value <= maximum:
        raise ValueError("Значение ползунка должно быть целым и находиться в его диапазоне.")
    return value


def _webview_html(html):
    text_value = str(html)
    if len(text_value.encode("utf-8")) > _MAX_WEBVIEW_HTML_BYTES:
        raise ValueError("HTML для WebView не должен превышать 2 МБ.")
    return text_value


class Node:
    type = ""

    def __init__(self, width=None, stretch=None, **props):
        self.id = _identity()
        self.props = {**props, **_layout(width, stretch)}
        self.children = ()
        self.handlers = {}

    def to_json(self):
        result = {"type": self.type, "id": self.id, **self.props}
        if self.children:
            result["children"] = [child.to_json() for child in self.children]
        return result

    def walk(self):
        yield self
        for child in self.children:
            yield from child.walk()


class Column(Node):
    type = "column"

    def __init__(self, *children, width=None, stretch=None, gap=None, visible=None, enabled=None):
        if gap is not None and (type(gap) is not int or not 0 <= gap <= 48):
            raise ValueError("gap должен быть целым от 0 до 48.")
        super().__init__(width, stretch, **({"gap": gap} if gap is not None else {}))
        if visible is not None:
            self.props["visible"] = bool(visible)
        if enabled is not None:
            self.props["enabled"] = bool(enabled)
        self.children = tuple(_node(child) for child in children)


class Card(Column):
    """A padded group using the client's current palette."""
    type = "card"

    def __init__(self, *children, width=None, stretch=None, gap=None, visible=None, enabled=None,
                 background=None, padding=None, radius=None, bordered=False):
        super().__init__(*children, width=width, stretch=stretch, gap=gap, visible=visible, enabled=enabled)
        if background is not None:
            self.props["background"] = _hex_color(background)
        if padding is not None:
            if type(padding) is not int or not 0 <= padding <= 32:
                raise ValueError("padding карточки должен быть целым от 0 до 32.")
            self.props["padding"] = padding
        if radius is not None:
            if type(radius) is not int or not 0 <= radius <= 24:
                raise ValueError("radius карточки должен быть целым от 0 до 24.")
            self.props["radius"] = radius
        if bordered:
            self.props["bordered"] = True


class Progress(Node):
    """A thin meter. Update its value in the range from zero to one."""
    type = "progress"

    def __init__(self, value=0.0):
        if not 0 <= value <= 1:
            raise ValueError("Значение шкалы должно быть от 0 до 1.")
        super().__init__(value=float(value))


class Divider(Node):
    """A thin separator using the current theme."""
    type = "divider"


class Dot(Node):
    """A small circular status indicator using theme tones."""
    type = "dot"

    def __init__(self, tone="positive", size=7, color=None, width=None, stretch=None):
        if type(size) is not int or not 4 <= size <= 24:
            raise ValueError("Размер индикатора должен быть целым от 4 до 24.")
        super().__init__(width, stretch, tone=_choice(tone, _DOT_TONES, "tone"), size=size)
        if color is not None:
            self.props["color"] = _hex_color(color)


class Row(Node):
    """Children side by side. align is the vertical alignment of children:
    "top", "center" or "bottom"; spacing is the gap between them in pixels."""

    type = "row"

    def __init__(self, *children, align="center", spacing=8, width=None, stretch=None, wrap=False,
                 visible=None, enabled=None):
        if type(spacing) is not int or not 0 <= spacing <= 200:
            raise ValueError("spacing должен быть целым от 0 до 200.")
        super().__init__(width, stretch, align=_choice(align, ("top", "center", "bottom"), "align"),
                         spacing=spacing, **({"wrap": True} if wrap else {}))
        if visible is not None:
            self.props["visible"] = bool(visible)
        if enabled is not None:
            self.props["enabled"] = bool(enabled)
        self.children = tuple(_node(child) for child in children)


class Text(Node):
    """align is the horizontal alignment: "left", "center" or "right"."""

    type = "text"

    def __init__(self, text, align="left", width=None, stretch=None, *, tone="normal", bold=False,
                 color=None, size="body", mono=False, selectable=False):
        super().__init__(width, stretch, text=str(text),
                         align=_choice(align, ("left", "center", "right"), "align"),
                         tone=_choice(tone, _TEXT_TONES, "tone"),
                         bold=bool(bold))
        chosen_size = _choice(size, _TEXT_SIZES, "size")
        if chosen_size != "body":
            self.props["size"] = chosen_size
        if mono:
            self.props["mono"] = True
        if selectable:
            self.props["selectable"] = True
        if color is not None:
            self.props["color"] = _hex_color(color)


class Button(Node):
    type = "button"

    def __init__(self, text, on_click=None, width=None, stretch=None, *, enabled=True, tooltip="", variant="primary",
                 visible=None, detail="", selected=False, colors=None, radius=None):
        super().__init__(width, stretch, text=str(text), enabled=bool(enabled), tooltip=str(tooltip),
                         variant=_choice(variant, _BUTTON_VARIANTS, "variant"))
        if visible is not None:
            self.props["visible"] = bool(visible)
        if variant == "choice":
            self.props.update(detail=str(detail), selected=bool(selected))
        elif variant == "action_row" and detail:
            self.props["detail"] = str(detail)
        if colors is not None:
            self.props["colors"] = _button_colors(colors)
        if radius is not None:
            self.props["radius"] = _button_radius(radius)
        if on_click is not None:
            self.handlers["click"] = on_click


class Input(Node):
    """A native text field. Multiline fields keep line breaks in text and change events."""

    type = "input"

    def __init__(self, text="", placeholder="", on_change=None, width=None, stretch=None, *,
                 search=False, multiline=False):
        if search and multiline:
            raise ValueError(tr("Search fields accept a single line.",
                                "Поле поиска принимает одну строку."))
        super().__init__(width, stretch, text=str(text), placeholder=str(placeholder))
        if search:
            self.props["search"] = True
        if multiline:
            self.props["multiline"] = True
        if on_change is not None:
            self.handlers["change"] = on_change


class Switch(Node):
    type = "switch"

    def __init__(self, text, value=False, on_toggle=None, width=None, stretch=None, *, style="checkbox"):
        chosen_style = _choice(style, ("checkbox", "toggle"), "style")
        super().__init__(width, stretch, text=str(text), value=bool(value))
        if chosen_style != "checkbox":
            self.props["style"] = chosen_style
        if on_toggle is not None:
            self.handlers["toggle"] = on_toggle


class Toggle(Switch):
    """A native Telegram toggle switch (label on the left, round toggle on the right)."""

    def __init__(self, text="", value=False, on_toggle=None, width=None, stretch=None):
        super().__init__(text, value=value, on_toggle=on_toggle, width=width, stretch=stretch, style="toggle")


class Slider(Node):
    type = "slider"

    def __init__(self, value=0, on_change=None, width=None, stretch=None, *, minimum=0, maximum=255, label=""):
        if type(minimum) is not int or type(maximum) is not int or not -1_000_000 <= minimum < maximum <= 1_000_000:
            raise ValueError("Границы ползунка должны быть целыми от −1 000 000 до 1 000 000.")
        super().__init__(width, stretch, value=_slider_value(value, minimum, maximum),
                         minimum=minimum, maximum=maximum, label=str(label))
        if on_change is not None:
            self.handlers["slide"] = on_change


class Image(Node):
    type = "image"

    def __init__(self, path, height=0, width=None, stretch=None):
        super().__init__(width, stretch, path=str(path), height=int(height))


class Spacer(Node):
    type = "spacer"

    def __init__(self, height, width=None, stretch=None):
        super().__init__(width, stretch, height=int(height))


class Canvas(Node):
    """Custom drawing: a list of draw commands, see the draw helpers below.

    Negative x or y count from the right or bottom edge, as in decorations."""

    type = "canvas"

    def __init__(self, height, commands=(), on_click=None, width=None, stretch=None):
        super().__init__(width, stretch, height=int(height), commands=list(commands))
        if on_click is not None:
            self.handlers["click"] = on_click


class WebView(Node):
    """Optional offline HTML surface for Section and Window.

    Runs with a strict offline CSP (no network access) and receives current
    Telegram theme CSS variables (--tg-bg, --tg-surface, --tg-elevated,
    --tg-text, --tg-muted, --tg-accent, --tg-green, --tg-red, --tg-divider).
    Pages communicate with Python via window.ovygram.postMessage(payload) and
    window.ovygram.onMessage(callback).
    """

    type = "webview"

    def __init__(self, html="", height=320, on_message=None, width=None, stretch=None):
        if type(height) is not int or not 60 <= height <= 4096:
            raise ValueError("Высота WebView должна быть целой от 60 до 4096.")
        super().__init__(width, stretch, html=_webview_html(html), height=height)
        if on_message is not None:
            self.handlers["message"] = on_message


def fill_rect(x, y, width, height, color, radius=0):
    return {"op": "rect", "x": x, "y": y, "width": width, "height": height,
            "color": color, "radius": radius}


def line(x1, y1, x2, y2, color, width=1):
    return {"op": "line", "x1": x1, "y1": y1, "x2": x2, "y2": y2, "color": color, "width": width}


def ellipse(x, y, width, height, color):
    return {"op": "ellipse", "x": x, "y": y, "width": width, "height": height, "color": color}


def text(x, y, value, color, size=13):
    return {"op": "text", "x": x, "y": y, "text": str(value), "color": color, "size": size}


def _node(value):
    if isinstance(value, Node):
        return value
    if isinstance(value, str):
        return Text(value)
    raise TypeError("Элемент интерфейса должен быть Node или строкой.")


class Surface:
    """A shown dialog or window that belongs to the calling plugin."""

    kind = ""

    def __init__(self, content, title="", width=0, height=0, on_close=None):
        self.owner = context()
        self.id = _identity()
        self.content = _node(content)
        self.title = str(title)
        self.width = int(width)
        self.height = int(height)
        self.on_close = on_close
        self.closed = False
        self.nodes = {}
        for node in self.content.walk():
            if node.id in self.nodes:
                raise ValueError("Один и тот же элемент добавлен в дерево дважды.")
            if isinstance(node, WebView) and self.kind not in ("section", "window"):
                raise ValueError("WebView поддерживается только в Section и Window.")
            self.nodes[node.id] = node

    def show(self):
        if self.closed:
            raise ObjectDestroyed("Окно уже закрыто.")
        runtime = self.owner.manager.runtime
        runtime.add_surface(self)
        try:
            runtime.submit_ui(self.owner, "ui.show", object_id=self.id, kind=self.kind,
                              title=self.title, width=self.width, height=self.height,
                              tree=self.content.to_json(), **self._placement())
        except BaseException:
            with runtime.lock:
                runtime.surfaces.pop(self.id, None)
            raise
        return self

    def _placement(self):
        return {}

    def update(self, node, **props):
        self._check(node)
        if isinstance(node, Button):
            if "colors" in props:
                props["colors"] = _button_colors(props["colors"])
            if "radius" in props:
                _button_radius(props["radius"])
        if isinstance(node, Text):
            if props.get("color") is not None:
                props["color"] = _hex_color(props["color"])
            if "tone" in props:
                props["tone"] = _choice(props["tone"], _TEXT_TONES, "tone")
        if isinstance(node, Dot):
            if props.get("color") is not None:
                props["color"] = _hex_color(props["color"])
            if "tone" in props:
                props["tone"] = _choice(props["tone"], _DOT_TONES, "tone")
        if isinstance(node, Card):
            if props.get("background") is not None:
                props["background"] = _hex_color(props["background"])
            if "bordered" in props:
                props["bordered"] = bool(props["bordered"])
        if isinstance(node, Slider) and "value" in props:
            _slider_value(props["value"], node.props["minimum"], node.props["maximum"])
        if isinstance(node, WebView) and "html" in props:
            props["html"] = _webview_html(props["html"])
        node.props.update(props)
        self.owner.manager.runtime.submit_ui(
            self.owner, "ui.update", object_id=self.id, node_id=node.id, props=props)

    def draw(self, canvas, commands):
        if not isinstance(canvas, Canvas):
            raise TypeError("draw принимает Canvas.")
        self.update(canvas, commands=list(commands))

    def post_message(self, webview, payload):
        """Send a JSON-serializable payload to an embedded WebView page."""
        import json
        self._check(webview)
        if not isinstance(webview, WebView):
            raise TypeError("post_message принимает WebView.")
        encoded = json.dumps(payload, ensure_ascii=False)
        if len(encoded.encode("utf-8")) > _MAX_WEBVIEW_HTML_BYTES:
            raise ValueError("Сообщение для WebView слишком большое.")
        self.owner.manager.runtime.submit_ui(
            self.owner, "ui.update", object_id=self.id, node_id=webview.id, props={"message": payload})

    def close(self):
        if self.closed:
            return
        self.owner.manager.runtime.submit_ui(self.owner, "ui.close", object_id=self.id)

    def _check(self, node):
        if self.closed:
            raise ObjectDestroyed("Окно уже закрыто.")
        if self.nodes.get(getattr(node, "id", None)) is not node:
            raise ValueError("Элемент не принадлежит этому окну.")


class Dialog(Surface):
    """A modal box in the active Telegram window."""

    kind = "dialog"

    def __init__(self, content, title="", width=0, height=0, on_close=None, *, footer_action=None):
        super().__init__(content, title, width, height, on_close)
        self.footer_action = footer_action
        if footer_action is not None:
            if not isinstance(footer_action, Button) or footer_action.id in self.nodes:
                raise ValueError("Действие внизу диалога должно быть отдельной кнопкой.")
            self.nodes[footer_action.id] = footer_action

    def _placement(self):
        if self.footer_action is None:
            return {}
        return {"footer_action": self.footer_action.to_json()}


class Window(Surface):
    """A separate floating window."""

    kind = "window"

    def __init__(self, content, title="", width=420, height=480, on_close=None, *, max_content_width=None):
        super().__init__(content, title, width, height, on_close)
        self.max_content_width = max_content_width

    def _placement(self):
        return {} if self.max_content_width is None else {"max_content_width": int(self.max_content_width)}


class ChatBar(Surface):
    """A bar above the messages of one chat, below Telegram's own bars.

    The bar is shown while that chat is open in a window and stays until
    close() or until the plugin is unloaded.
    """

    kind = "chat_bar"

    def __init__(self, chat, content, on_close=None):
        account_id = getattr(chat, "account_id", None)
        chat_id = getattr(chat, "id", None)
        if not account_id or chat_id is None:
            raise TypeError("ChatBar принимает Chat из desktop.client.")
        super().__init__(content, on_close=on_close)
        self.account_id = str(account_id)
        self.chat_id = str(chat_id)

    def _placement(self):
        return {"account_id": self.account_id, "chat_id": self.chat_id}


class Section(Surface):
    """A page in the main column of the active window, in place of a chat.

    It has a back button and the title on top, and the content scrolls.
    Back and the window history work as for Telegram's own pages: the user
    can open a chat and come back. The section is closed by close(), when
    the window history drops it (on_close is called then) or on unload.
    """

    kind = "section"

    def __init__(self, content, title="", on_close=None, *, max_content_width=None):
        super().__init__(content, title, on_close=on_close)
        self.max_content_width = max_content_width

    def _placement(self):
        return {} if self.max_content_width is None else {"max_content_width": int(self.max_content_width)}


# Built-in Telegram widgets a plugin can change. The names stay the same
# across Telegram updates; each one may exist once per open window.
ELEMENTS = (
    "chat.top_bar.call",
    "chat.top_bar.search",
    "chat.top_bar.info",
    "chat.top_bar.menu",
    # Hiding compose.attach leaves a gap: Telegram reserves its width.
    "compose.attach",
    "compose.emoji",
    "compose.send",
    "compose.field",
)


class Element:
    """A built-in Telegram widget. Changes belong to the calling plugin and
    are undone when it is unloaded."""

    def __init__(self, name):
        if name not in ELEMENTS:
            raise ValueError(f"Неизвестный элемент {name!r}. Доступны: {', '.join(ELEMENTS)}.")
        self.owner = context()
        self.name = name

    def hide(self):
        self.owner.manager.runtime.submit_ui(self.owner, "ui.element.hide", element=self.name, hidden=True)

    def show(self):
        """Removes this plugin's hide rule; Telegram decides the visibility again."""
        self.owner.manager.runtime.submit_ui(self.owner, "ui.element.hide", element=self.name, hidden=False)

    def on_click(self, callback, replace=False):
        """Calls callback() on click. With replace=True Telegram's own action
        is not run."""
        if not callable(callback):
            raise TypeError(tr("callback must be callable.", "callback должен быть функцией."))
        runtime = self.owner.manager.runtime
        with runtime.lock:
            runtime.element_handlers[(self.owner.installation_id, self.name)] = callback
        runtime.submit_ui(self.owner, "ui.element.click", element=self.name,
                          enabled=True, replace=bool(replace))

    def off_click(self):
        runtime = self.owner.manager.runtime
        with runtime.lock:
            runtime.element_handlers.pop((self.owner.installation_id, self.name), None)
        runtime.submit_ui(self.owner, "ui.element.click", element=self.name, enabled=False)


def element(name):
    return Element(name)


def set_colors(colors):
    """Changes palette colors, e.g. {"windowBg": "#101820"}. Names are the
    keys of a Telegram .tdesktop-theme. Undone by reset_colors() or unload."""
    if not isinstance(colors, dict) or not colors:
        raise ValueError("Ожидается непустой словарь цветов.")
    for key, value in colors.items():
        if not isinstance(key, str) or not isinstance(value, str) or not value.startswith("#"):
            raise ValueError("Цвет задаётся строкой #rrggbb или #aarrggbb.")
    owner = context()
    owner.manager.runtime.submit_ui(owner, "ui.palette", colors=dict(colors))


def reset_colors():
    owner = context()
    owner.manager.runtime.submit_ui(owner, "ui.palette", reset=True)


class Insert(Surface):
    """Mount a UI tree inside a layout or before/after a row from widget_tree()."""

    kind = "insert"

    def __init__(self, target, content, *, position="inside", on_close=None):
        super().__init__(content, on_close=on_close)
        _choice(position, ("inside", "before", "after"), "position")
        self.target = _handle(target)
        self.position = position

    def _placement(self):
        return {"target": self.target, "position": self.position}


class Overlay(Surface):
    """A Canvas drawn over any widget from widget_tree(); it follows the
    widget's size. Without on_click on the canvas, clicks pass through."""

    kind = "overlay"

    def __init__(self, target, canvas, on_close=None):
        if not isinstance(canvas, Canvas):
            raise TypeError("Overlay принимает Canvas.")
        super().__init__(canvas, on_close=on_close)
        self.target = _handle(target)

    def _placement(self):
        return {"target": self.target, "clickable": "click" in self.content.handlers}


# Generic access to any Telegram widget. Widgets are found by a selector,
# so a rule also applies to widgets created later, e.g. in a new chat:
#   cls       class name from widget_tree(), e.g. "Ui::IconButton"
#   ancestor  class name of any parent, e.g. "HistoryView::TopBarWidget"
#   name      Qt objectName
#   accessible accessible name (localized, as shown by widget_tree())
#   element   a name from ELEMENTS
#   index     position among matching siblings, from 0
_SELECTOR_KEYS = ("cls", "ancestor", "name", "accessible", "element", "index")


def _selector(selector):
    unknown = set(selector) - set(_SELECTOR_KEYS)
    if unknown:
        raise ValueError(f"Неизвестные поля селектора: {', '.join(sorted(unknown))}.")
    if not any(selector.get(key) for key in ("cls", "name", "accessible", "element")):
        raise ValueError("Селектору нужен cls, name, accessible или element.")
    if "index" in selector and (type(selector["index"]) is not int or selector["index"] < 0):
        raise ValueError("index должен быть неотрицательным целым.")
    return {key: value for key, value in selector.items() if value is not None}


def _handle(value):
    handle = value.get("handle") if isinstance(value, dict) else value
    if not isinstance(handle, str) or not handle.isascii() or not handle.isdecimal():
        raise ValueError("Ожидается узел или handle из widget_tree().")
    return handle


class WidgetRule:
    """A rule owned by the calling plugin; undone by remove() or unload."""

    def __init__(self, owner, method, callback=None, **parameters):
        self.owner = owner
        self.id = _identity()
        self.method = method
        self.removed = False
        runtime = owner.manager.runtime
        if callback is not None:
            with runtime.lock:
                runtime.widget_rules[self.id] = (owner, callback)
        try:
            runtime.submit_ui(owner, method, rule_id=self.id, **parameters)
        except BaseException:
            if callback is not None:
                with runtime.lock:
                    runtime.widget_rules.pop(self.id, None)
            raise

    def remove(self):
        runtime = self.owner.manager.runtime
        with runtime.lock:
            if runtime.widget_rules.pop(self.id, None) is None and self.removed:
                return
        self.removed = True
        if not self.owner.active:
            return
        if self.method == "ui.compose.watch":
            runtime.submit_ui(self.owner, "ui.compose.watch", rule_id=self.id, enabled=False)
        elif self.method == "ui.notification.add":
            runtime.submit_ui(self.owner, "ui.notification.remove", rule_id=self.id)
        elif self.method == "ui.text_override.add":
            runtime.submit_ui(self.owner, "ui.text_override.remove", rule_id=self.id)
        elif self.method == "ui.menu.add":
            runtime.submit_ui(self.owner, "ui.menu.remove", rule_id=self.id)
        elif self.method == "ui.list_visibility.add":
            runtime.submit_ui(self.owner, "ui.list_visibility.remove", rule_id=self.id)
        elif self.method == "ui.search.add":
            runtime.submit_ui(self.owner, "ui.search.remove", rule_id=self.id)
        elif self.method == "ui.panel.add":
            runtime.submit_ui(self.owner, "ui.panel.remove", rule_id=self.id)
        elif self.method.startswith("ui.native."):
            runtime.submit_ui(self.owner, "ui.native.disconnect", rule_id=self.id)
        else:
            runtime.submit_ui(self.owner, "ui.widgets.unrule", rule_id=self.id)


@dataclass(frozen=True)
class PlacementContext:
    handle: str
    name: str
    window: str
    account_id: str
    chat: object = None
    topic_id: int | None = None


class Placement(WidgetRule):
    """Keep one independent surface per live target matching the selector."""

    def __init__(self, factory, position="inside", *, with_context=False, **selector):
        if not callable(factory):
            raise TypeError("factory должна создавать содержимое для указанного элемента.")
        _choice(position, ("inside", "before", "after"), "position")
        self._mounted = {}

        def available(value):
            handle = _handle(value)
            if self.removed or (handle in self._mounted and not self._mounted[handle].closed):
                return
            if with_context:
                context_value = _menu_context("", value)
                content = factory(PlacementContext(handle, value.get("name", ""),
                                                   context_value.window, context_value.account_id,
                                                   context_value.chat, context_value.topic_id))
            else:
                content = factory(handle)
            if self.removed:
                return
            surface = None

            def on_closed():
                if self._mounted.get(handle) is surface:
                    self._mounted.pop(handle, None)

            surface = Insert(handle, content, position=position, on_close=on_closed)
            self._mounted[handle] = surface
            try:
                surface.show()
            except BaseException:
                on_closed()
                raise

        super().__init__(context(), "ui.widgets.rule", available,
                         action="available", position=position, selector=_selector(selector),
                         **({"contextual": True} if with_context else {}))

    def remove(self):
        super().remove()
        for surface in tuple(self._mounted.values()):
            if not surface.closed:
                surface.close()
        self._mounted.clear()


async def widget_tree(depth=8, root=None):
    """The widget tree of the active window as nested dicts with handle,
    cls, visible, geometry, and name, accessible, element and children
    when present. Handles stay valid while the widget exists."""
    owner = context()
    return await owner.manager.runtime.request(
        "widgets.tree", depth=int(depth), root=_handle(root) if root is not None else None)


async def widget_at_cursor():
    """Describe the visible widget under the pointer for the placement inspector."""
    return await context().manager.runtime.request("widgets.at_cursor")


async def get_property(widget, name):
    """Reads a Qt property, e.g. "geometry", "visible", "toolTip"."""
    owner = context()
    return await owner.manager.runtime.request("widgets.get", handle=_handle(widget), property=str(name))


def set_property(widget, name, value):
    """Writes a Qt property. Telegram may overwrite it on its next layout."""
    owner = context()
    owner.manager.runtime.submit_ui(owner, "ui.widgets.set", handle=_handle(widget),
                                    property=str(name), value=value)


def hide_widgets(**selector):
    """Hides matching widgets now and whenever Telegram shows them again.
    The parent is not relaid out, so a gap may remain; use element() for
    the named elements, which close the gap."""
    return WidgetRule(context(), "ui.widgets.rule", action="hide", selector=_selector(selector))


def on_widget_click(callback, replace=False, **selector):
    if not callable(callback):
        raise TypeError(tr("callback must be callable.", "callback должен быть функцией."))
    return WidgetRule(context(), "ui.widgets.rule", callback, action="click",
                      replace=bool(replace), selector=_selector(selector))


def on_key(sequence, callback, replace=False, element=None):
    """Calls callback() on a key combination like "Ctrl+Alt+K". With
    replace=True Telegram doesn't receive the key, and the rule also wins
    over Telegram's own shortcuts. With element, e.g. "compose.field", the
    rule works only while the focus is inside that element. Keys taken by
    the system or the input method (e.g. Ctrl+Shift+U in IBus) never reach
    Telegram."""
    if not isinstance(sequence, str) or not sequence:
        raise ValueError("Ожидается сочетание клавиш, например Ctrl+Alt+K.")
    if not callable(callback):
        raise TypeError(tr("callback must be callable.", "callback должен быть функцией."))
    if element is not None and element not in ELEMENTS:
        raise ValueError(f"Неизвестный элемент {element!r}.")
    return WidgetRule(context(), "ui.keys.add", callback, sequence=sequence,
                      replace=bool(replace), element=element or "")


def _footer_height(value):
    if type(value) is not int or not 0 <= value <= 256:
        raise ValueError("footer_height: целое число от 0 до 256.")
    return value


class ChatDecoration:
    """Draw commands painted over a chat's row in the chat list.

    Coordinates are relative to the row; negative x or y count from its
    right or bottom edge, e.g. fill_rect(-28, 8, 20, 20, ...) is a square
    near the right edge. background tints the whole row, except when the
    chat is open. Everything is painted over the row, so use a translucent
    #aarrggbb background: an opaque one hides the row's text. Undone by
    remove() or when the plugin is unloaded."""

    def __init__(self, owner, account_id, chat_id, commands, background, footer_height=0):
        self.owner = owner
        self.id = _identity()
        self.account_id = account_id
        self.chat_id = chat_id
        self.footer_height = _footer_height(footer_height)
        self.removed = False
        self.update(commands, background)

    def update(self, commands=(), background=None):
        if self.removed or not self.owner.active:
            raise ObjectDestroyed("Оформление чата уже удалено или плагин выгружен.")
        if background is not None and (not isinstance(background, str) or not background.startswith("#")):
            raise ValueError("background задаётся строкой #rrggbb или #aarrggbb.")
        self.owner.manager.runtime.submit_ui(
            self.owner, "ui.decoration.set", decoration_id=self.id, account_id=self.account_id,
            chat_id=self.chat_id, commands=list(commands), background=background,
            footer_height=self.footer_height)

    def remove(self):
        if self.removed:
            return
        self.removed = True
        if self.owner.active:
            self.owner.manager.runtime.submit_ui(self.owner, "ui.decoration.remove", decoration_id=self.id)


def decorate_chat(chat, commands=(), background=None, account=None, *, footer_height=0):
    """Decorates one chat's row, or every chat of an account when chat is
    "*" and account is given (an Account or account ID)."""
    if chat == "*":
        if footer_height:
            raise ValueError("Высота задаётся для конкретного чата.")
        account_id = getattr(account, "id", account)
        if not isinstance(account_id, str) or not account_id:
            raise ValueError('Для chat="*" укажи account.')
        return ChatDecoration(context(), account_id, "*", commands, background, footer_height)
    account_id = getattr(chat, "account_id", None)
    chat_id = getattr(chat, "id", None)
    if not account_id or chat_id is None:
        raise TypeError('decorate_chat принимает Chat из desktop.client или "*".')
    return ChatDecoration(context(), str(account_id), str(chat_id), commands, background, footer_height)


def on_compose_change(callback):
    """Calls callback(state) when the user edits the message field. state
    is a dict with text, cursor, selection_start and selection_end; the
    positions index state["text"]. Returns a rule with remove()."""
    if not callable(callback):
        raise TypeError(tr("callback must be callable.", "callback должен быть функцией."))
    return WidgetRule(context(), "ui.compose.watch", callback, enabled=True)


async def editor_snapshot(chat, *, kind="message"):
    """Read the visible draft of chat, or its open attachment preview with kind='album'."""
    _choice(kind, ("message", "album"), "kind")
    account_id = getattr(chat, "account_id", None)
    chat_id = getattr(chat, "id", None)
    if not account_id or chat_id is None:
        raise TypeError("editor_snapshot принимает Chat из desktop.client.")
    return await context().manager.runtime.request(
        "compose.snapshot", str(account_id), chat_id=str(chat_id), kind=kind)


async def _editor_action(snapshot, op, **params):
    if not isinstance(snapshot, dict) or not all(
            snapshot.get(key) for key in ("field", "account_id", "chat_id", "kind")):
        raise ValueError("Нужен актуальный снимок редактора.")
    return await context().manager.runtime.request(
        "compose.apply", snapshot["account_id"], chat_id=snapshot["chat_id"],
        kind=snapshot["kind"], expected=snapshot, op=op, **params)


async def set_draft(snapshot, text, tags=()):
    """Set the draft when its snapshot still matches. Tag ranges are in UTF-16 units."""
    if not isinstance(text, str):
        raise TypeError("Текст черновика должен быть строкой.")
    return await _editor_action(snapshot, "text", text=text, tags=list(tags))


async def suggest_draft(snapshot, text):
    """Replace and select text at the current selection of a focused editor."""
    if not isinstance(text, str):
        raise TypeError("Текст подсказки должен быть строкой.")
    return await _editor_action(snapshot, "suggestion", text=text)


async def editor_reply(snapshot, message_id=None):
    if message_id is None:
        return await _editor_action(snapshot, "clear_reply")
    if type(message_id) is not int or message_id <= 0:
        raise ValueError("Некорректный ID сообщения.")
    return await _editor_action(snapshot, "reply", message_id=message_id)


async def editor_edit(snapshot, message_id):
    if type(message_id) is not int or message_id <= 0:
        raise ValueError("Некорректный ID сообщения.")
    return await _editor_action(snapshot, "edit", message_id=message_id)


async def choose_attachments(snapshot):
    """Open the native file chooser for the snapshot's editor."""
    return await _editor_action(snapshot, "attachments")


async def reorder_attachments(snapshot, order):
    order = list(order)
    files = snapshot.get("files") if isinstance(snapshot, dict) else None
    if (not isinstance(snapshot, dict) or snapshot.get("kind") != "album"
            or not isinstance(files, list) or not all(type(i) is int for i in order)
            or sorted(order) != list(range(len(files)))):
        raise ValueError("Нужна перестановка всех индексов альбома.")
    return await _editor_action(snapshot, "album_order", order=order)


async def set_attachment_caption(snapshot, index, caption):
    files = snapshot.get("files") if isinstance(snapshot, dict) else None
    if (not isinstance(snapshot, dict) or snapshot.get("kind") != "album"
            or not isinstance(files, list) or type(index) is not int
            or not 0 <= index < len(files) or not isinstance(caption, str)):
        raise ValueError("Нужны индекс вложения и подпись.")
    return await _editor_action(snapshot, "album_caption", index=index, caption=caption)


async def compose_state():
    """The same state dict for the message field in the active window, or None."""
    owner = context()
    return await owner.manager.runtime.request("compose.get_state")


def replace_compose_text(start, end, text, select=False):
    """Replaces text between positions start and end of the message field,
    keeping the formatting of the rest. With select=True the inserted text
    stays selected, like an inline suggestion."""
    if type(start) is not int or type(end) is not int or not 0 <= start <= end:
        raise ValueError("Ожидаются позиции 0 <= start <= end.")
    owner = context()
    owner.manager.runtime.submit_ui(owner, "ui.compose.replace", start=start, end=end,
                                    text=str(text), select=bool(select))


class MessageDecoration:
    """Draw commands painted over a message bubble, in bubble coordinates;
    negative x or y count from the bubble's right or bottom edge.
    background tints the bubble. Undone by remove() or unload."""

    def __init__(self, owner, message, commands, background, footer_height=0):
        self.owner = owner
        self.id = _identity()
        self.account_id = str(message.account_id)
        self.chat_id = str(message.chat_id)
        self.message_id = int(message.id)
        self.footer_height = _footer_height(footer_height)
        self.removed = False
        self.update(commands, background)

    def update(self, commands=(), background=None):
        if self.removed or not self.owner.active:
            raise ObjectDestroyed("Оформление сообщения уже удалено или плагин выгружен.")
        if background is not None and (not isinstance(background, str) or not background.startswith("#")):
            raise ValueError("background задаётся строкой #rrggbb или #aarrggbb.")
        self.owner.manager.runtime.submit_ui(
            self.owner, "ui.message_decoration.set", decoration_id=self.id,
            account_id=self.account_id, chat_id=self.chat_id, message_id=self.message_id,
            commands=list(commands), background=background,
            footer_height=self.footer_height)

    def remove(self):
        if self.removed:
            return
        self.removed = True
        if self.owner.active:
            self.owner.manager.runtime.submit_ui(
                self.owner, "ui.message_decoration.remove", decoration_id=self.id)


def decorate_message(message, commands=(), background=None, *, footer_height=0):
    """Decorates a Message from desktop.client or an event.

    Painted over the bubble, so use a translucent #aarrggbb background: an
    opaque one hides the message text."""
    if not all(hasattr(message, key) for key in ("account_id", "chat_id", "id")):
        raise TypeError("decorate_message принимает Message из desktop.client.")
    return MessageDecoration(context(), message, commands, background, footer_height)


class HiddenChats:
    """Chats hidden from the chat list and its folders by the calling
    plugin. Search still finds them. Undone by remove() or unload."""

    def __init__(self, owner, chats, *, locked=False):
        self.owner = owner
        self.id = _identity()
        self.accounts = {}
        for chat in chats:
            account_id = getattr(chat, "account_id", None)
            chat_id = getattr(chat, "id", None)
            if not account_id or chat_id is None:
                raise TypeError("hide_chats принимает Chat из desktop.client.")
            self.accounts.setdefault(str(account_id), set()).add(str(chat_id))
        if not self.accounts:
            raise ValueError("Укажи хотя бы один чат.")
        for account_id, chat_ids in self.accounts.items():
            owner.manager.runtime.submit_ui(
                owner, "ui.chat_list.hide", rule_id=f"{self.id}:{account_id}",
                account_id=account_id, chat_ids=sorted(chat_ids),
                **({"locked": True} if locked else {}))

    def remove(self):
        if not self.owner.active:
            return
        for account_id in self.accounts:
            self.owner.manager.runtime.submit_ui(
                self.owner, "ui.chat_list.unhide", rule_id=f"{self.id}:{account_id}")
        self.accounts = {}


def hide_chats(chats):
    """Hides chats (Chat objects, possibly from several accounts)."""
    return HiddenChats(context(), list(chats))


class LockedChat(HiddenChats):
    """Navigation gate owned by this installation, independent of search."""

    def open(self, *, window=""):
        if self.owner.active:
            for account_id in self.accounts:
                self.owner.manager.runtime.submit_ui(
                    self.owner, "ui.chat_list.open", rule_id=f"{self.id}:{account_id}",
                    window=window)


def lock_chat(chat):
    """Hide a chat and block ordinary navigation. The plugin decides when to open it."""
    return LockedChat(context(), [chat], locked=True)


async def compose_text():
    """Text of the message field in the active window, or None."""
    owner = context()
    return await owner.manager.runtime.request("compose.get_text")


def set_compose_text(text):
    """Replaces the text of the message field in the active window."""
    owner = context()
    owner.manager.runtime.submit_ui(owner, "ui.compose.set", text=str(text))


def insert_compose_text(text):
    """Inserts text at the cursor of the message field in the active window."""
    owner = context()
    owner.manager.runtime.submit_ui(owner, "ui.compose.insert", text=str(text))


def override_text(target, field, text):
    """Set a local label or message override for this installation."""
    from .models import Chat, Message
    if isinstance(target, Message):
        valid = field == "message_text"
        chat_id, message_id = target.chat_id, target.id
    elif isinstance(target, Chat):
        valid = field in ("dialog_name", "chat_title", "chat_subtitle", "profile_phone",
                          "profile_username", "profile_about", "profile_row_1",
                          "profile_row_2", "profile_row_3")
        chat_id, message_id = target.id, 0
    else:
        valid = False
    if not valid or not isinstance(text, str) or len(text.encode("utf-16-le")) > (8192 if message_id else 1024):
        raise ValueError(tr("Invalid text override.", "Некорректная подмена текста."))
    return WidgetRule(context(), "ui.text_override.add", account_id=target.account_id,
                      chat_id=str(chat_id), message_id=message_id, field=field, text=text)


def set_clipboard(text):
    """Puts text into the system clipboard."""
    owner = context()
    owner.manager.runtime.submit_ui(owner, "ui.clipboard", text=str(text))


def show_dialog(content, title="", width=0, on_close=None, *, footer_action=None):
    return Dialog(content, title, width, on_close=on_close, footer_action=footer_action).show()


def open_settings(*, window=None, field=""):
    """Open this plugin installation's settings, optionally at a declared field."""
    if not isinstance(field, str) or len(field) > 128:
        raise ValueError(tr("Invalid settings field.", "Некорректное поле настройки."))
    owner = context()
    owner.manager.runtime.submit_ui(owner, "ui.settings.open",
                                    window=_handle(window) if window else "", field=field)


@dataclass(frozen=True)
class MenuMessageRef:
    chat_id: int
    message_id: int


@dataclass(frozen=True)
class MenuContext:
    """Where a plugin menu item was clicked.

    Message menus include the source window, forum topic and selection at
    opening. Selected text follows the client's copy restrictions."""

    account_id: str
    chat: object = None
    message: object = None
    menu: str = ""
    window: str = ""
    topic_id: int | None = None
    selected_messages: tuple[MenuMessageRef, ...] = ()
    selected_text: str = ""
    selected_entities: tuple = ()


_MENUS = ("main", "chat", "profile", "message", "send")
_CHAT_KINDS = ("user", "chat", "channel")
MESSAGE_MENU_ACTIONS = ("reply", "copy_text", "copy_link", "forward", "edit", "pin", "select", "send_to_saved")
POPUP_MENU_ACTIONS = {
    "message": MESSAGE_MENU_ACTIONS,
    "send": ("silent", "schedule", "when_online"),
    "chat": ("open_profile", "pin", "edit_contact"),
    "profile": ("edit_contact",),
}


def add_menu_item(menu, text, callback, kinds=None, *, before=None, after=None, when=None):
    """Adds an item to a Telegram menu. Message items default to after Select.

    menu is "main" (the side menu), "chat" (the chat's "⋮" menu and its
    context menu in the chat list), "profile" (the profile's menu), or
    "message" (a message's context menu).
    callback(context) gets a MenuContext; it may be a coroutine function.
    kinds limits a "chat", "profile" or "message" item to these kinds: "user",
    "chat" (basic group), "channel" (also supergroups). The item shows from
    the next time the menu opens. Returns a rule with remove()."""
    if not callable(callback):
        raise TypeError(tr("callback must be callable.", "callback должен быть функцией."))
    return _add_menu_entry(menu, text, callback, kinds, when=when, **_menu_anchor(menu, before, after))


def add_menu_info(menu, text, *, kinds=None, before=None, after=None, on_open=None, when=None):
    """Adds a read-only row to a popup. on_open may return its text asynchronously."""
    if menu not in ("message", "chat", "profile", "send"):
        raise ValueError(tr("Informational rows require a popup menu.",
                            "Информационные строки доступны во всплывающих меню."))
    placement = _menu_anchor(menu, before, after)
    placement["when"] = when
    if on_open is None:
        return _add_menu_entry(menu, text, None, kinds, informational=True, **placement)
    if not callable(on_open):
        raise TypeError(tr("on_open must be callable.", "on_open должен быть функцией."))

    async def opened(value):
        result = on_open(_menu_context(menu, value))
        if inspect.isawaitable(result):
            result = await result
        if result is None or registration.removed or not registration.owner.active:
            return
        if not isinstance(result, str) or not result.strip() or len(result.strip().encode("utf-16-le")) > 128:
            raise ValueError(tr("Menu text must have 1 to 64 UTF-16 units.",
                                "Текст меню должен содержать от 1 до 64 единиц UTF-16."))
        registration.owner.manager.runtime.submit_ui(
            registration.owner, "ui.menu.info", rule_id=registration.id,
            request=value["request"], text=result.strip())

    registration = _add_menu_entry(menu, text, opened, kinds, informational=True,
                                   dynamic=True, **placement)
    return registration


def modify_menu_item(menu, action, *, hide=False, text=None, before=None, after=None,
                     on_click=None, kinds=None):
    """Change a native popup action. Applies on the next opening."""
    if not isinstance(menu, str) or action not in POPUP_MENU_ACTIONS.get(menu, ()):
        raise ValueError(tr("Unknown native popup menu action.",
                            "Неизвестный штатный пункт всплывающего меню."))
    placement = _menu_anchor(menu, before, after)
    has_changes = text is not None or on_click is not None or bool(placement)
    if (type(hide) is not bool or placement.get("anchor") == action
            or (on_click is not None and not callable(on_click))
            or hide == has_changes):
        raise ValueError(tr("Choose hiding or specify changes to the menu action.",
                            "Выбери скрытие или укажи изменения пункта меню."))
    return _add_menu_entry(menu, text, on_click, kinds, target=action, hide=hide,
                           **placement)


def _menu_text(text):
    if not isinstance(text, str) or not text.strip() or len(text.strip().encode("utf-16-le")) > 128:
        raise ValueError(tr("Menu text must have 1 to 64 UTF-16 units.",
                            "Текст меню должен содержать от 1 до 64 единиц UTF-16."))
    return text.strip()


def _menu_submenu_actions(actions):
    actions = tuple(actions)
    if (not 1 <= len(actions) <= 16
            or any(not isinstance(item, (tuple, list)) or len(item) != 2
                   or not isinstance(item[0], str) or not item[0].strip()
                   or len(item[0].strip().encode("utf-16-le")) > 128
                   or not callable(item[1]) for item in actions)):
        raise ValueError(tr("A submenu needs 1 to 16 valid actions.",
                            "Подменю должно содержать от 1 до 16 допустимых действий."))
    return actions


class MenuBuilder:
    """Collects dynamic items and built-in edits for one opening of a popup menu."""

    def __init__(self, menu):
        self.menu = menu
        self._entries = []
        self._callbacks = {}
        self._closed = False

    def _check_open(self):
        if self._closed:
            raise RuntimeError(tr("Menu builder can only be used inside on_menu_open.",
                                  "Конструктор меню доступен только внутри on_menu_open."))
        if len(self._entries) >= 64:
            raise ValueError(tr("Too many plugin menu items.", "Слишком много пунктов меню плагина."))

    def add_item(self, text, callback, *, before=None, after=None):
        self._check_open()
        if not callable(callback):
            raise TypeError(tr("callback must be callable.", "callback должен быть функцией."))
        label = _menu_text(text)
        placement = _menu_anchor(self.menu, before, after)
        action_id = _identity()
        self._callbacks[action_id] = callback
        self._entries.append({"text": label, "action_id": action_id, **placement})

    def add_info(self, text, *, before=None, after=None):
        self._check_open()
        label = _menu_text(text)
        placement = _menu_anchor(self.menu, before, after)
        self._entries.append({"text": label, "informational": True, **placement})

    def add_submenu(self, text, actions, *, before=None, after=None):
        self._check_open()
        label = _menu_text(text)
        actions = _menu_submenu_actions(actions)
        placement = _menu_anchor(self.menu, before, after)
        action_id = _identity()
        self._callbacks[action_id] = tuple(item[1] for item in actions)
        self._entries.append({
            "text": label, "action_id": action_id,
            "submenu": [item[0].strip() for item in actions], **placement,
        })

    def modify_item(self, action, *, hide=False, text=None, before=None, after=None, on_click=None):
        self._check_open()
        if action not in POPUP_MENU_ACTIONS.get(self.menu, ()):
            raise ValueError(tr("Unknown native popup menu action.",
                                "Неизвестный штатный пункт всплывающего меню."))
        placement = _menu_anchor(self.menu, before, after)
        has_changes = text is not None or on_click is not None or bool(placement)
        if (type(hide) is not bool or placement.get("anchor") == action
                or (on_click is not None and not callable(on_click))
                or hide == has_changes):
            raise ValueError(tr("Choose hiding or specify changes to the menu action.",
                                "Выбери скрытие или укажи изменения пункта меню."))
        entry = {"target": action, "hide": hide, "text": "" if text is None else _menu_text(text), **placement}
        if on_click is not None:
            action_id = _identity()
            self._callbacks[action_id] = on_click
            entry["action_id"] = action_id
            entry["replace"] = True
        self._entries.append(entry)

    def hide_item(self, action):
        self.modify_item(action, hide=True)


def on_menu_open(menu, callback, kinds=None, *, when=None):
    """Calls callback(context, builder) synchronously when a popup menu opens.

    Use builder.add_item, builder.add_info, builder.add_submenu,
    builder.modify_item and builder.hide_item to populate or change the menu
    for that opening based on context (e.g. context.message.edited).
    """
    if menu not in ("message", "chat", "profile", "send"):
        raise ValueError(tr("Dynamic menu providers require a popup menu.",
                            "Динамические обработчики меню доступны во всплывающих меню."))
    if not callable(callback):
        raise TypeError(tr("callback must be callable.", "callback должен быть функцией."))
    if inspect.iscoroutinefunction(callback):
        raise TypeError(tr("on_menu_open callback must be synchronous.",
                           "Обработчик on_menu_open должен быть синхронным."))
    return _add_menu_entry(menu, None, callback, kinds, when=when, provider=True)


def add_menu_submenu(menu, text, actions, *, kinds=None, before=None, after=None, when=None):
    """Add a native submenu containing (label, callback) pairs."""
    if menu not in ("message", "chat", "profile", "send"):
        raise ValueError(tr("A submenu needs 1 to 16 valid actions.",
                            "Подменю должно содержать от 1 до 16 допустимых действий."))
    actions = _menu_submenu_actions(actions)

    def clicked(value):
        index = value.get("submenu_index")
        if type(index) is int and 0 <= index < len(actions):
            return actions[index][1](_menu_context(menu, value))

    return _add_menu_entry(menu, text, clicked, kinds, when=when, submenu=[item[0].strip() for item in actions],
                           **_menu_anchor(menu, before, after))


class MenuRule(WidgetRule):
    def __init__(self, owner, menu, callback=None, **options):
        self.menu = menu
        super().__init__(owner, "ui.menu.add", callback, menu=menu, **options)

    def move(self, *, before=None, after=None):
        """Set a new position for the next opening. Omit both to restore the default."""
        if self.removed or not self.owner.active or self.menu == "main":
            return
        self.owner.manager.runtime.submit_ui(
            self.owner, "ui.menu.move", rule_id=self.id,
            **_menu_anchor(self.menu, before, after))


def _menu_anchor(menu, before, after):
    if before is None and after is None:
        return {}
    anchor = before if after is None else after
    if not isinstance(menu, str) or (before is not None and after is not None) \
            or anchor not in POPUP_MENU_ACTIONS.get(menu, ()):
        raise ValueError(tr("Use one native popup action as before or after.",
                            "Укажи один штатный пункт всплывающего меню в before или after."))
    return {"anchor": anchor, "after": after is not None}


def _add_menu_entry(menu, text, callback, kinds, *, when=None, **rule):
    _choice(menu, _MENUS, "menu")
    if when is not None:
        if menu != "message" or when not in ("text_selected", "messages_selected"):
            raise ValueError(tr(
                "Selection conditions require a message menu and text_selected or messages_selected.",
                "Условие выделения доступно в меню сообщения: text_selected или messages_selected."))
        rule["when"] = when
    if text is None and ("target" in rule or rule.get("provider")):
        text = ""
    else:
        text = _menu_text(text)
    if kinds is not None:
        if menu == "main":
            raise ValueError(tr("kinds requires a chat, profile, message or send menu.",
                                "kinds применим к меню chat, profile, message и send."))
        kinds = list(kinds)
        if not kinds or any(kind not in _CHAT_KINDS for kind in kinds):
            raise ValueError(tr("kinds needs one or more of user, chat and channel.",
                                "kinds должен содержать хотя бы один тип из user, chat и channel."))

    if callback is None:
        return MenuRule(context(), menu, text=text,
                        kinds=kinds or [], **rule)

    def clicked(value):
        return callback(_menu_context(menu, value))

    if "target" in rule:
        rule["replace"] = True
    if rule.get("provider"):
        return WidgetRule(context(), "ui.menu.add", callback,
                          menu=menu, text=text, kinds=kinds or [], **rule)
    raw = rule.get("dynamic") or rule.get("submenu")
    return MenuRule(context(), menu, callback if raw else clicked,
                    text=text, kinds=kinds or [], **rule)


def _menu_context(menu, value):
    from . import tl
    from .models import chat_from_native, message_from_native
    chat = value.get("chat")
    message = value.get("message")
    selected_text = value.get("selected_text", "")
    rich = value.get("selected_rich_text")
    entities = ()
    if selected_text and rich:
        try:
            decoded = tl.decode(base64.b64decode(rich, validate=True), "TextWithEntities")
        except (TypeError, ValueError):
            decoded = None
        if decoded is not None and decoded.text == selected_text:
            entities = tuple(decoded.entities)
    return MenuContext(
        str(value.get("account_id", "")),
        chat_from_native(chat) if chat else None,
        message_from_native(message) if message else None,
        menu=menu,
        window=str(value.get("window", "")),
        topic_id=value.get("topic_id") or None,
        selected_messages=tuple(
            MenuMessageRef(int(item["chat_id"]), item["message_id"])
            for item in value.get("selected_messages", ())),
        selected_text=selected_text, selected_entities=entities)

@dataclass(frozen=True)
class PanelContext:
    """The account and chat of the panel the user actually clicked."""

    account_id: str
    chat: object
    panel: str
    handle: str = ""
    window: str = ""
    snapshot: dict | None = None


def _panel_parameters(panel, text, tooltip, width, priority, enabled, visible, chat, kinds, icon):
    _choice(panel, ("chat.top_bar", "compose", "search.actions"), "panel")
    if not isinstance(text, str) or not text.strip() or len(text.encode("utf-16-le")) > 64:
        raise ValueError("Текст кнопки: непустая строка до 32 единиц UTF-16.")
    if not isinstance(tooltip, str) or len(tooltip.encode("utf-16-le")) > 512:
        raise ValueError("Подсказка кнопки: строка до 256 единиц UTF-16.")
    if type(width) is not int or not 32 <= width <= 160:
        raise ValueError("width: целое число от 32 до 160.")
    if type(priority) is not int or not -10000 <= priority <= 10000:
        raise ValueError("priority: целое число от -10000 до 10000.")
    if type(enabled) is not bool or type(visible) is not bool:
        raise ValueError("enabled и visible должны быть bool.")
    if icon is not None and (panel != "chat.top_bar" or icon != "notes"):
        raise ValueError(tr("The notes icon is available in the chat top bar.",
                            "Иконка заметок доступна в верхней панели чата."))
    if kinds is not None:
        if isinstance(kinds, str):
            raise ValueError("kinds: список из user, chat, channel.")
        kinds = list(kinds)
        if not kinds or any(kind not in _CHAT_KINDS for kind in kinds):
            raise ValueError("kinds: непустой список из user, chat, channel.")
    account_id = chat_id = ""
    if chat is not None:
        account_id = str(getattr(chat, "account_id", ""))
        chat_id = str(getattr(chat, "id", ""))
        if not account_id.isascii() or not account_id.isdecimal() or int(account_id) <= 0 \
                or not chat_id.isascii() or not chat_id.isdecimal() or int(chat_id) <= 0:
            raise TypeError("chat должен быть Chat из desktop.client с аккаунтом и ID.")
    return {"panel": panel, "text": text.strip(), "tooltip": tooltip, "width": width,
            "priority": priority, "enabled": enabled, "visible": visible,
            "account_id": account_id, "chat_id": chat_id, "kinds": kinds or [],
            **({"icon": icon} if icon is not None else {})}


class PanelButton(WidgetRule):
    """A native button in a documented Telegram panel, removed on unload.

    Higher priorities receive space first. Buttons that do not fit are
    hidden; they never cover Telegram's controls. Optional chat/kinds filters
    apply to every open window. callback receives a PanelContext.
    Native icons use the panel's built-in size. The text labels the overflow action.
    """

    def __init__(self, panel, text, callback, *, tooltip="", width=40, priority=0,
                 enabled=True, visible=True, chat=None, kinds=None, icon=None):
        if not callable(callback):
            raise TypeError(tr("callback must be callable.", "callback должен быть функцией."))
        self.panel = panel
        self._chat = chat
        self._kinds = None if kinds is None else list(kinds) if not isinstance(kinds, str) else kinds
        self._parameters = _panel_parameters(panel, text, tooltip, width, priority,
                                              enabled, visible, chat, self._kinds, icon)

        def clicked(value):
            from .models import chat_from_native
            parameters = self._parameters
            if self.removed or not parameters["visible"] or not parameters["enabled"] \
                    or value.get("panel") != self.panel:
                return
            account_id = str(value["account_id"])
            target = chat_from_native(value["chat"])
            if target.account_id != account_id:
                raise ValueError("Аккаунт панели не совпадает с аккаунтом чата.")
            if parameters["account_id"] and (parameters["account_id"] != account_id
                    or parameters["chat_id"] != str(target.id)):
                return
            if parameters["kinds"] and target.kind not in parameters["kinds"]:
                return
            return callback(PanelContext(account_id, target, self.panel, str(value.get("handle", "")),
                                         str(value.get("window", "")), value.get("snapshot")))

        super().__init__(context(), "ui.panel.add", clicked, **self._parameters)

    def update(self, text=None, tooltip=None, width=None, priority=None, enabled=None, visible=None):
        with self.owner.manager.runtime.lock:
            if self.removed or not self.owner.active:
                raise ObjectDestroyed("Кнопка удалена или плагин уже выгружен.")
            changes = {"text": text, "tooltip": tooltip, "width": width,
                       "priority": priority, "enabled": enabled, "visible": visible}
            values = {key: value for key, value in changes.items() if value is not None}
            candidate = {**self._parameters, **values}
            parameters = _panel_parameters(self.panel, candidate["text"], candidate["tooltip"],
                                           candidate["width"], candidate["priority"], candidate["enabled"],
                                           candidate["visible"], self._chat, self._kinds, candidate.get("icon"))
            self.owner.manager.runtime.submit_ui(self.owner, "ui.panel.add", rule_id=self.id, **parameters)
            self._parameters = parameters

    def show(self):
        self.update(visible=True)

    def hide(self):
        self.update(visible=False)


def add_panel_button(panel, text, callback, *, tooltip="", width=40, priority=0,
                     enabled=True, visible=True, chat=None, kinds=None, icon=None):
    return PanelButton(panel, text, callback, tooltip=tooltip, width=width, priority=priority,
                       enabled=enabled, visible=visible, chat=chat, kinds=kinds, icon=icon)
