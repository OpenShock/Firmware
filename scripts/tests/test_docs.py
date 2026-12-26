"""The documentation and editor files that repeat something the repository defines elsewhere."""

import re

import pytest
from support import ROOT

from utils.boards import all_boards, group_variants


def read(path):
    return (ROOT / path).read_text(encoding='utf-8')


def test_the_documented_python_version_is_the_pinned_one():
    assert f'| Python | {read(".python-version").strip()} (`.python-version`) |' in read('docs/DEVELOPING.md')


@pytest.mark.parametrize('path', ['docs/DEVELOPING.md', '.github/actions/build-firmware/action.yml'])
def test_documented_build_variants_exist(path):
    named = set(re.findall(r'\besp32\w*-[0-9a-f]{8}\b', read(path)))
    assert named
    assert named <= {v.id for v in group_variants(all_boards())}


def test_the_vs_code_board_picker_offers_every_board():
    options = re.search(r'"id": "board".*?"options": \[(.*?)\]', read('.vscode/tasks.json'), re.S)
    assert options
    assert sorted(re.findall(r'"([^"]+)"', options.group(1))) == sorted(all_boards())


@pytest.mark.parametrize('path', ['docs/DEVELOPING.md', 'docs/STORAGE.md', 'certificates/README.md'])
def test_no_guide_names_the_old_build_system(path):
    assert '.pio' not in read(path)


def test_the_flashing_instructions_warn_about_the_erased_config():
    text = read('RELEASE.md')
    assert text.index("erases the hub's configuration") < text.index('write_flash 0x0')
