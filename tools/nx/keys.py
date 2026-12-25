"""prod.keys / title.keys parsing. Values never leave this module in text form: errors name the key, not its value."""

import re
from pathlib import Path

from . import FormatError

MAX_BYTES = 16 << 20    # a title.keys of thousands of games is a few hundred KB
RIGHTS_ID = re.compile(r"[0-9a-f]{32}")


def read_lines(path: Path) -> dict[str, bytes]:
    if path.stat().st_size > MAX_BYTES:
        raise FormatError(f"{path.name} is too large for a keys file")
    data = path.read_bytes()
    encoding = "utf-16" if data[:2] in (b"\xff\xfe", b"\xfe\xff") else "utf-8-sig"
    values = {}
    for line in data.decode(encoding, errors="replace").splitlines():
        name, sep, value = line.split("#", 1)[0].split(";", 1)[0].partition("=")
        try:
            if sep:
                values[name.strip().lower()] = bytes.fromhex(value.strip())
        except ValueError:
            pass
    return values


class Keys:
    def __init__(self, values: dict[str, bytes]):
        self._values = values

    @classmethod
    def load(cls, path: Path) -> "Keys":
        """The keys in `path`, and the title keys of a title.keys beside it (dump tools write both). Lines that are not
        `name = hex` are passed over: get() names a key that is needed and missing."""
        values = {}
        beside = path.with_name("title.keys")
        try:
            if beside.is_file():
                values.update(read_lines(beside))
        except (FormatError, OSError):
            pass    # only a help: a game whose ticket is there does not need it
        values.update(read_lines(path))
        if "header_key" not in values:
            raise FormatError(f"the keys file {path.name} has no header_key; choose the prod.keys dumped from your console")
        return cls(values)

    def title_keys(self) -> dict[bytes, bytes]:
        """Encrypted title keys by rights id, as title.keys lists them: `<rights id> = <title key>`."""
        return {bytes.fromhex(name): value for name, value in self._values.items()
                if RIGHTS_ID.fullmatch(name) and len(value) == 16}

    def get(self, name: str, size: int = 16) -> bytes:
        value = self._values.get(name)
        if value is None:
            raise FormatError(f"the keys file has no {name}; dump the keys again from a console on a newer firmware")
        if len(value) != size:
            raise FormatError(f"{name} in the keys file is {len(value)} bytes, expected {size}")
        return value
