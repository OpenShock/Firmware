"""tools/sdlog/sdlog.py against the golden card image the firmware's own writer produced.

tools/sdlog/testdata/golden comes from the diagnostics host test ("Golden card image" in
components/diagnostics/host_test/main/test_sdlayout.cpp); regenerate it there when the format changes.
"""

import json
import shutil
import struct
import tracemalloc
import zlib
from collections.abc import Iterable
from pathlib import Path

import pytest
import sdlog

GOLDEN = Path(__file__).resolve().parents[2] / 'tools' / 'sdlog' / 'testdata' / 'golden'


@pytest.fixture
def card() -> sdlog.ImageDirSource:
    return sdlog.ImageDirSource(GOLDEN)


def test_golden_card_classifies_as_ours(card: sdlog.ImageDirSource) -> None:
    kind, info = sdlog.classify(card)
    assert kind == 'ours'
    assert info is not None
    assert info.epoch == 0x0BADC0DE
    assert info.ring_blocks == 1_564_664
    assert info.superblock.board == 'Host-Test-Board'
    assert info.superblock.fw_version == '1.6.0-test'


def test_head_and_records(card: sdlog.ImageDirSource) -> None:
    _, info = sdlog.classify(card)
    assert info is not None
    head = sdlog.recover_head(card, info)
    assert head.block is not None and head.block.seq == 2 and not head.scanned

    scan = sdlog.LogScan()
    records = list(sdlog.iter_records(card, info, head, scan))
    assert scan.blocks == 3 and scan.records == len(records) and not scan.invalid
    types = [r.type for r in records]
    assert types[:2] == ['mount', 'boot']
    assert types.count('boot') == 2
    assert 'unmount' in types and 'dropped' in types and 'dump_stored' in types

    logs = [r for r in records if r.type == 'log']
    assert logs[0].fields == {'level': 'I', 'tag': 'main', 'message': 'Board: Host-Test-Board (ESP32-S3)'}
    cut = next(r for r in logs if r.fields['tag'] == 'esp-tls')
    assert cut.truncated and set(cut.fields['message']) == {'z'} and len(cut.fields['message']) < 700
    assert [r.boot for r in logs][-1] == 1


def test_wall_time_only_within_a_synced_boot(card: sdlog.ImageDirSource) -> None:
    _, info = sdlog.classify(card)
    assert info is not None
    records = list(sdlog.iter_records(card, info, sdlog.recover_head(card, info)))
    clock = sdlog.WallClock(records)

    rf = next(r for r in records if r.type == 'log' and r.fields['tag'] == 'RFTransmitter')
    sync = next(r for r in records if r.type == 'time_sync')
    expected = (sync.fields['unix_us'] + (6000 - 5000) * 1000) / 1e6
    wall = clock.at(rf)
    assert wall is not None and wall.timestamp() == pytest.approx(expected)

    panic = next(r for r in records if r.type == 'log' and r.boot == 1)
    assert clock.at(panic) is None
    assert sdlog.format_time(panic, None) == 'b1+1.500s'


def test_wall_time_uses_the_nearest_sync() -> None:
    def record(uptime_ms: int, kind: str = 'log', **fields: object) -> sdlog.Record:
        return sdlog.Record(0, 0, uptime_ms, kind, fields)

    # The clock drifted by a second between the two
    clock = sdlog.WallClock(
        [record(1000, 'time_sync', unix_us=1_000_000), record(9000, 'time_sync', unix_us=10_000_000)]
    )
    walls = {up: clock.at(record(up)) for up in (0, 1000, 4000, 6000, 9000, 10_000)}
    seconds = {up: wall.timestamp() for up, wall in walls.items() if wall is not None}
    assert seconds == {0: 0, 1000: 1, 4000: 4, 6000: 7, 9000: 10, 10_000: 11}


def test_dump_command_writes_logs_and_the_coredump(tmp_path: Path) -> None:
    assert sdlog.main(['dump', str(GOLDEN), str(tmp_path)]) == 0

    text = (tmp_path / 'log.txt').read_text()
    assert 'E RFTransmitter: Failed to send command' in text
    assert 'b1+1.500s E main: PANIC: something broke' in text
    assert '--- crash dump 0 stored in slot 0 (3000 bytes, from boot 0)' in text

    lines = [json.loads(line) for line in (tmp_path / 'log.jsonl').read_text().splitlines()]
    assert any(e['type'] == 'dropped' and e['records'] == 3 and e['bytes'] == 150 for e in lines)

    dump = (tmp_path / 'coredumps' / 'b0_0.elf').read_bytes()
    assert dump == bytes((i * 7 + 3) & 0xFF for i in range(3000))

    summary = (tmp_path / 'summary.txt').read_text()
    assert 'boot 1: reset panic' in summary
    assert 'task loopTask, pc 0x400d1234' in summary
    assert 'torn or damaged blocks: 0' in summary


def test_image_round_trips(tmp_path: Path, card: sdlog.ImageDirSource) -> None:
    assert sdlog.cmd_image(str(GOLDEN), tmp_path / 'img') == 0
    copy = sdlog.ImageDirSource(tmp_path / 'img')
    for lba in (0, sdlog.DUMP_LBA, sdlog.LOG_LBA, sdlog.LOG_LBA + 8, sdlog.DUMP_LBA + 2048):
        assert copy.read(lba, 4) == card.read(lba, 4)


def test_damaged_superblock_pair_makes_the_card_foreign(tmp_path: Path) -> None:
    shutil.copytree(GOLDEN, tmp_path / 'card')
    # Rewrite the log superblock backup with a different (validly sealed) epoch: an interrupted format.
    extent = tmp_path / 'card' / 'extents' / f'{sdlog.LOG_LBA}.bin'
    data = bytearray(extent.read_bytes())
    backup = bytearray(data[512:1024])
    backup[12:16] = (0x12345678).to_bytes(4, 'little')
    backup[0x1FC:0x200] = zlib.crc32(bytes(backup[:0x1FC])).to_bytes(4, 'little')
    data[512:1024] = backup
    extent.write_bytes(bytes(data))
    assert sdlog.classify(sdlog.ImageDirSource(tmp_path / 'card'))[0] == 'foreign'


def test_blank_card(tmp_path: Path) -> None:
    (tmp_path / 'extents').mkdir()
    (tmp_path / 'card.json').write_text('{"card_sectors": 4194304}')
    assert sdlog.classify(sdlog.ImageDirSource(tmp_path)) == ('blank', None)


# ---------------------------------------------------------------------------------------------------------------------
# Synthetic rings. The firmware's host test (test_sdlayout.cpp) recovers the head in the same cases.


class RingSource(sdlog.Source):
    """A card whose ring holds the blocks up to `head_seq`, generated as they are read. `bad` positions are damaged."""

    EPOCH = 0x1234

    def __init__(self, ring_blocks: int, head_seq: int, bad: Iterable[int] = ()) -> None:
        self.card_sectors = sdlog.LOG_LBA + sdlog.RING_DATA_START + ring_blocks
        superblock = sdlog.Superblock(b'', self.EPOCH, ring_blocks, sdlog.LOG_LBA, 0, 0, 0, bytes(6), '', '')
        self.card = sdlog.Card(self.card_sectors, self.EPOCH, 0, ring_blocks, superblock)
        self.head_seq = head_seq
        self.bad = frozenset(bad)
        self.reads = 0

    def block(self, position: int) -> bytes:
        n = self.card.ring_blocks
        seq = self.head_seq - (self.head_seq - position) % n
        if seq < 0 or position in self.bad:
            return bytes(sdlog.SECTOR)
        message = f'block {seq}'.encode()
        payload = struct.pack('<BBHIBB', 1, 0, 6 + len(message), 0, 3, 0) + message
        header = sdlog.BLOCK.pack(sdlog.BLOCK_MAGIC, self.EPOCH, seq, 0, len(payload), 0, seq)
        sector = (header + payload).ljust(0x1FC, b'\0')
        return sector + struct.pack('<I', zlib.crc32(sector))

    def read(self, lba: int, count: int = 1) -> bytes:
        self.reads += 1
        first = lba - self.card.ring_lba(0)
        return b''.join(self.block(first + i) for i in range(count))


FULL_SIZE = 1_564_664  # The ring of a 1 GiB card


def recovered_seq(src: RingSource) -> int | None:
    block = sdlog.recover_head(src, src.card).block
    return None if block is None else block.seq


@pytest.mark.parametrize(
    'bad',
    [
        [0],  # Looked like an empty ring
        range(8),
        range(100),
        [FULL_SIZE // 256],  # On the search path; the head came out at 6110
        range(FULL_SIZE // 256, FULL_SIZE // 256 + 8),
        range(6000, 6500),
        range(9000, 9600),
    ],
)
def test_damage_does_not_hide_newer_blocks(bad: Iterable[int]) -> None:
    src = RingSource(FULL_SIZE, 9999, bad)
    assert recovered_seq(src) == 9999
    assert src.reads < 9000


@pytest.mark.parametrize('ring_blocks', [8, 16, 64, 72, 256, 4096])
def test_head_is_found_at_every_kind_of_position(ring_blocks: int) -> None:
    n = ring_blocks
    for head in {0, 1, 6, 7, 8, n // 2, n - 2, n - 1, n, n + 1, n + n // 2, 2 * n - 2, 2 * n - 1, 2 * n, 5 * n + 3}:
        src = RingSource(n, head)
        result = sdlog.recover_head(src, src.card)
        assert result.block is not None and result.block.seq == head and not result.scanned
        # Torn right after the head: a write that was cut short
        torn = RingSource(n, head, [(head + 1 + i) % n for i in range(min(8, n - 1))])
        assert recovered_seq(torn) == head


def test_undamaged_head_takes_a_fraction_of_a_second() -> None:
    for head in (0, 9999, FULL_SIZE - 1, FULL_SIZE, 3 * FULL_SIZE + 777_777):
        src = RingSource(FULL_SIZE, head)
        assert recovered_seq(src) == head
        assert src.reads < 200


def test_scan_of_a_32_gb_ring_is_bounded() -> None:
    n = 60_000_000
    src = RingSource(n, n + 41_234_567, range(41_234_000, 41_234_500))
    assert recovered_seq(src) == n + 41_234_567
    assert src.reads < 20_000
    src = RingSource(n, 5_000_000, range(1000))
    result = sdlog.recover_head(src, src.card)
    assert result.scanned and result.block is not None and result.block.seq == 5_000_000
    assert src.reads < 20_000


def test_scan_starts_from_the_block_that_gave_the_damage_away() -> None:
    assert recovered_seq(RingSource(FULL_SIZE, 199, range(100))) == 199  # All of the log lies between two samples


def test_torn_block_after_the_head_keeps_the_older_lap() -> None:
    n = 4096
    src = RingSource(n, n + 99, [100])
    scan = sdlog.LogScan()
    records = list(sdlog.iter_records(src, src.card, sdlog.recover_head(src, src.card), scan))
    assert [r.seq for r in records] == [*range(101, n), *range(n, n + 100)]
    assert scan.blocks == n - 1 and scan.invalid == 1 and scan.invalid_positions == [100]


def test_reading_a_large_ring_streams() -> None:
    n = 40_000
    src = RingSource(n, 3 * n + 5)
    tracemalloc.start()
    try:
        clock = sdlog.WallClock(sdlog.iter_records(src, src.card, sdlog.recover_head(src, src.card)))
        count = sum(clock.at(r) is None for r in sdlog.iter_records(src, src.card, sdlog.recover_head(src, src.card)))
        peak = tracemalloc.get_traced_memory()[1]
    finally:
        tracemalloc.stop()
    assert count == n
    assert peak < 8 * 2**20  # The blocks alone are 20 MB


def test_image_extents_are_read_on_demand(tmp_path: Path) -> None:
    (tmp_path / 'extents').mkdir()
    (tmp_path / 'card.json').write_text('{"card_sectors": 4194304}')
    with open(tmp_path / 'extents' / '100.bin', 'wb') as f:
        f.truncate(32 * 2**20)
        f.seek(512)
        f.write(b'x' * 512)
    tracemalloc.start()
    try:
        src = sdlog.ImageDirSource(tmp_path)
        assert src.read(99, 4) == bytes(1024) + b'x' * 512 + bytes(512)
        assert src.read(100 + 2 * 32 * 1024 - 1, 2) == bytes(1024)  # Past the end of the extent
        peak = tracemalloc.get_traced_memory()[1]
    finally:
        tracemalloc.stop()
    assert peak < 2**20


def test_image_refuses_a_used_directory(tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    target = tmp_path / 'img'
    (target / 'extents').mkdir(parents=True)
    (target / 'extents' / '532488.bin').write_bytes(b'another card')
    assert sdlog.main(['image', str(GOLDEN), str(target)]) == 1
    assert 'not an empty directory' in capsys.readouterr().err
    assert [f.name for f in (target / 'extents').iterdir()] == ['532488.bin']
    assert not (target / 'card.json').exists()
