"""Convert common HTML/Markdown formatting to typed Telegram entities and back."""

import html
from html.parser import HTMLParser
import re
from urllib.parse import urlsplit

from . import tl


_STYLES = {
    "bold": "messageEntityBold", "italic": "messageEntityItalic",
    "underline": "messageEntityUnderline", "strike": "messageEntityStrike",
    "spoiler": "messageEntitySpoiler", "code": "messageEntityCode",
    "pre": "messageEntityPre", "link": "messageEntityTextUrl",
}
_HTML_TAGS = {
    "b": "bold", "strong": "bold", "i": "italic", "em": "italic",
    "u": "underline", "s": "strike", "del": "strike", "code": "code",
    "pre": "pre", "a": "link", "tg-spoiler": "spoiler",
}
_MARKDOWN = {"**": "bold", "__": "italic", "--": "underline",
             "~~": "strike", "||": "spoiler", "`": "code", "```": "pre"}
_MD_TOKEN = re.compile(r"\\.|\[([^\]\n]+)\]\(([^\s)]+)\)|```|\*\*|__|--|~~|\|\||`")


def _length(text):
    return len(text.encode("utf-16-le")) // 2


def _link(value):
    if not value or any(ord(character) < 32 for character in value):
        return ""
    try:
        scheme = urlsplit(value).scheme.lower()
    except ValueError:
        return ""
    return value if scheme in ("http", "https", "tg", "mailto") else ""


class _Builder:
    def __init__(self):
        self.parts = []
        self.entities = []
        self.offset = 0

    def add(self, text):
        self.parts.append(text)
        self.offset += _length(text)

    def entity(self, kind, start, argument=""):
        if self.offset == start or (kind == "link" and not _link(argument)):
            return
        extra = {"url": argument} if kind == "link" else {"language": argument} if kind == "pre" else {}
        self.entities.append(getattr(tl, _STYLES[kind])(offset=start, length=self.offset - start, **extra))

    def result(self):
        self.entities.sort(key=lambda item: (item.offset, -item.length))
        return tl.textWithEntities(text="".join(self.parts), entities=self.entities)


class _Html(HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.builder = _Builder()
        self.stack = []

    def handle_data(self, data):
        self.builder.add(data)

    def handle_starttag(self, tag, attrs):
        if tag == "br":
            self.builder.add("\n")
        elif tag in _HTML_TAGS:
            if tag == "code" and any(name == "pre" for name, _, _ in self.stack):
                return
            attrs = dict(attrs)
            self.stack.append((tag, self.builder.offset, attrs.get("href") or ""))

    def handle_endtag(self, tag):
        for index in range(len(self.stack) - 1, -1, -1):
            name, start, argument = self.stack[index]
            if name == tag:
                del self.stack[index]
                self.builder.entity(_HTML_TAGS[tag], start, argument)
                break


def parse_html(source):
    """Parse common Telegram formatting tags into a TL TextWithEntities."""
    parser = _Html()
    parser.feed(source)
    parser.close()
    for tag, start, argument in reversed(parser.stack):
        parser.builder.entity(_HTML_TAGS[tag], start, argument)
    return parser.builder.result()


def parse_markdown(source):
    """Parse exteraGram-style paired delimiters, code blocks and links."""
    builder = _Builder()
    matches = tuple(_MD_TOKEN.finditer(source))
    last = {match.group(): match.start() for match in matches}
    pair = {}
    waiting = []
    for match in matches:
        token = match.group()
        if token not in _MARKDOWN:
            continue
        if waiting and waiting[-1][0] == token:
            _, start = waiting.pop()
            pair[start] = match.start()
            pair[match.start()] = start
        elif (not waiting or waiting[-1][0] not in ("`", "```")) and last[token] > match.start():
            waiting.append((token, match.start()))

    cursor = 0
    stack = []
    for match in matches:
        token = match.group()
        builder.add(source[cursor:match.start()])
        cursor = match.end()
        other = pair.get(match.start())
        if other is not None and other > match.start():
            stack.append((token, builder.offset))
        elif other is not None:
            _, start = stack.pop()
            builder.entity(_MARKDOWN[token], start)
        elif stack and stack[-1][0] in ("`", "```"):
            builder.add(token[1:] if token == "\\`" else token)
        elif token.startswith("\\"):
            builder.add(token[1:])
        elif match[1] is not None:
            start = builder.offset
            builder.add(match[1])
            builder.entity("link", start, match[2])
        else:
            builder.add(token)
    builder.add(source[cursor:])
    return builder.result()


def _render(value, delimiters, escape):
    positions = {0: 0}
    offset = 0
    for index, character in enumerate(value.text, 1):
        offset += _length(character)
        positions[offset] = index
    spans = []
    for entity in value.entities:
        start = positions.get(entity.offset)
        finish = positions.get(entity.offset + entity.length)
        pair = delimiters(entity)
        if pair and start is not None and finish is not None and start < finish:
            spans.append((start, finish, pair))
    boundaries = sorted({0, len(value.text), *(pos for a, b, _ in spans for pos in (a, b))})
    spans.sort(key=lambda span: (span[0], -span[1], span[2]))
    result = []
    opened = []
    for a, b in zip(boundaries, boundaries[1:]):
        active = [span for span in spans if span[0] <= a < span[1]]
        common = 0
        for previous, following in zip(opened, active):
            if previous != following:
                break
            common += 1
        result.extend(pair[1] for _, _, pair in reversed(opened[common:]))
        result.extend(pair[0] for _, _, pair in active[common:])
        result.append(escape(value.text[a:b], active))
        opened = active
    result.extend(pair[1] for _, _, pair in reversed(opened))
    return "".join(result)


def to_html(value):
    """Render supported entities as HTML, escaping text and URLs."""
    tags = {"bold": "b", "italic": "i", "underline": "u", "strike": "s",
            "spoiler": "tg-spoiler", "code": "code", "pre": "pre"}
    mapping = {_STYLES[kind]: (f"<{tag}>", f"</{tag}>") for kind, tag in tags.items()}

    def delimiters(entity):
        if entity.constructor_name == _STYLES["link"] and _link(entity.url):
            return f'<a href="{html.escape(entity.url, quote=True)}">', "</a>"
        return mapping.get(entity.constructor_name)

    return _render(value, delimiters, lambda text, _: html.escape(text))


def to_markdown(value):
    """Render supported entities with the same delimiters as parse_markdown."""
    mapping = {_STYLES[kind]: (token, token) for token, kind in _MARKDOWN.items()}

    def delimiters(entity):
        if entity.constructor_name == _STYLES["link"] and _link(entity.url):
            url = entity.url.replace(")", "%29").replace(" ", "%20")
            return "[", f"]({url})"
        return mapping.get(entity.constructor_name)

    def escape(text, spans):
        if any(pair[0] in ("`", "```") for _, _, pair in spans):
            return text.replace("`", "\\`")
        return re.sub(r"([\\*_~|\x60\[\]-])", r"\\\1", text)

    return _render(value, delimiters, escape)
