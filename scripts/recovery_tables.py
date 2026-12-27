#!/usr/bin/env python3
"""Collect each board's partition table under the name the GitHub release carries it, for repairing a hub over USB.

    recovery_tables.py --board "A B" --boards-dir boards-out --version 2.0.0 --out recovery

A hub that lost power while its table was rewritten boots again once the table alone is written back at 0x8000; the
merged image at 0x0 would erase its settings. A wrong table would lose them too, so each one has to match the board's
partition CSV entry for entry. The name does not start with OpenShock_, as the images to flash at 0x0 do.
"""

import argparse
import sys
from pathlib import Path

from utils import partitions
from utils.boards import board_names
from utils.files import atomic_write_bytes

# What RELEASE.md and docs/STORAGE.md tell the user to write the file to.
DOCUMENTED_OFFSET = 0x8000


def table_name(board: str, version: str) -> str:
    return f'partition-table_{board}_{version}.bin'


def collect(board: str, boards_dir: Path, version: str, out: Path) -> Path:
    """Check one board's table and copy it. Raises SystemExit, OSError or ValueError when it is not the right one."""
    offset = partitions.partition_table_offset(board)
    if offset != DOCUMENTED_OFFSET:
        raise ValueError(f'the table goes to 0x{offset:x}, but the recovery instructions say 0x{DOCUMENTED_OFFSET:x}')
    source = boards_dir / board / 'partition-table.bin'
    data = source.read_bytes()
    try:
        partitions.check_table(data, partitions.partition_csv_for(board))
    except ValueError as err:
        raise ValueError(f'{source} {err}') from err
    target = out / table_name(board, version)
    atomic_write_bytes(target, data)
    return target


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--board', required=True, action='append', help='board name(s); repeatable, whitespace-separated')
    ap.add_argument('--boards-dir', required=True, type=Path, help='what package_boards.py wrote: one <board>/ each')
    ap.add_argument('--version', required=True, help='firmware version, for the file names')
    ap.add_argument('--out', required=True, type=Path, help='directory to write the tables into')
    args = ap.parse_args(argv)

    names = board_names(args.board)
    args.out.mkdir(parents=True, exist_ok=True)
    failed = []
    for board in names:
        try:
            print(f'{board}: {collect(board, args.boards_dir, args.version, args.out)}', flush=True)
        except (SystemExit, OSError, ValueError) as err:
            print(f'{board}: {err}', file=sys.stderr, flush=True)
            failed.append(board)
    if failed:
        print(f'error: no recovery table for: {", ".join(failed)}', file=sys.stderr, flush=True)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
