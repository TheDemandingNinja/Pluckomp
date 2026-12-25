"""XCI game card images: the card header points at a root HFS0 whose entries (update, normal, secure, logo) are
HFS0 partitions themselves. Game NCAs live in `secure`."""

import struct

from . import FormatError
from .pfs import read_partition
from .storage import Storage

HEADER_SIZE = 0x200
KEY_AREA_SIZE = 0x1000


def header_offset(storage: Storage) -> int | None:
    """Where the card header is, or None when this is no XCI. Some dumps put the 0x1000-byte card key area first."""
    for base in (0, KEY_AREA_SIZE):
        if storage.size >= base + HEADER_SIZE and storage.read(base + 0x100, 4) == b"HEAD":
            return base
    return None


def read_xci(storage: Storage) -> dict[str, Storage]:
    """The files of the secure partition. The others are not opened: `update` holds a system update, and tools that
    trim or merge images leave empty or cut partitions there."""
    base = header_offset(storage)
    if base is None:
        raise FormatError("not an XCI: no HEAD magic at 0x100 or 0x1100")
    root_offset = struct.unpack("<Q", storage.read(base + 0x130, 8))[0]
    root = read_partition(storage.sub(base + root_offset, storage.size - base - root_offset), clip=True)
    if "secure" not in root:
        raise FormatError("the XCI has no secure partition")
    return read_partition(root["secure"])
