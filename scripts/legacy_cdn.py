#!/usr/bin/env python3
"""TEMPORARY: roll the 2.x-numbered migration firmware (the bridge) out to 1.x hubs over the flat-file CDN.

One phase per run, picked by `MODE`:

`assemble`  lays out the tree 1.x firmware reads and checks both portal images: littlefs for the 1.x hub that installs
            the bridge, www for the bridge that then migrates.
`verify`    checks that the server the bridge itself will ask serves this version, per board, byte for byte.
`rollout`   uploads the tree, checks that 1.x hubs can fetch it, and only then advances the develop pointer.

The pointer starts the rollout to fielded hubs, so everything here fails closed: whatever cannot be confirmed leaves it
where it is. Goes away with ci-build's legacy-cdn job once the fleet is on the repository server.
"""

import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from collections.abc import Callable
from pathlib import Path
from typing import Protocol
from urllib.parse import quote, urlsplit

import gen_staticfs
import requests
import semver

from utils import wwwimage
from utils.boards import all_boards, parse_board_list
from utils.gha import env, fail, require_env, set_output
from utils.paths import ROOT
from utils.versions import BRIDGE_MAJOR, is_bridge_version

VALID_MODES = ('assemble', 'verify', 'rollout')

# Compiled into every 1.x release (.env, OPENSHOCK_FW_CDN_DOMAIN). Fixed here, not read from the environment's
# variables: what has to be checked is what the hubs ask, wherever the upload went.
LEGACY_URL = 'https://firmware.openshock.org'
POINTER = 'version-develop.txt'

KCONFIG = ROOT / 'components' / 'common' / 'Kconfig'
# The bridge's own trust store, so a host it could not verify does not pass here on the runner's roots.
DEVICE_CA_BUNDLE = ROOT / 'certificates' / 'cacert-merged.pem'

ARTIFACTS = Path('artifacts')
UPLOAD = Path('upload')

FETCH_ATTEMPTS = 5
FETCH_INTERVAL = 10
MAX_DOWNLOAD = 8 * 1024 * 1024
CHUNK = 1 << 16
SFTP_TIMEOUT = 15 * 60


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def device_repo_domain(kconfig: Path = KCONFIG) -> str:
    """The repository server compiled into the firmware: the one a migrated hub asks for its www image."""
    text = kconfig.read_text(encoding='utf-8')
    match = re.search(r'^\s*config OPENSHOCK_FW_CDN_DOMAIN\n(?:(?!\s*config ).*\n)*?\s*default "([^"]+)"', text, re.M)
    if not match:
        fail(f'{kconfig} has no default for OPENSHOCK_FW_CDN_DOMAIN')
    return match.group(1)


# --- what the build produced ---


def read_artifact(path: Path) -> bytes:
    if not path.is_file() or path.stat().st_size == 0:
        fail(f'Missing or empty artifact: {path}')
    return path.read_bytes()


def check_littlefs(data: bytes) -> None:
    """1.x firmware flashes this over static0 and aborts unless it mounts; mount it here first."""
    from littlefs import LittleFS, LittleFSError

    size = gen_staticfs.legacy_partition_size()
    if len(data) != size:
        fail(f'staticfs.bin is {len(data)} bytes, not the {size} of the 1.x static0 partition')
    fs = LittleFS(block_size=gen_staticfs.LFS_BLOCK_SIZE, block_count=size // gen_staticfs.LFS_BLOCK_SIZE, mount=False)
    fs.context.buffer[:] = data
    try:
        fs.mount()
        fs.stat('www/index.html.gz')
    except LittleFSError as err:
        fail(f'staticfs.bin is not a 1.x littlefs portal image: {err}')


def check_www(data: bytes) -> None:
    try:
        wwwimage.parse(data)
    except wwwimage.WwwImageError as err:
        fail(f'www.bin is not a www image: {err}')


def check_version(version: str) -> None:
    if not is_bridge_version(version):
        fail(f'The 1.x CDN only takes the {BRIDGE_MAJOR}.x-numbered bridge, not {version}')


def check_boards(boards: list[str]) -> None:
    """The pointer is one file for every board, so a partial build would offer the rest a version without theirs."""
    missing = sorted(set(all_boards()) - set(boards))
    if missing or not boards:
        fail(f'A rollout needs every board; this build has none of: {", ".join(missing)}')


def assemble(version: str, boards: list[str], artifacts: Path, out: Path) -> None:
    """The layout 1.x OtaUpdateManager reads: /<version>/boards.txt, /<version>/<board>/{app,staticfs}.bin and hashes."""
    check_version(version)
    check_boards(boards)
    littlefs = read_artifact(artifacts / 'firmware_staticfs' / 'staticfs.bin')
    check_littlefs(littlefs)
    check_www(read_artifact(artifacts / 'firmware_staticfs' / 'www.bin'))

    if out.exists():
        shutil.rmtree(out)
    for board in boards:
        build = artifacts / 'firmware_boards' / board
        files = {
            'app.bin': read_artifact(build / 'app.bin'),
            'bootloader.bin': read_artifact(build / 'bootloader.bin'),
            'partitions.bin': read_artifact(build / 'partition-table.bin'),
            # Always littlefs, whatever the version: the OTA code installing this is 1.x
            'staticfs.bin': littlefs,
            'firmware.bin': read_artifact(artifacts / 'firmware_merged' / f'OpenShock_{board}_{version}.bin'),
        }
        dest = out / board
        dest.mkdir(parents=True)
        for name, data in files.items():
            (dest / name).write_bytes(data)
        for algorithm in ('md5', 'sha256'):
            lines = [f'{hashlib.new(algorithm, data).hexdigest()}  ./{name}\n' for name, data in sorted(files.items())]
            (dest / f'hashes.{algorithm}.txt').write_bytes(''.join(lines).encode())
    (out / 'boards.txt').write_bytes(''.join(f'{board}\n' for board in boards).encode())
    print(f'Assembled {version} for {len(boards)} boards in {out}', flush=True)


# --- what hubs can fetch ---

Fetch = Callable[[str], bytes]


class FetchError(Exception):
    pass


def http_fetch(verify: bool | str = True) -> Fetch:
    """A GET as the hub makes it: https, no credentials, no redirects, a plain 200."""

    def fetch(url: str) -> bytes:
        if urlsplit(url).scheme != 'https':
            raise FetchError(f'{url} is not an https URL')
        try:
            with requests.get(url, timeout=(10, 60), stream=True, allow_redirects=False, verify=verify) as resp:
                if resp.status_code != 200:
                    raise FetchError(f'{url} returned HTTP {resp.status_code}')
                body = bytearray()
                for chunk in resp.iter_content(CHUNK):
                    body += chunk
                    if len(body) > MAX_DOWNLOAD:
                        raise FetchError(f'{url} is larger than {MAX_DOWNLOAD} bytes')
                return bytes(body)
        except requests.RequestException as err:
            raise FetchError(f'{url}: {err}') from err

    return fetch


def retrying(check: Callable[[], None]) -> None:
    """Run a check until it passes; a release takes a moment to reach the CDN. The last failure stops the step."""
    for attempt in range(1, FETCH_ATTEMPTS + 1):
        try:
            return check()
        except FetchError as err:
            if attempt == FETCH_ATTEMPTS:
                fail(f'{err}. The {POINTER} pointer was not advanced.')
            print(f'{err}; attempt {attempt}/{FETCH_ATTEMPTS}', flush=True)
            time.sleep(FETCH_INTERVAL)


def expect_bytes(fetch: Fetch, url: str, expected: bytes) -> None:
    if fetch(url) != expected:
        raise FetchError(f'{url} does not serve what this run built')


def release_artifacts(body: bytes, url: str) -> dict[str, tuple[str, str]]:
    """type -> (url, sha256) of a board release, read as OtaUpdateManager reads it."""
    try:
        listed = json.loads(body)['artifacts']
        found: dict[str, tuple[str, str]] = {}
        for artifact in listed:
            kind = artifact['type']
            if kind in found:
                raise FetchError(f"{url} lists two '{kind}' artifacts")
            found[kind] = (artifact['url'], artifact['sha256Hash'].lower())
        return found
    except (ValueError, KeyError, TypeError, AttributeError) as err:
        raise FetchError(f'{url} is not a board release: {err!r}') from err


def verify_board_release(fetch: Fetch, domain: str, version: str, board: str, expected: dict[str, bytes]) -> None:
    """The release lookup a hub makes after installing the bridge, and the downloads it leads to."""
    url = f'https://{domain}/2/firmware/versions/{quote(version, safe="")}/{quote(board, safe="")}'
    found = release_artifacts(fetch(url), url)
    for kind, data in expected.items():
        if kind not in found:
            raise FetchError(f"{url} has no '{kind}' artifact")
        artifact_url, digest = found[kind]
        if digest != sha256(data):
            raise FetchError(f"{url} lists another '{kind}' than this run built")
        expect_bytes(fetch, artifact_url, data)


def verify_repository(version: str, boards: list[str], artifacts: Path, fetch: Fetch, domain: str) -> None:
    check_version(version)
    check_boards(boards)
    www = read_artifact(artifacts / 'firmware_staticfs' / 'www.bin')
    check_www(www)
    for board in boards:
        expected = {'app': read_artifact(artifacts / 'firmware_boards' / board / 'app.bin'), 'staticfs': www}
        retrying(lambda b=board, e=expected: verify_board_release(fetch, domain, version, b, e))  # type: ignore[misc]
        print(f'  {board}: {domain} serves {version}', flush=True)


def verify_legacy(version: str, boards: list[str], tree: Path, fetch: Fetch) -> None:
    """Every file a 1.x hub fetches to install the bridge."""
    base = f'{LEGACY_URL}/{quote(version, safe="")}'
    paths = ['boards.txt', *(f'{b}/{f}' for b in boards for f in ('hashes.sha256.txt', 'app.bin', 'staticfs.bin'))]
    for path in paths:
        expected = read_artifact(tree / path)
        retrying(lambda p=path, e=expected: expect_bytes(fetch, f'{base}/{p}', e))  # type: ignore[misc]
    print(f'{LEGACY_URL} serves {version} for {len(boards)} boards', flush=True)


# --- the CDN's storage ---


class Storage(Protocol):
    """The storage behind the CDN. Every method raises StorageError unless it is known to have succeeded."""

    def read(self, name: str) -> bytes: ...

    def write(self, name: str, data: bytes) -> None: ...

    def upload(self, tree: Path, name: str) -> None: ...


class StorageError(Exception):
    pass


class SftpStorage:
    """Bunny's SFTP endpoint through lftp, with the host key pinned: an accepted impostor would get the password."""

    def __init__(self, host: str, user: str, password: str, known_hosts: str) -> None:
        self.host = host
        self.user = user
        self.password = password
        self.known_hosts = known_hosts

    def script(self, commands: list[str], known_hosts: Path) -> str:
        ssh = (
            f'ssh -a -x -o StrictHostKeyChecking=yes -o UserKnownHostsFile={known_hosts.as_posix()} '
            '-o GlobalKnownHostsFile=/dev/null'
        )
        return '\n'.join(
            [
                'set cmd:fail-exit yes',
                'set sftp:auto-confirm no',
                f'set sftp:connect-program "{ssh}"',
                'set net:max-retries 3',
                'set net:timeout 30',
                'set net:reconnect-interval-base 5',
                f'open --user {lftp_quote(self.user)} --env-password {lftp_quote("sftp://" + self.host)}',
                *commands,
                'bye',
                '',
            ]
        )

    def run(self, commands: list[str], cwd: Path) -> None:
        with tempfile.TemporaryDirectory(prefix='legacy-cdn-') as tmp:
            known_hosts = Path(tmp) / 'known_hosts'
            known_hosts.write_text(self.known_hosts.strip() + '\n', encoding='utf-8')
            try:
                # The script on stdin and the password in the environment: neither shows in the process list
                result = subprocess.run(
                    ['lftp', '--norc'],
                    input=self.script(commands, known_hosts),
                    cwd=cwd,
                    env={**os.environ, 'LFTP_PASSWORD': self.password},
                    text=True,
                    timeout=SFTP_TIMEOUT,
                )
            except (OSError, subprocess.TimeoutExpired) as err:
                raise StorageError(f'lftp did not run: {err}') from err
        if result.returncode != 0:
            raise StorageError(f'lftp failed with exit code {result.returncode}')

    def read(self, name: str) -> bytes:
        with tempfile.TemporaryDirectory(prefix='legacy-cdn-') as tmp:
            self.run([f'get {lftp_quote("/" + name)} -o fetched'], Path(tmp))
            try:
                return (Path(tmp) / 'fetched').read_bytes()
            except OSError as err:
                raise StorageError(f'lftp fetched no {name}: {err}') from err

    def write(self, name: str, data: bytes) -> None:
        with tempfile.TemporaryDirectory(prefix='legacy-cdn-') as tmp:
            (Path(tmp) / 'new').write_bytes(data)
            self.run([f'put new -o {lftp_quote("/" + name)}'], Path(tmp))

    def upload(self, tree: Path, name: str) -> None:
        # Mirroring `.` from inside the tree, since `mirror -R upload <target>` would nest it under <target>/upload/
        self.run([f'mirror -R --verbose --parallel=4 . {lftp_quote("/" + name + "/")}'], tree)


def lftp_quote(text: str) -> str:
    if '\n' in text or '\r' in text:
        fail('A line break in an SFTP setting')
    return '"' + text.replace('\\', '\\\\').replace('"', '\\"') + '"'


# --- the pointer ---


def is_ancestor(commit: str, of: str) -> bool:
    """Whether `of` contains `commit`. False when git cannot tell; the version comparison then decides alone."""
    result = subprocess.run(['git', 'merge-base', '--is-ancestor', commit, of], capture_output=True, cwd=ROOT)
    return result.returncode == 0


def check_pointer(raw: bytes, version: str, sha: str, contains: Callable[[str, str], bool] = is_ancestor) -> bool:
    """Whether the pointer has to move from what it holds to `version`; False when it is there already.

    The fleet has always had a pointer, so an empty or unreadable one means the wrong storage or a broken read. A hub
    installs whatever it names, so it only moves to a higher version, and never to a commit the current build contains.
    """
    text = raw.decode('utf-8', errors='replace').strip()
    if text == version:
        return False
    try:
        current = semver.Version.parse(text)
    except ValueError:
        fail(f'{POINTER} holds {text[:80]!r}, not a version; refusing to replace it')
    if semver.Version.parse(version).compare(current) <= 0:
        fail(f'{POINTER} is on {current}, which is not older than {version}; refusing to move it')
    if current.build and contains(sha, current.build):
        fail(f'{POINTER} is on {current}, which already contains {sha}; refusing to move it back')
    return True


def rollout(version: str, sha: str, boards: list[str], tree: Path, storage: Storage, fetch: Fetch) -> None:
    check_version(version)
    check_boards(boards)
    try:
        before = storage.read(POINTER)
        if check_pointer(before, version, sha):
            storage.upload(tree, version)
            verify_legacy(version, boards, tree, fetch)
            # The upload takes minutes, so make sure the version compared above is still the one being replaced
            if storage.read(POINTER) != before:
                fail(f'{POINTER} changed during the upload; not advancing it')
            storage.write(POINTER, f'{version}\n'.encode())
            if storage.read(POINTER).decode('utf-8', errors='replace').strip() != version:
                fail(f'{POINTER} does not read back as {version}; check it by hand')
            print(f'{POINTER}: {before.decode().strip()} -> {version}', flush=True)
        else:
            # A re-run whose purge failed: hubs may still get the old pointer from the cache
            print(f'{POINTER}: already on {version}', flush=True)
    except StorageError as err:
        fail(f'{err}. Check {POINTER} before retrying.')
    set_output('advanced', 'true')


def main() -> int:
    mode = env('MODE')
    if mode not in VALID_MODES:
        fail(f"MODE must be one of {'/'.join(VALID_MODES)}, got '{mode}'")
    require_env('VERSION', 'BOARDS')
    version = env('VERSION')
    boards = parse_board_list(env('BOARDS'))

    if mode == 'assemble':
        assemble(version, boards, ARTIFACTS, UPLOAD)
    elif mode == 'verify':
        verify_repository(version, boards, ARTIFACTS, http_fetch(str(DEVICE_CA_BUNDLE)), device_repo_domain())
    else:
        require_env('SFTP_HOST', 'SFTP_USER', 'SFTP_PASS', 'SFTP_KNOWN_HOSTS', 'GITHUB_SHA')
        storage = SftpStorage(env('SFTP_HOST'), env('SFTP_USER'), os.environ['SFTP_PASS'], env('SFTP_KNOWN_HOSTS'))
        rollout(version, env('GITHUB_SHA'), boards, UPLOAD, storage, http_fetch())
    return 0


if __name__ == '__main__':
    sys.exit(main())
