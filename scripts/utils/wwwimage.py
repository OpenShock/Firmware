"""The `www` image: the captive-portal assets as one read-only directory tree the firmware maps and serves.

Mirrors components/www/include/www/WwwImage.h. This is the format firmware 2.0 reads and writes, byte for byte, so it
never changes here alone: components/www/host_test/golden holds an image 2.0's packer wrote, and the tests hold both
the packer and the parser to it.

All fields are little-endian.

    header (64 B)
      magic      u32     'OSWW' as little-endian bytes
      version    u16     1
      node_count u16     number of nodes, the root and directories included
      dir_len    u32     bytes of nodes + string table (+ padding to 4)
      image_len  u32     bytes of the whole image, header to the end of the last body's padding
      image_hash u8[32]  sha256 of the first image_len bytes, this field zeroed
      reserved   u8[16]  zero
    node (16 B) x node_count
      name_off   u16   offset into the string table
      flags      u16   bit0 directory, bit1 immutable (files only; long cache)
      offset     u32   directory: index of its first child; file: body offset from the start of the image
      size       u32   directory: number of children; file: body bytes
      reserved   u32   zero
    string table: NUL-terminated names, one path component each (no '/'), no ASCII uppercase
    bodies: in node order, each padded to 4 bytes

Node 0 is the root directory (empty name). A directory's children are one contiguous run of nodes, strictly
sorted by name (byte order), and the runs are laid out breadth-first: walking the nodes in order, each directory's
run starts where the previous one ended, the first right after the root. Every body is gzipped; there is no flag
for it. Names are lowercase: the packer folds ASCII letters, and the firmware folds the request path the same way,
so URL case never matters.

The reader checks image_len against what it was given, verifies image_hash over exactly those bytes, and only then
reads the rest of the header and the node table, so nothing it parses is unauthenticated. image_len must equal the
end of the last body's padding (the header and directory alone for an image without files). Anything after
image_len (the rest of the partition) is ignored.

Everything is 4-byte aligned. The output is a pure function of the entries: no timestamps, sorted order, so an
unchanged frontend gives a byte-identical image and the device can skip re-flashing it.
"""

import argparse
import hashlib
import struct
from collections import deque
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path

MAGIC = 0x5757534F  # 'OSWW'
VERSION = 1
HEADER_LEN = 64
NODE_LEN = 16
HEADER_FORMAT = '<IHHII32s16s'
NODE_FORMAT = '<HHIII'
IMAGE_LEN_OFFSET = 12
IMAGE_HASH_OFFSET = 16
IMAGE_HASH_LEN = 32
HEADER_RESERVED_LEN = 16
ALIGN = 4

FLAG_DIRECTORY = 1 << 0
FLAG_IMMUTABLE = 1 << 1

MAX_NAME_LEN = 255  # the string table is addressed by u16; this keeps a name comfortably below it

# SvelteKit puts every asset with a content hash in its name under _app/immutable/: such a file never changes under
# the same path, so browsers may cache it for long.
IMMUTABLE_PREFIXES = ('_app/immutable/',)


class WwwImageError(ValueError):
    pass


def is_immutable(path: str) -> bool:
    """Whether an asset at this (relative, forward-slash) path gets the immutable flag (long browser cache)."""
    return path.startswith(IMMUTABLE_PREFIXES)


@dataclass(frozen=True)
class Entry:
    path: str
    data: bytes  # gzipped
    immutable: bool = False

    @property
    def flags(self) -> int:
        return FLAG_IMMUTABLE if self.immutable else 0


def read_tree(directory: Path, encode: Callable[[bytes], bytes] | None = None) -> list[Entry]:
    """Every file under `directory` as an entry at its relative path, in sorted order, `encode` applied to each body."""
    entries = []
    for file in sorted(p for p in directory.rglob('*') if p.is_file()):
        rel = file.relative_to(directory).as_posix()
        data = file.read_bytes()
        entries.append(Entry(rel, encode(data) if encode else data, immutable=is_immutable(rel)))
    return entries


def _pad(length: int) -> int:
    return (-length) % ALIGN


def _check_path(path: str) -> list[bytes]:
    """The path's components, encoded. Raises WwwImageError for anything the firmware would not look up."""
    if not path or path.startswith('/') or '\\' in path or '//' in path or path.endswith('/'):
        raise WwwImageError(f'bad asset path {path!r}: no leading or trailing slash, forward slashes only')
    parts = path.split('/')
    if any(part in ('.', '..') for part in parts):
        raise WwwImageError(f'bad asset path {path!r}: no . or .. components')
    # bytes.lower() folds ASCII only, which is exactly what the firmware does to the request path
    encoded = [part.encode('utf-8').lower() for part in parts]
    if any(len(part) > MAX_NAME_LEN or b'\0' in part for part in encoded):
        raise WwwImageError(f'bad asset path {path!r}: at most {MAX_NAME_LEN} bytes per name, no NUL')
    return encoded


class _Dir:
    __slots__ = ('children',)

    def __init__(self) -> None:
        self.children: dict[bytes, _Dir | Entry] = {}


def _build_tree(entries: list[Entry]) -> _Dir:
    root = _Dir()
    for entry in entries:
        *dirs, leaf = _check_path(entry.path)
        node = root
        for name in dirs:
            child = node.children.get(name)
            if child is None:
                child = _Dir()
                node.children[name] = child
            elif not isinstance(child, _Dir):
                raise WwwImageError(f'{entry.path!r}: {name.decode()!r} is both a file and a directory')
            node = child
        existing = node.children.get(leaf)
        if isinstance(existing, _Dir):
            raise WwwImageError(f'{entry.path!r}: {leaf.decode()!r} is both a file and a directory')
        if existing is not None:
            raise WwwImageError(f'duplicate asset path {entry.path!r}')
        node.children[leaf] = entry
    return root


def pack(entries: list[Entry]) -> bytes:
    """The image bytes for these entries. Raises WwwImageError on a bad, duplicate or conflicting path."""
    root = _build_tree(entries)

    # Breadth-first layout: node 0 is the root; each directory's children are one sorted run, allocated in node order.
    # A node is [name, flags, offset, size, data]; data is None for a directory.
    nodes: list[list] = [[b'', FLAG_DIRECTORY, 0, 0, None]]
    queue: deque[tuple[_Dir, int]] = deque([(root, 0)])
    while queue:
        directory, index = queue.popleft()
        names = sorted(directory.children)
        nodes[index][2] = len(nodes)
        nodes[index][3] = len(names)
        for name in names:
            child = directory.children[name]
            if isinstance(child, _Dir):
                nodes.append([name, FLAG_DIRECTORY, 0, 0, None])
                queue.append((child, len(nodes) - 1))
            else:
                nodes.append([name, child.flags, 0, len(child.data), child.data])
    if len(nodes) > 0xFFFF:
        raise WwwImageError('too many nodes')

    strings = bytearray()
    name_offsets: dict[bytes, int] = {}
    for name, *_ in nodes:
        if name not in name_offsets:
            name_offsets[name] = len(strings)
            strings += name + b'\0'
    if len(strings) > 0xFFFF:
        raise WwwImageError('string table too large')

    dir_len = NODE_LEN * len(nodes) + len(strings)
    dir_len += _pad(dir_len)

    body_offset = HEADER_LEN + dir_len
    table = bytearray()
    bodies = bytearray()
    for name, flags, offset, size, data in nodes:
        if data is not None:
            offset = body_offset + len(bodies)
            bodies += data
            bodies += b'\0' * _pad(len(data))
        table += struct.pack(NODE_FORMAT, name_offsets[name], flags, offset, size, 0)

    dir_bytes = bytes(table) + bytes(strings)
    dir_bytes += b'\0' * (dir_len - len(dir_bytes))
    after_header = dir_bytes + bytes(bodies)
    image_len = HEADER_LEN + len(after_header)
    reserved = b'\0' * HEADER_RESERVED_LEN
    header = struct.pack(
        HEADER_FORMAT, MAGIC, VERSION, len(nodes), dir_len, image_len, b'\0' * IMAGE_HASH_LEN, reserved
    )
    image_hash = hashlib.sha256(header + after_header).digest()
    header = struct.pack(HEADER_FORMAT, MAGIC, VERSION, len(nodes), dir_len, image_len, image_hash, reserved)
    return header + after_header


def compute_hash(image: bytes) -> bytes:
    """image_hash for these image bytes (exactly image_len of them): sha256 with the hash field zeroed."""
    zeroed = image[:IMAGE_HASH_OFFSET] + b'\0' * IMAGE_HASH_LEN + image[IMAGE_HASH_OFFSET + IMAGE_HASH_LEN :]
    return hashlib.sha256(zeroed).digest()


@dataclass(frozen=True)
class Image:
    entries: tuple[Entry, ...]  # every file, with its full path, depth-first
    image_hash: bytes
    node_count: int
    size: int  # image_len: bytes of the image, header to the end of the last body's padding

    def find(self, path: str) -> Entry | None:
        """Case-insensitive for ASCII, as on the device."""
        folded = path.encode('utf-8').lower()
        return next((e for e in self.entries if e.path.encode('utf-8') == folded), None)


def parse(data: bytes) -> Image:
    """Decode and fully validate an image (what the firmware checks at mount). Raises WwwImageError."""
    if len(data) < HEADER_LEN:
        raise WwwImageError('too short for a header')
    magic, version, count, dir_len, image_len, image_hash, reserved = struct.unpack_from(HEADER_FORMAT, data, 0)
    if magic != MAGIC:
        raise WwwImageError(f'bad magic 0x{magic:08X}')
    if version != VERSION:
        raise WwwImageError(f'unsupported version {version}')
    if image_len % ALIGN or image_len < HEADER_LEN or image_len > len(data):
        raise WwwImageError('image length out of range')
    data = data[:image_len]
    # Authenticate first: everything below parses bytes the hash already covers
    if compute_hash(data) != image_hash:
        raise WwwImageError('image hash mismatch')
    if dir_len % ALIGN or dir_len < NODE_LEN * count or HEADER_LEN + dir_len > image_len:
        raise WwwImageError('directory length out of range')
    if reserved != b'\0' * HEADER_RESERVED_LEN:
        raise WwwImageError('reserved header field not zero')
    if count == 0:
        raise WwwImageError('no root node')
    strings_start = HEADER_LEN + NODE_LEN * count
    strings = data[strings_start : HEADER_LEN + dir_len]
    body_start = HEADER_LEN + dir_len

    nodes = [struct.unpack_from(NODE_FORMAT, data, HEADER_LEN + NODE_LEN * index) for index in range(count)]
    names: list[bytes] = []
    next_run = 1
    end = body_start
    for index, (name_off, flags, offset, size, node_reserved) in enumerate(nodes):
        if name_off >= len(strings):
            raise WwwImageError(f'node {index}: name offset out of range')
        nul = strings.find(b'\0', name_off)
        if nul < 0:
            raise WwwImageError(f'node {index}: unterminated name')
        name = strings[name_off:nul]
        if index == 0:
            if name or not flags & FLAG_DIRECTORY:
                raise WwwImageError('node 0 is not the root directory')
        elif not name or b'/' in name or name in (b'.', b'..') or name != name.lower():
            raise WwwImageError(f'node {index}: bad name {name!r}')
        if flags & ~(FLAG_DIRECTORY | FLAG_IMMUTABLE):
            raise WwwImageError(f'node {index}: unknown flags 0x{flags:04X}')
        if node_reserved:
            raise WwwImageError(f'node {index}: reserved field not zero')
        if flags & FLAG_DIRECTORY:
            if flags & FLAG_IMMUTABLE:
                raise WwwImageError(f'node {index}: immutable directory')
            if offset != next_run or size > count - next_run:
                raise WwwImageError(f'node {index}: bad child run')
            next_run += size
        else:
            if offset < body_start or offset % ALIGN or offset + size > len(data):
                raise WwwImageError(f'node {index}: body out of range')
            end = max(end, offset + size + _pad(size))
        names.append(name)
    if end != image_len:
        raise WwwImageError('image length does not match the bodies')
    if next_run != count:
        raise WwwImageError('unreachable nodes')
    for index, (_, flags, offset, size, _) in enumerate(nodes):
        if flags & FLAG_DIRECTORY:
            run = names[offset : offset + size]
            if any(a >= b for a, b in zip(run, run[1:], strict=False)):
                raise WwwImageError(f'node {index}: children not strictly increasing')

    entries: list[Entry] = []

    def walk(index: int, prefix: bytes) -> None:
        _, _, first, child_count, _ = nodes[index]
        for child in range(first, first + child_count):
            _, flags, offset, size, _ = nodes[child]
            path = prefix + names[child]
            if flags & FLAG_DIRECTORY:
                walk(child, path + b'/')
            else:
                entries.append(Entry(path.decode('utf-8'), data[offset : offset + size], bool(flags & FLAG_IMMUTABLE)))

    walk(0, b'')
    return Image(tuple(entries), image_hash, count, image_len)


def main(argv: list[str] | None = None) -> int:
    """``wwwimage.py <dir> <out.bin>``: pack a directory as-is. Test fixtures only; the build uses gen_staticfs.py."""
    ap = argparse.ArgumentParser(description='Pack a directory into a www image without gzipping (test fixtures)')
    ap.add_argument('directory', type=Path)
    ap.add_argument('output', type=Path)
    args = ap.parse_args(argv)

    args.output.write_bytes(pack(read_tree(args.directory)))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
