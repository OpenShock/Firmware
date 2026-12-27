#!/usr/bin/env python3
"""Refuse a run that may not publish the version and channel get_vars resolved.

These are the repository's rules, not the server's: that a stable release descends from master and that a maintainer staged a draft for it.
They apply to prod only; a dev publish reaches no device, so it may not carry a rollout to 1.x hubs (LEGACY_CDN) either.
"""

import time
from typing import Any

import requests

from utils.channels import CHANNEL_BRANCH, DRAFT_CHANNELS
from utils.gha import env, fail, notice, require_env
from utils.github_api import GitHubError, github_get
from utils.versions import BRIDGE_MAJOR, is_bridge_version, parse_version

DRAFT_ATTEMPTS = 12
DRAFT_INTERVAL = 5

# TEMPORARY: where the migration firmware for 1.x hubs lives. It never merges into develop, whose builds no longer
# carry the migration, so a rollout is held to this branch instead of the channel's own.
BRIDGE_BRANCH = 'migration/firmware-2.0'


def github_json(path: str) -> Any:
    """GET a GitHub API document with the run's token; any failure stops the step naming the path."""
    try:
        return github_get(path, env('GITHUB_TOKEN'))
    except requests.RequestException as err:
        fail(f'Could not reach the GitHub API for {path}: {err}')
    except GitHubError as err:
        fail(f'GitHub returned {err} for {path}')


def require_branch_contains(repo: str, channel: str, sha: str, branch: str | None = None) -> None:
    """A prod publish onto beta or stable has to come from the branch that channel is cut from.

    `branch` names another one for a rollout to 1.x hubs. A tag is not a branch, so the test is containment: compare reports an ancestor of the branch as behind or identical.
    """
    branch = branch or CHANNEL_BRANCH[channel]
    status = github_json(f'/repos/{repo}/compare/{branch}...{sha}')['status']
    if status not in ('identical', 'behind'):
        fail(
            f'{sha} is not contained in {branch} (compare says {status}), so it cannot publish to the {channel} channel on prod.'
        )
    print(f'{sha} is contained in {branch}.')


def require_staged_draft(repo: str, version: str) -> None:
    """release.yml stages a draft for the version before it may go live; a stray tag must not reach a channel devices follow.

    A draft is not reachable by tag name, so this reads the release list.
    release.yml pushes the tag that triggers this run and only then stages the draft, so poll through that window.
    """
    for attempt in range(1, DRAFT_ATTEMPTS + 1):
        releases = github_json(f'/repos/{repo}/releases?per_page=100') or []
        match = next((r for r in releases if r.get('tag_name') == version), None)
        if match and match.get('draft'):
            print(f'Draft release for {version} is staged.')
            return
        state = 'published' if match else 'missing'
        print(f'Draft for {version} not staged yet (state: {state}); attempt {attempt}/{DRAFT_ATTEMPTS}.', flush=True)
        if attempt < DRAFT_ATTEMPTS:
            time.sleep(DRAFT_INTERVAL)

    fail(
        f'No draft release for {version} after ~{(DRAFT_ATTEMPTS - 1) * DRAFT_INTERVAL}s. '
        'release.yml must stage the draft before the publish runs.'
    )


def require_rollout(repo: str, server: str, channel: str, version: str, sha: str) -> None:
    """A rollout to fielded 1.x hubs: the 2.x-numbered bridge, from its branch, on prod's develop channel."""
    if server != 'prod' or channel != 'develop':
        fail(f'A legacy-cdn rollout publishes to the develop channel on prod, not to {channel} on {server}.')
    if not is_bridge_version(version):
        fail(
            f'A legacy-cdn rollout has to be numbered {BRIDGE_MAJOR}.x, not {version}: 1.x cannot reach 2.0 over the air.'
        )
    # The server takes each version once. Firmware after the bridge requires the final one on beta or stable, so
    # publishing it on develop would close that route for good.
    if not parse_version(version).prerelease:
        fail(
            f'{version} is a final version, and publishing it to the develop channel would use it up there. '
            'Roll out a prerelease such as 2.0.0-dev.1; see "Publishing the final bridge" in docs/STORAGE.md.'
        )
    require_branch_contains(repo, channel, sha, BRIDGE_BRANCH)


def main() -> int:
    require_env('SERVER', 'REPO', 'SHA', 'VERSION', 'CHANNEL', 'GITHUB_TOKEN')

    server = env('SERVER')
    repo = env('REPO')
    sha = env('SHA')
    version = env('VERSION')
    channel = env('CHANNEL')

    print(f'Publishing {version} to the {channel} channel on {server}.')

    if env('LEGACY_CDN') == 'true':
        require_rollout(repo, server, channel, version, sha)
        return 0

    if server != 'prod':
        notice('Publishing to dev, so none of the production rules apply.')
        return 0

    if channel not in CHANNEL_BRANCH:
        fail(f'Channel "{channel}" has no publishing rules for prod.')

    require_branch_contains(repo, channel, sha)
    if channel in DRAFT_CHANNELS:
        require_staged_draft(repo, version)

    return 0


if __name__ == '__main__':
    raise SystemExit(main())
