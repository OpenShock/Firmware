"""Read the ESP-IDF partition table CSV a board builds with, so tools don't hard-code offsets and sizes."""

import hashlib
import re
import struct
from pathlib import Path
from typing import TypedDict

from .boards import sdkconfig_value
from .paths import ROOT

# ESP-IDF's default CONFIG_PARTITION_TABLE_OFFSET.
DEFAULT_PARTITION_TABLE_OFFSET = 0x8000

# The captive-portal asset image partition (partitions/ota_4mb.csv), written by gen_staticfs.py and merged by merge_image.py.
WWW_PARTITION = 'www'


class Partition(TypedDict):
    type: str
    subtype: str
    offset: int
    size: int


def partition_csv_for(board: str) -> Path:
    name = sdkconfig_value(board, 'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME')
    if not name:
        raise SystemExit(f'error: no CONFIG_PARTITION_TABLE_CUSTOM_FILENAME for board {board!r}')
    return ROOT / name


def partition_table_offset(board: str) -> int:
    value = sdkconfig_value(board, 'CONFIG_PARTITION_TABLE_OFFSET')
    return int(value, 0) if value else DEFAULT_PARTITION_TABLE_OFFSET


def read_partitions(csv_path: Path) -> dict[str, Partition]:
    """Partitions by name. Every entry must give an explicit offset."""
    partitions: dict[str, Partition] = {}
    for raw in csv_path.read_text(encoding='utf-8').splitlines():
        line = raw.split('#', 1)[0].strip()
        if not line:
            continue
        fields = [f.strip() for f in line.split(',')]
        if len(fields) < 5:
            raise SystemExit(f'error: malformed partition line in {csv_path}: {raw!r}')
        name, ptype, subtype, offset, size = fields[:5]
        where = f'partition {name!r} in {csv_path}'
        if not offset:
            raise SystemExit(f'error: {where} has no explicit offset')
        partitions[name] = {
            'type': ptype,
            'subtype': subtype,
            'offset': _parse_offset(offset, where),
            'size': _parse_size(size, where),
        }
    return partitions


def _parse_offset(offset: str, where: str) -> int:
    try:
        return int(offset, 0)
    except ValueError:
        raise SystemExit(f'error: {where} has a bad offset {offset!r}') from None


def _parse_size(size: str, where: str) -> int:
    m = re.fullmatch(r'(0x[0-9a-fA-F]+|\d+)([KM]?)', size)
    if not m:
        raise SystemExit(f'error: {where} has an unsupported size {size!r}')
    value = int(m.group(1), 0)
    return value * {'': 1, 'K': 1024, 'M': 1024 * 1024}[m.group(2)]


def first_app_partition(partitions: dict[str, Partition]) -> Partition:
    apps = [p for p in partitions.values() if p['type'] == 'app']
    if not apps:
        raise SystemExit('error: partition table has no app partition')
    return min(apps, key=lambda p: p['offset'])


def www_partition(partitions: dict[str, Partition], where: str) -> Partition:
    """The `www` partition; `where` names the table in the error (a path, or 'the partition table for <board>')."""
    try:
        return partitions[WWW_PARTITION]
    except KeyError:
        raise SystemExit(f'error: {where} has no {WWW_PARTITION} partition') from None


# The binary table, as ESP-IDF's gen_esp32part.py writes it: 32-byte entries, an MD5 entry over them, 0xFF to the end.
TABLE_SIZE = 0xC00
_ENTRY = struct.Struct('<2sBBII16sI')
_ENTRY_MAGIC = b'\xaa\x50'
_MD5_PREFIX = b'\xeb\xeb' + b'\xff' * 14

_TYPES = {'app': 0x00, 'data': 0x01}
_SUBTYPES = {
    'app': {'factory': 0x00, **{f'ota_{n}': 0x10 + n for n in range(16)}},
    'data': {'ota': 0x00, 'phy': 0x01, 'nvs': 0x02, 'coredump': 0x03, 'spiffs': 0x82, 'littlefs': 0x83},
}

# name, type, subtype, offset, size, flags
TableEntry = tuple[str, int, int, int, int, int]


def parse_table(data: bytes) -> list[TableEntry]:
    """The entries of a binary partition table. Raises ValueError unless the bootloader would accept all of it."""
    if len(data) != TABLE_SIZE:
        raise ValueError(f'is {len(data)} bytes, not {TABLE_SIZE}')
    entries: list[TableEntry] = []
    for offset in range(0, TABLE_SIZE, _ENTRY.size):
        raw = data[offset : offset + _ENTRY.size]
        if raw.startswith(_MD5_PREFIX):
            if raw[len(_MD5_PREFIX) :] != hashlib.md5(data[:offset]).digest():
                raise ValueError('has a wrong MD5')
            if data[offset + _ENTRY.size :].strip(b'\xff'):
                raise ValueError('has data after its MD5')
            return entries
        magic, ptype, subtype, start, size, label, flags = _ENTRY.unpack(raw)
        if magic != _ENTRY_MAGIC:
            raise ValueError(f'has no partition entry at 0x{offset:x}')
        entries.append((label.rstrip(b'\0').decode('ascii', 'replace'), ptype, subtype, start, size, flags))
    raise ValueError('has no MD5')


def check_table(data: bytes, csv_path: Path) -> None:
    """Raise ValueError unless this binary table is exactly the one `csv_path` describes."""

    def number(text: str, names: dict[str, int]) -> int:
        return names[text] if text in names else int(text, 0)

    expected = [
        (
            name,
            number(p['type'], _TYPES),
            number(p['subtype'], _SUBTYPES.get(p['type'], {})),
            p['offset'],
            p['size'],
            0,  # read_partitions() reads no flags, so a table that sets one is refused
        )
        for name, p in read_partitions(csv_path).items()
    ]
    if parse_table(data) != expected:
        raise ValueError(f'does not match {csv_path.name}')
