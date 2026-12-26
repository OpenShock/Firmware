"""Tests for scripts/legacy_cdn.py: the rollout to 1.x hubs, with both servers and the storage faked.

The rule under test: the pointer moves only when everything a hub will need is known to be there.
"""

import hashlib
import json

import gen_staticfs
import legacy_cdn
import pytest
import requests
from support import ROOT, fails_with

from utils import wwwimage

VERSION = '2.0.0-dev.1'
BOARDS = ['BoardA', 'BoardB']
DOMAIN = 'repo.openshock.dev'
SHA = 'a' * 40
OLD_POINTER = b'1.7.0-develop+01234567\n'


@pytest.fixture(autouse=True)
def fakes(monkeypatch):
    monkeypatch.setattr(legacy_cdn, 'all_boards', lambda: list(BOARDS))
    monkeypatch.setattr(legacy_cdn.time, 'sleep', lambda seconds: None)
    monkeypatch.setattr(legacy_cdn, 'is_ancestor', lambda commit, of: False)


@pytest.fixture(scope='module')
def portal(tmp_path_factory):
    """The two portal images, packed by the build's own code from the same assets."""
    out = tmp_path_factory.mktemp('portal')
    entries = [wwwimage.Entry('index.html', gen_staticfs.gzip_bytes(b'<!doctype html>'))]
    gen_staticfs.pack_image(entries, out / 'www.bin', 64 * 1024)
    gen_staticfs.pack_legacy_image(entries, out / 'staticfs.bin', gen_staticfs.legacy_partition_size())
    return {name: (out / name).read_bytes() for name in ('www.bin', 'staticfs.bin')}


@pytest.fixture
def artifacts(tmp_path, portal):
    root = tmp_path / 'artifacts'
    (root / 'firmware_staticfs').mkdir(parents=True)
    (root / 'firmware_merged').mkdir()
    for name, data in portal.items():
        (root / 'firmware_staticfs' / name).write_bytes(data)
    for board in BOARDS:
        build = root / 'firmware_boards' / board
        build.mkdir(parents=True)
        for name in ('app.bin', 'bootloader.bin', 'partition-table.bin'):
            (build / name).write_bytes(f'{board} {name}'.encode())
        (root / 'firmware_merged' / f'OpenShock_{board}_{VERSION}.bin').write_bytes(b'merged')
    return root


@pytest.fixture
def tree(artifacts, tmp_path):
    out = tmp_path / 'upload'
    legacy_cdn.assemble(VERSION, BOARDS, artifacts, out)
    return out


class FakeWeb:
    """URL -> body; anything else is a 404."""

    def __init__(self, pages=None):
        self.pages = dict(pages or {})
        self.asked = []

    def __call__(self, url):
        self.asked.append(url)
        if url not in self.pages:
            raise legacy_cdn.FetchError(f'{url} returned HTTP 404')
        return self.pages[url]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def release_url(board):
    return f'https://{DOMAIN}/2/firmware/versions/{VERSION}/{board}'


def repository(artifacts):
    """The repository server after a good publish, as OtaUpdateManager sees it."""
    www = (artifacts / 'firmware_staticfs' / 'www.bin').read_bytes()
    web = FakeWeb()
    for board in BOARDS:
        app = (artifacts / 'firmware_boards' / board / 'app.bin').read_bytes()
        listed = []
        for kind, data in (('app', app), ('staticfs', www)):
            url = f'https://files.example/{board}/{kind}.bin'
            web.pages[url] = data
            listed.append({'type': kind, 'url': url, 'sha256Hash': digest(data)})
        web.pages[release_url(board)] = json.dumps({'version': VERSION, 'artifacts': listed}).encode()
    return web


def legacy_site(tree):
    files = [p for p in tree.rglob('*') if p.is_file()]
    base = f'https://firmware.openshock.org/{VERSION}'
    return FakeWeb({f'{base}/{p.relative_to(tree).as_posix()}': p.read_bytes() for p in files})


# --- assemble ---


def test_the_tree_is_what_1x_firmware_reads(tree, portal):
    assert (tree / 'boards.txt').read_text(encoding='utf-8').splitlines() == BOARDS
    for board in BOARDS:
        assert (tree / board / 'app.bin').read_bytes() == f'{board} app.bin'.encode()
        # littlefs although the version is 2.x: 1.x OTA code mounts it
        assert (tree / board / 'staticfs.bin').read_bytes() == portal['staticfs.bin']
        lines = (tree / board / 'hashes.sha256.txt').read_text(encoding='utf-8').splitlines()
        hashes = {name: value for value, name in (line.split() for line in lines)}
        assert set(hashes) == {'./app.bin', './bootloader.bin', './partitions.bin', './staticfs.bin', './firmware.bin'}
        for name, value in hashes.items():
            assert value == digest((tree / board / name).read_bytes())


@pytest.mark.parametrize('version', ['1.9.0', '3.0.0', 'latest'])
def test_only_a_2x_version_is_assembled(artifacts, tmp_path, capsys, version):
    with fails_with(capsys, 'only takes the 2.x-numbered bridge'):
        legacy_cdn.assemble(version, BOARDS, artifacts, tmp_path / 'upload')


def test_a_partial_build_is_refused(artifacts, tmp_path, capsys):
    with fails_with(capsys, 'this build has none of: BoardB'):
        legacy_cdn.assemble(VERSION, ['BoardA'], artifacts, tmp_path / 'upload')


@pytest.mark.parametrize(
    'name, other, error',
    [
        ('staticfs.bin', 'www.bin', 'staticfs.bin is .* bytes, not the'),
        ('www.bin', 'staticfs.bin', 'www.bin is not a www image'),
    ],
)
def test_a_portal_image_in_the_other_format_is_refused(artifacts, tmp_path, portal, capsys, name, other, error):
    (artifacts / 'firmware_staticfs' / name).write_bytes(portal[other])
    with fails_with(capsys, error):
        legacy_cdn.assemble(VERSION, BOARDS, artifacts, tmp_path / 'upload')


def test_a_littlefs_image_that_does_not_mount_is_refused(artifacts, tmp_path, portal, capsys):
    (artifacts / 'firmware_staticfs' / 'staticfs.bin').write_bytes(b'\xff' * len(portal['staticfs.bin']))
    with fails_with(capsys, 'not a 1.x littlefs portal image'):
        legacy_cdn.assemble(VERSION, BOARDS, artifacts, tmp_path / 'upload')


@pytest.mark.parametrize('empty', [True, False])
def test_a_missing_artifact_is_refused(artifacts, tmp_path, capsys, empty):
    app = artifacts / 'firmware_boards' / 'BoardB' / 'app.bin'
    app.unlink()
    if empty:
        app.touch()
    with fails_with(capsys, 'Missing or empty artifact'):
        legacy_cdn.assemble(VERSION, BOARDS, artifacts, tmp_path / 'upload')


# --- verify: the repository server ---


def verify(artifacts, web):
    legacy_cdn.verify_repository(VERSION, BOARDS, artifacts, web, DOMAIN)


def test_the_server_asked_is_the_one_compiled_in():
    assert legacy_cdn.device_repo_domain() == DOMAIN
    assert legacy_cdn.DEVICE_CA_BUNDLE.is_file()
    # The lookup is the firmware's own
    source = (ROOT / 'components' / 'ota' / 'src' / 'OtaUpdateManager.cpp').read_text(encoding='utf-8')
    assert '#define OPENSHOCK_FW_REPO_API_PREFIX "/2/firmware"' in source
    assert 'OPENSHOCK_FW_REPO_API_PREFIX "/versions/%s/%.*s"' in source


def test_a_kconfig_without_the_domain_is_refused(tmp_path, capsys):
    kconfig = tmp_path / 'Kconfig'
    kconfig.write_text('config OPENSHOCK_FW_CDN_DOMAIN\n  string "x"\nconfig OTHER\n  default "no"\n', encoding='utf-8')
    with fails_with(capsys, 'no default for OPENSHOCK_FW_CDN_DOMAIN'):
        legacy_cdn.device_repo_domain(kconfig)


def test_a_complete_release_passes(artifacts):
    web = repository(artifacts)
    verify(artifacts, web)
    assert {release_url(b) for b in BOARDS} <= set(web.asked)


def relist(web, change):
    """Edit the last board's release document."""
    doc = json.loads(web.pages[release_url('BoardB')])
    change(doc)
    web.pages[release_url('BoardB')] = json.dumps(doc).encode()


WWW_URL = 'https://files.example/BoardB/staticfs.bin'


@pytest.mark.parametrize(
    'breakage, error',
    [
        (lambda web: web.pages.pop(release_url('BoardB')), 'HTTP 404'),
        (lambda web: web.pages.update({release_url('BoardB'): b'<html>'}), 'is not a board release'),
        (lambda web: relist(web, lambda d: d.pop('artifacts')), 'is not a board release'),
        (lambda web: relist(web, lambda d: d['artifacts'].pop()), "has no 'staticfs' artifact"),
        (lambda web: relist(web, lambda d: d['artifacts'].append(d['artifacts'][0])), "two 'app' artifacts"),
        (lambda web: relist(web, lambda d: d['artifacts'][0].update(sha256Hash='0' * 64)), "another 'app'"),
        (lambda web: web.pages.pop(WWW_URL), 'HTTP 404'),
        (lambda web: web.pages.update({WWW_URL: b'stale'}), 'does not serve what this run built'),
    ],
)
def test_one_board_a_hub_could_not_migrate_stops_the_rollout(artifacts, capsys, breakage, error):
    web = repository(artifacts)
    breakage(web)
    with fails_with(capsys, f'{error}.*pointer was not advanced'):
        verify(artifacts, web)


def test_a_release_published_to_another_server_stops_the_rollout(artifacts, capsys):
    web = repository(artifacts)
    web.pages = {url.replace(DOMAIN, 'dev.example'): body for url, body in web.pages.items()}
    with fails_with(capsys, f'https://{DOMAIN}/.*HTTP 404'):
        verify(artifacts, web)


def test_a_release_that_takes_a_moment_to_appear_is_waited_for(artifacts):
    web = repository(artifacts)
    misses = []

    def fetch(url):
        if len(misses) < 2:
            misses.append(url)
            raise legacy_cdn.FetchError('HTTP 404')
        return web(url)

    verify(artifacts, fetch)
    assert misses == [release_url('BoardA')] * 2


# --- the GET itself ---


class FakeStream:
    def __init__(self, status=200):
        self.status_code = status

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        return False

    def iter_content(self, size):
        return iter((b'a', b'b'))


def test_fetch_makes_a_plain_get(monkeypatch):
    sent = {}
    monkeypatch.setattr(legacy_cdn.requests, 'get', lambda url, **kw: sent.update(kw) or FakeStream())
    assert legacy_cdn.http_fetch('bundle.pem')('https://x/') == b'ab'
    assert sent['verify'] == 'bundle.pem'
    assert sent['allow_redirects'] is False


@pytest.mark.parametrize('status', [204, 302, 404, 500])
def test_fetch_takes_nothing_but_a_200(monkeypatch, status):
    monkeypatch.setattr(legacy_cdn.requests, 'get', lambda url, **kw: FakeStream(status))
    with pytest.raises(legacy_cdn.FetchError, match=f'HTTP {status}'):
        legacy_cdn.http_fetch()('https://x/')


def test_fetch_refuses_plain_http():
    with pytest.raises(legacy_cdn.FetchError, match='not an https URL'):
        legacy_cdn.http_fetch()('http://x/')


def test_fetch_refuses_an_endless_body(monkeypatch):
    monkeypatch.setattr(legacy_cdn, 'MAX_DOWNLOAD', 1)
    monkeypatch.setattr(legacy_cdn.requests, 'get', lambda url, **kw: FakeStream())
    with pytest.raises(legacy_cdn.FetchError, match='larger than'):
        legacy_cdn.http_fetch()('https://x/')


def test_fetch_reports_a_failed_connection(monkeypatch):
    def down(url, **kwargs):
        raise requests.ConnectionError('down')

    monkeypatch.setattr(legacy_cdn.requests, 'get', down)
    with pytest.raises(legacy_cdn.FetchError, match='down'):
        legacy_cdn.http_fetch()('https://x/')


# --- the pointer ---


@pytest.mark.parametrize('current', ['1.6.0', '1.7.0-develop+01234567', '2.0.0-dev.0', '2.0.0-0'])
def test_the_pointer_moves_to_a_higher_version(current):
    assert legacy_cdn.check_pointer(f'{current}\n'.encode(), VERSION, SHA, lambda commit, of: False)


def test_the_pointer_already_on_the_version_stays():
    assert not legacy_cdn.check_pointer(f'{VERSION}\r\n'.encode(), VERSION, SHA)


@pytest.mark.parametrize(
    'current, error',
    [
        ('', 'not a version'),
        ('<html>', 'not a version'),
        ('2.0.0-dev.2', 'not older than'),
        ('2.0.0', 'not older than'),
        ('2.0.0-dev.1+01234567', 'not older than'),
    ],
)
def test_the_pointer_does_not_move_back_or_from_something_unknown(capsys, current, error):
    with fails_with(capsys, error):
        legacy_cdn.check_pointer(current.encode(), VERSION, SHA, lambda commit, of: False)


def test_the_pointer_does_not_move_to_a_commit_it_already_contains(capsys):
    with fails_with(capsys, 'already contains'):
        legacy_cdn.check_pointer(OLD_POINTER, VERSION, SHA, lambda commit, of: (commit, of) == (SHA, '01234567'))


# --- rollout ---


class FakeStorage:
    """The CDN's storage, recording the order of what is done to it."""

    def __init__(self, pointer=OLD_POINTER, fail_on=None):
        self.pointer = pointer
        self.fail_on = fail_on
        self.calls = []

    def _call(self, name):
        self.calls.append(name)
        if self.fail_on == name:
            raise legacy_cdn.StorageError(f'{name} failed')

    def read(self, name):
        assert name == 'version-develop.txt'
        self._call('read')
        return self.pointer

    def write(self, name, data):
        assert name == 'version-develop.txt'
        self._call('write')
        self.pointer = data

    def upload(self, tree, name):
        assert name == VERSION
        self._call('upload')


@pytest.fixture
def output(tmp_path, monkeypatch):
    path = tmp_path / 'output'
    path.touch()
    monkeypatch.setenv('GITHUB_OUTPUT', str(path))
    return lambda: path.read_text(encoding='utf-8')


def run_rollout(tree, storage, web=None):
    legacy_cdn.rollout(VERSION, SHA, BOARDS, tree, storage, web or legacy_site(tree))


def test_a_rollout_advances_the_pointer_last(tree, output):
    storage = FakeStorage()
    run_rollout(tree, storage)
    assert storage.calls == ['read', 'upload', 'read', 'write', 'read']
    assert storage.pointer == f'{VERSION}\n'.encode()
    assert output() == 'advanced=true\n'


@pytest.mark.parametrize('path', ['boards.txt', 'BoardB/hashes.sha256.txt', 'BoardB/app.bin', 'BoardB/staticfs.bin'])
@pytest.mark.parametrize('body', [None, b'other'])
def test_a_file_a_1x_hub_cannot_fetch_leaves_the_pointer(tree, output, capsys, path, body):
    storage = FakeStorage()
    web = legacy_site(tree)
    url = f'https://firmware.openshock.org/{VERSION}/{path}'
    if body is None:
        del web.pages[url]
    else:
        web.pages[url] = body
    with fails_with(capsys, 'pointer was not advanced'):
        run_rollout(tree, storage, web)
    assert storage.pointer == OLD_POINTER
    assert output() == ''


@pytest.mark.parametrize('step', ['read', 'upload'])
def test_a_storage_failure_leaves_the_pointer(tree, output, capsys, step):
    storage = FakeStorage(fail_on=step)
    with fails_with(capsys, f'{step} failed'):
        run_rollout(tree, storage)
    assert storage.pointer == OLD_POINTER
    assert 'write' not in storage.calls
    assert output() == ''


@pytest.mark.parametrize('pointer', [b'', b'2.1.0\n'])
def test_an_unknown_or_newer_pointer_stops_before_the_upload(tree, capsys, pointer):
    storage = FakeStorage(pointer)
    with fails_with(capsys, 'refusing'):
        run_rollout(tree, storage)
    assert storage.calls == ['read']


def test_a_pointer_that_changed_during_the_upload_is_left(tree, capsys):
    class Racing(FakeStorage):
        def upload(self, tree, name):
            super().upload(tree, name)
            self.pointer = b'1.7.1\n'

    storage = Racing()
    with fails_with(capsys, 'changed during the upload'):
        run_rollout(tree, storage)
    assert storage.pointer == b'1.7.1\n'


def test_a_rerun_after_the_pointer_moved_only_purges(tree, output):
    storage = FakeStorage(f'{VERSION}\n'.encode())
    run_rollout(tree, storage)
    assert storage.calls == ['read']
    assert output() == 'advanced=true\n'


# --- lftp ---

STORAGE = legacy_cdn.SftpStorage('sftp.example', 'us"er', 'p,a"ss', 'sftp.example ssh-ed25519 KEY')


@pytest.fixture
def lftp(monkeypatch):
    """Stands in for lftp: records each call, exits with the given code."""
    calls = []
    result = {'code': 0}

    def run(cmd, **kwargs):
        calls.append((cmd, kwargs))
        return legacy_cdn.subprocess.CompletedProcess(cmd, result['code'])

    monkeypatch.setattr(legacy_cdn.subprocess, 'run', run)
    return calls, result


def test_sftp_pins_the_host_key_and_hides_the_password(lftp, tmp_path):
    STORAGE.upload(tmp_path, VERSION)
    ((cmd, kwargs),) = lftp[0]
    script = kwargs['input']
    assert 'StrictHostKeyChecking=yes' in script
    assert 'set sftp:auto-confirm no' in script
    assert 'p,a' not in script + ' '.join(cmd)
    assert kwargs['env']['LFTP_PASSWORD'] == 'p,a"ss'
    assert '--user "us\\"er"' in script


def test_sftp_failures_are_reported(lftp):
    lftp[1]['code'] = 1
    with pytest.raises(legacy_cdn.StorageError, match='exit code 1'):
        STORAGE.read('version-develop.txt')


def test_a_read_that_fetched_nothing_is_a_failure(lftp):
    with pytest.raises(legacy_cdn.StorageError, match='fetched no version-develop.txt'):
        STORAGE.read('version-develop.txt')


# --- MODE dispatch ---


def test_main_refuses_an_unknown_mode(monkeypatch, capsys):
    monkeypatch.setenv('MODE', 'publish')
    with fails_with(capsys, "MODE must be one of assemble/verify/rollout, got 'publish'"):
        legacy_cdn.main()


def test_rollout_without_a_pinned_host_key_is_refused(monkeypatch, capsys):
    for name in ('SFTP_HOST', 'SFTP_USER', 'SFTP_PASS'):
        monkeypatch.setenv(name, 'x')
    monkeypatch.setenv('GITHUB_SHA', SHA)
    monkeypatch.setenv('MODE', 'rollout')
    monkeypatch.setenv('VERSION', VERSION)
    monkeypatch.setenv('BOARDS', '\n'.join(BOARDS))
    monkeypatch.delenv('SFTP_KNOWN_HOSTS', raising=False)
    with fails_with(capsys, r'Missing required environment variable\(s\): SFTP_KNOWN_HOSTS'):
        legacy_cdn.main()
