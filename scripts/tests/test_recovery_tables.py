"""Tests for scripts/recovery_tables.py and the binary partition table check it relies on."""

import hashlib
import re
import struct

import pytest
import recovery_tables
from support import ROOT

from utils import partitions
from utils.boards import all_boards

CSV = ROOT / 'partitions' / 'ota_4mb.csv'
# partitions/ota_4mb.csv spelled out in the values ESP-IDF writes, so the check is not compared with itself.
ENTRIES = [
    ('nvs', 0x01, 0x02, 0x009000, 0x005000, 0),
    ('otadata', 0x01, 0x00, 0x00E000, 0x002000, 0),
    ('app0', 0x00, 0x10, 0x010000, 0x1A0000, 0),
    ('app1', 0x00, 0x11, 0x1B0000, 0x1A0000, 0),
    ('cfg', 0x01, 0x02, 0x350000, 0x003000, 0),
    ('www', 0x40, 0x00, 0x353000, 0x09D000, 0),
    ('coredump', 0x01, 0x03, 0x3F0000, 0x010000, 0),
]


def make_table(entries=ENTRIES, md5=True):
    data = b''.join(struct.pack('<2sBBII16sI', b'\xaa\x50', t, s, o, z, n.encode(), f) for n, t, s, o, z, f in entries)
    if md5:
        data += b'\xeb\xeb' + b'\xff' * 14 + hashlib.md5(data).digest()
    return data.ljust(partitions.TABLE_SIZE, b'\xff')


def replaced(index, **changes):
    fields = dict(zip(('name', 'type', 'subtype', 'offset', 'size', 'flags'), ENTRIES[index], strict=True))
    entry = tuple({**fields, **changes}.values())
    return [*ENTRIES[:index], entry, *ENTRIES[index + 1 :]]


def write_tables(boards_dir, tables):
    for board, data in tables.items():
        (boards_dir / board).mkdir(parents=True)
        (boards_dir / board / 'partition-table.bin').write_bytes(data)


def run(tmp_path, boards):
    args = ['--board', ' '.join(boards), '--boards-dir', str(tmp_path / 'boards'), '--version', '2.0.0']
    return recovery_tables.main([*args, '--out', str(tmp_path / 'recovery')])


def test_the_table_of_this_firmware_is_accepted():
    assert partitions.parse_table(make_table()) == ENTRIES
    partitions.check_table(make_table(), CSV)


@pytest.mark.parametrize(
    'data, error',
    [
        (b'', 'is 0 bytes'),
        (make_table()[:-1], 'bytes, not 3072'),
        (b'\xff' * partitions.TABLE_SIZE, 'no partition entry at 0x0'),
        (make_table(md5=False), 'no partition entry at 0xe0'),
        (make_table().replace(b'coredump', b'coredumq'), 'wrong MD5'),
        (make_table()[:-1] + b'\0', 'data after its MD5'),
        (make_table(ENTRIES[:-1]), 'does not match'),
        (make_table(replaced(6, size=0x8000)), 'does not match'),
        (make_table(replaced(6, flags=1)), 'does not match'),
        # The table of a 1.x hub: the same geometry, other types.
        (make_table(replaced(4, name='config', subtype=0x82)), 'does not match'),
        (make_table(replaced(5, name='static0', type=0x01, subtype=0x82)), 'does not match'),
    ],
)
def test_any_other_table_is_refused(data, error):
    with pytest.raises(ValueError, match=error):
        partitions.check_table(data, CSV)


def test_every_board_gets_its_table(tmp_path):
    boards = all_boards()
    write_tables(tmp_path / 'boards', {board: make_table() for board in boards})
    assert run(tmp_path, boards) == 0
    written = {path.name: path.read_bytes() for path in (tmp_path / 'recovery').iterdir()}
    assert written == {f'partition-table_{board}_2.0.0.bin': make_table() for board in boards}


def test_a_missing_or_wrong_table_fails_the_run_and_is_not_written(tmp_path, capsys):
    write_tables(
        tmp_path / 'boards', {'OpenShock-Core-V1': make_table(ENTRIES[:-1]), 'OpenShock-Core-V2': make_table()}
    )
    assert run(tmp_path, ['OpenShock-Core-V1', 'NodeMCU-32S', 'OpenShock-Core-V2']) == 1
    assert 'no recovery table for: OpenShock-Core-V1, NodeMCU-32S' in capsys.readouterr().err
    assert [path.name for path in (tmp_path / 'recovery').iterdir()] == ['partition-table_OpenShock-Core-V2_2.0.0.bin']


def test_a_board_with_its_table_elsewhere_is_refused(tmp_path, monkeypatch, capsys):
    write_tables(tmp_path / 'boards', {'OpenShock-Core-V2': make_table()})
    monkeypatch.setattr(partitions, 'partition_table_offset', lambda board: 0x10000)
    assert run(tmp_path, ['OpenShock-Core-V2']) == 1
    assert 'the recovery instructions say 0x8000' in capsys.readouterr().err


def test_the_release_notes_name_the_file_and_the_offset():
    text = (ROOT / 'RELEASE.md').read_text(encoding='utf-8')
    name = recovery_tables.table_name('[board]', '[version]')
    assert f'esptool write_flash 0x{recovery_tables.DOCUMENTED_OFFSET:x} {name}' in text


def test_the_release_job_attaches_the_tables():
    package = (ROOT / '.github/actions/package-firmware/action.yml').read_text(encoding='utf-8')
    workflow = (ROOT / '.github/workflows/ci-build.yml').read_text(encoding='utf-8')
    assert 'name: recovery_tables' in package and 'name: recovery_tables' in workflow
    assert 'table="recovery/partition-table_${name#OpenShock_}"' in workflow
    assert re.search(r'gh release upload "\$TAG" .*"\$\{tables\[@\]\}"', workflow)
