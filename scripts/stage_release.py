#!/usr/bin/env python3
"""Stage the GitHub release for a pushed tag as a draft, from the files release-tool wrote (release.yml).

Safe to repeat: a run that failed after pushing the tag is resumed from its uploaded files (release.yml's resume-run
input), and a draft that exists already is brought up to date instead of created twice.
Standard library only: release.yml runs it without installing the requirements.
"""

import json
import subprocess
import sys
from collections.abc import Callable
from pathlib import Path

from utils.gha import env, fail, notice, require_env

Run = Callable[[list[str]], subprocess.CompletedProcess]


def run_command(cmd: list[str]) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, capture_output=True, text=True)


def checked(run: Run, cmd: list[str]) -> str:
    result = run(cmd)
    if result.returncode != 0:
        fail(f'`{" ".join(cmd[:3])}` failed: {(result.stderr or "").strip()}')
    return result.stdout


def read_meta(directory: Path) -> tuple[str, bool]:
    """The tag and whether it is a prerelease, as the original run recorded them."""
    for name in ('release.json', 'release-notes.md', 'meta.json'):
        if not (directory / name).is_file():
            fail(f'{directory}/{name} is missing; the run to resume did not get as far as preparing a release')
    meta = json.loads((directory / 'meta.json').read_text(encoding='utf-8'))
    if not meta.get('tag'):
        fail(f'{directory}/meta.json names no tag')
    return meta['tag'], meta.get('prerelease') == 'true'


def stage(repo: str, directory: Path, run: Run = run_command) -> None:
    tag, prerelease = read_meta(directory)
    release_json = str(directory / 'release.json')
    notes = str(directory / 'release-notes.md')

    if not checked(run, ['git', 'ls-remote', '--tags', 'origin', f'refs/tags/{tag}']).strip():
        fail(
            f'Tag {tag} is not on the remote. If the release commit is not either, run release again without '
            'resume-run; if it is, push the tag onto that commit first, then resume.'
        )

    # A draft is not reachable by tag name, so read the list
    listed = checked(run, ['gh', 'api', f'repos/{repo}/releases?per_page=100'])
    release = next((r for r in json.loads(listed) if r['tag_name'] == tag), None)
    flags = ['--title', tag, '--notes-file', notes, f'--prerelease={str(prerelease).lower()}']
    if release is None:
        checked(run, ['gh', 'release', 'create', tag, release_json, *flags, '--draft', '--verify-tag'])
        print(f'Staged a draft release for {tag}.')
    elif release['draft']:
        checked(run, ['gh', 'release', 'upload', tag, release_json, '--clobber'])
        checked(run, ['gh', 'release', 'edit', tag, *flags])
        print(f'Updated the draft release for {tag}.')
    else:
        fail(f'{tag} is already released; there is nothing to stage.')


def main() -> int:
    require_env('GITHUB_REPOSITORY', 'RELEASE_DIR')
    stage(env('GITHUB_REPOSITORY'), Path(env('RELEASE_DIR')))
    if env('RESUMED') == 'true':
        notice('If the ci-build run of this tag failed waiting for the draft, re-run its failed jobs now.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
