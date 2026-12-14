import re
from dataclasses import field, dataclass, replace

from . import tl

# Characters not allowed in a file name on Windows, plus control characters.
_UNSAFE_NAME = re.compile(r'[\x00-\x1f<>:"/\\|?*]')
_MAX_NAME_BYTES = 180
_WINDOWS_RESERVED = frozenset({
    "con", "prn", "aux", "nul",
    *(f"com{i}" for i in range(1, 10)),
    *(f"lpt{i}" for i in range(1, 10)),
})


def _trim_utf8_bytes(text, limit):
    encoded = text.encode("utf-8")
    if len(encoded) <= limit:
        return text
    return encoded[:limit].decode("utf-8", "ignore")


def safe_file_name(name, fallback):
    """Makes a file name sent by someone else safe to join with a directory.

    Keeps only the last path component, drops characters Windows forbids,
    avoids Windows reserved device names, caps UTF-8 byte length for
    255-byte filesystems, and falls back when nothing usable is left.
    """
    name = str(name or "").replace("\\", "/").rsplit("/", 1)[-1]
    name = _UNSAFE_NAME.sub("_", name).strip(" .")
    if not name:
        return str(fallback)
    stem, dot, ext = name.partition(".")
    if stem.lower() in _WINDOWS_RESERVED:
        name = "_" + name
    if len(name.encode("utf-8")) > _MAX_NAME_BYTES:
        base, sep, suffix = name.rpartition(".")
        if sep and base and 0 < len(suffix.encode("utf-8")) <= 32:
            keep = _trim_utf8_bytes(base, _MAX_NAME_BYTES - len(suffix.encode("utf-8")) - 1).rstrip(" .")
            name = f"{keep}.{suffix}" if keep else _trim_utf8_bytes(name, _MAX_NAME_BYTES).rstrip(" .")
        else:
            name = _trim_utf8_bytes(name, _MAX_NAME_BYTES).rstrip(" .")
    return name or str(fallback)


@dataclass(frozen=True)
class Account:
    id: str
    user_id: int
    name: str
    active: bool = False
    test_mode: bool = False


@dataclass(frozen=True)
class Chat:
    account_id: str
    id: int
    name: str
    input_peer: tl.TLObject
    kind: str


@dataclass(frozen=True)
class User:
    account_id: str
    id: int
    first_name: str
    last_name: str
    username: str = ""
    access_hash: int = 0


@dataclass(frozen=True)
class Attachment:
    account_id: str
    location: tl.TLObject
    dc_id: int
    size: int
    name: str
    mime_type: str = "application/octet-stream"
    source: tl.TLObject | None = None
    message_chat_id: int | None = None
    message_id: int | None = None


@dataclass(frozen=True)
class Message:
    account_id: str
    id: int
    chat_id: int
    text: str
    date: int
    outgoing: bool
    attachment: Attachment | None = None
    raw: tl.TLObject | None = None
    edit_date: int | None = None

    @property
    def edited(self) -> bool:
        return bool(self.edit_date)


@dataclass(frozen=True)
class Event:
    account_id: str
    message: Message | None = None
    chat: Chat | None = None
    message_ids: tuple[int, ...] = ()
    chat_id: int | None = None
    update: tl.TLObject | None = None
    details: dict = field(default_factory=dict)


@dataclass(frozen=True)
class Progress:
    account_id: str
    transferred: int
    total: int


def peer_id(peer):
    if peer.constructor_name == "peerUser":
        return peer.user_id
    if peer.constructor_name == "peerChat":
        return peer.chat_id | (1 << 48)
    if peer.constructor_name == "peerChannel":
        return peer.channel_id | (2 << 48)
    raise ValueError("Unknown peer type.")


def attachment(account_id, media):
    if media is None:
        return None
    document = getattr(media, "document", None)
    if document is not None and document.constructor_name == "document":
        name = safe_file_name(next((item.file_name for item in document.attributes
                                    if item.constructor_name == "documentAttributeFilename"), ""),
                              document.id)
        return Attachment(account_id, tl.inputDocumentFileLocation(
            id=document.id, access_hash=document.access_hash,
            file_reference=document.file_reference, thumb_size=""), document.dc_id,
            document.size, name, document.mime_type, document)
    photo = getattr(media, "photo", None)
    if photo is not None and photo.constructor_name == "photo":
        sizes = [item for item in photo.sizes if item.constructor_name in ("photoSize", "photoSizeProgressive")]
        if sizes:
            size = max(sizes, key=lambda item: item.w * item.h)
            length = size.size if hasattr(size, "size") else max(size.sizes, default=0)
            return Attachment(account_id, tl.inputPhotoFileLocation(
                id=photo.id, access_hash=photo.access_hash,
                file_reference=photo.file_reference, thumb_size=size.type), photo.dc_id,
                length, f"{photo.id}.jpg", "image/jpeg", photo)
    return None


def message_from_tl(account_id, value):
    chat_id = peer_id(value.peer_id)
    media = attachment(account_id, getattr(value, "media", None))
    if media is not None:
        media = replace(media, message_chat_id=chat_id, message_id=value.id)
    edit_date = getattr(value, "edit_date", None)
    return Message(account_id, value.id, chat_id, getattr(value, "message", ""),
                   value.date, getattr(value, "out", False),
                   media, value, int(edit_date) if edit_date else None)


def chat_from_native(value):
    import base64
    return Chat(value["account_id"], int(value["id"]), value["name"],
                tl.decode(base64.b64decode(value["input_peer"]), "InputPeer"), value["kind"])


def message_from_native(value):
    import base64
    media = value.get("attachment")
    file = None
    if media is not None:
        file = Attachment(value["account_id"],
            tl.decode(base64.b64decode(media["location"]), "InputFileLocation"),
            media["dc_id"], int(media["size"]),
            safe_file_name(media["name"], media.get("id") or value["id"]), media["mime_type"],
            message_chat_id=int(value["chat_id"]), message_id=int(value["id"]))
    edit_date = value.get("edit_date")
    return Message(value["account_id"], int(value["id"]), int(value["chat_id"]),
                   value["text"], value["date"], value["outgoing"], file,
                   edit_date=int(edit_date) if edit_date else None)
