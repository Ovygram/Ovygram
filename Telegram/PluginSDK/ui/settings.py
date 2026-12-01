from __future__ import annotations

from dataclasses import dataclass, field
from collections.abc import Awaitable, Callable
from typing import Literal


@dataclass(frozen=True)
class Header:
    text: str


@dataclass(frozen=True)
class Button:
    key: str
    text: str
    on_click: Callable[[], object]


@dataclass(frozen=True)
class Link(Button):
    """Open a settings page, dialog or other surface through on_click."""

    description: str = ""


@dataclass(frozen=True)
class Switch:
    key: str
    text: str
    default: bool = False


@dataclass(frozen=True)
class Input:
    key: str
    text: str
    default: str = ""
    save_on: Literal["button", "blur"] = field(default="blur", kw_only=True)


@dataclass(frozen=True)
class Selector:
    key: str
    text: str
    items: list[str]
    default: int = 0


@dataclass(frozen=True)
class AutoSwitch:
    key: str
    text: str
    default: bool = False
    visible_when: tuple[str, bool | str] | None = None
    enabled_when: tuple[str, bool | str] | None = None


@dataclass(frozen=True)
class SavedInput:
    key: str
    text: str
    default: str = ""
    masked: bool = False
    visible_when: tuple[str, bool | str] | None = None
    enabled_when: tuple[str, bool | str] | None = None
    save_on: Literal["button", "blur"] = field(default="blur", kw_only=True)


@dataclass(frozen=True)
class PopupSelector:
    key: str
    text: str
    options: list[tuple[str, str]] | Callable[[], list[tuple[str, str]] | Awaitable[list[tuple[str, str]]]]
    default: str
    visible_when: tuple[str, bool | str] | None = None
    enabled_when: tuple[str, bool | str] | None = None


@dataclass(frozen=True)
class MultiSelector:
    key: str
    text: str
    options: list[tuple[str, str]] | Callable[[], list[tuple[str, str]] | Awaitable[list[tuple[str, str]]]]
    default: list[str] = field(default_factory=list)
    visible_when: tuple[str, bool | str] | None = None
    enabled_when: tuple[str, bool | str] | None = None


@dataclass(frozen=True)
class Page:
    key: str
    text: str
    fields: list[Switch | Input | Selector | AutoSwitch | SavedInput | PopupSelector | MultiSelector | Header | Page]
