"""Tests for scripts/stage_release.py: a release run that failed at any step can be repeated, git and gh faked."""

import json
import subprocess

import pytest
import stage_release
from support import fails_with

TAG = '2.0.0-rc.1'


class FakeRemote:
    """The tags and releases on GitHub, behind the git and gh commands the script runs."""

    def __init__(self, tags=(TAG,), releases=(), fail_on=None):
        self.tags = set(tags)
        self.releases = {r['tag_name']: r for r in releases}
        self.fail_on = fail_on
        self.commands = []

    def __call__(self, cmd):
        self.commands.append(cmd)
        out = ''
        if self.fail_on in cmd:
            return subprocess.CompletedProcess(cmd, 1, '', 'boom')
        if cmd[0] == 'git':
            out = ''.join(f'abc\t{t}\n' for t in self.tags if f'refs/tags/{t}' == cmd[-1])
        elif cmd[1] == 'api':
            out = json.dumps(list(self.releases.values()))
        elif cmd[2] == 'create':
            assert cmd[3] not in self.releases
            assert {'--draft', '--verify-tag'} <= set(cmd)
            self.releases[cmd[3]] = {'tag_name': cmd[3], 'draft': True}
        return subprocess.CompletedProcess(cmd, 0, out, '')


@pytest.fixture
def files(tmp_path):
    (tmp_path / 'release.json').write_text('{}', encoding='utf-8')
    (tmp_path / 'release-notes.md').write_text('notes', encoding='utf-8')
    (tmp_path / 'meta.json').write_text(json.dumps({'tag': TAG, 'prerelease': 'true'}), encoding='utf-8')
    return tmp_path


def test_a_pushed_tag_gets_a_draft(files):
    remote = FakeRemote()
    stage_release.stage('o/r', files, remote)
    assert remote.releases[TAG]['draft']
    assert '--prerelease=true' in remote.commands[-1]


@pytest.mark.parametrize('step', ['ls-remote', 'api', 'create'])
def test_a_run_that_failed_at_a_step_can_be_repeated(files, capsys, step):
    remote = FakeRemote(fail_on=step)
    with fails_with(capsys, 'failed: boom'):
        stage_release.stage('o/r', files, remote)
    remote.fail_on = None
    stage_release.stage('o/r', files, remote)
    assert remote.releases[TAG]['draft']


def test_an_existing_draft_is_updated_not_duplicated(files):
    remote = FakeRemote(releases=[{'tag_name': TAG, 'draft': True}])
    stage_release.stage('o/r', files, remote)
    assert [c[2] for c in remote.commands if c[:2] == ['gh', 'release']] == ['upload', 'edit']


def test_a_published_release_is_left_alone(files, capsys):
    remote = FakeRemote(releases=[{'tag_name': TAG, 'draft': False}])
    with fails_with(capsys, 'already released'):
        stage_release.stage('o/r', files, remote)
    assert not [c for c in remote.commands if c[:2] == ['gh', 'release']]


def test_a_tag_that_was_never_pushed_is_explained(files, capsys):
    with fails_with(capsys, f'Tag {TAG} is not on the remote'):
        stage_release.stage('o/r', files, FakeRemote(tags=()))


@pytest.mark.parametrize('name', ['release.json', 'release-notes.md', 'meta.json'])
def test_missing_release_files_are_named(files, capsys, name):
    (files / name).unlink()
    with fails_with(capsys, f'{name} is missing'):
        stage_release.stage('o/r', files, FakeRemote())
