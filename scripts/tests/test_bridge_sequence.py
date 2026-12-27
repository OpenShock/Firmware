"""Which versions of the bridge the gate, the plan and the policy together let onto prod, with GitHub's answers faked.

The final 2.0.0 has no route yet ("Publishing the final bridge" in docs/STORAGE.md). These tests hold that closed: what
opens it is a decision of the maintainers, and it has to change them on purpose.
"""

import itertools

import ci_build_gate
import get_vars
import pytest
import repo_server_policy
import semver
from support import ROOT

from utils.boards import all_boards
from utils.gha import env

SHA = 'a' * 40
CHANNEL_INPUTS = ('derive', 'develop', 'beta', 'stable')

# The boards of 1.6.0 (its platformio.ini). Hubs of every one of them can only get past 1.x through the bridge.
BOARDS_1X = {
    'DFRobot-Firebeetle2-ESP32E',
    'NodeMCU-32S',
    'OpenShock-Core-V1',
    'OpenShock-Core-V2',
    'Pishock-2023',
    'Pishock-Lite-2021',
    'Seeed-Xiao-ESP32C3',
    'Seeed-Xiao-ESP32S3',
    'Waveshare_esp32_s3_zero',
    'Wemos-D1-Mini-ESP32',
    'Wemos-Lolin-S2-Mini',
    'Wemos-Lolin-S3',
    'Wemos-Lolin-S3-Mini',
}


@pytest.fixture
def prod_route(monkeypatch):
    """Runs one event on a tag of the migration branch; returns (channel, rollout) when it may publish to prod."""

    def compare(path):
        # Only the migration branch contains the commit; a draft is staged, so nothing but the rules can refuse.
        if '/compare/' in path:
            return {'status': 'identical' if '/compare/migration/firmware-2.0...' in path else 'diverged'}
        return [{'tag_name': env('VERSION'), 'draft': True}]

    monkeypatch.setattr(repo_server_policy, 'github_json', compare)

    def route(tag, event, inputs):
        try:
            decision = ci_build_gate.decide(event, f'refs/tags/{tag}', SHA, {'inputs': inputs}, None)
            if decision.server != 'prod':
                return None
            monkeypatch.setenv('CHANNEL_INPUT', inputs.get('channel', ''))
            channel = get_vars.resolve_channel(True, tag, semver.Version.parse(tag))
            for name, value in {
                'SERVER': decision.server,
                'REPO': 'OpenShock/Firmware',
                'SHA': SHA,
                'VERSION': tag,
                'CHANNEL': channel,
                'GITHUB_TOKEN': 'token',
                'LEGACY_CDN': str(decision.legacy_cdn).lower(),
            }.items():
                monkeypatch.setenv(name, value)
            repo_server_policy.main()
        except SystemExit:
            return None
        return channel, decision.legacy_cdn

    return route


def routes(prod_route, tag):
    found = [prod_route(tag, 'push', {})]
    for channel, legacy in itertools.product(CHANNEL_INPUTS, ('false', 'true')):
        inputs = {'server': 'prod', 'channel': channel, 'legacy-cdn': legacy}
        found.append(prod_route(tag, 'workflow_dispatch', inputs))
    return {route for route in found if route}


@pytest.mark.parametrize('tag', ['2.0.0', '2.0.1', '2.0.0-rc.1'])
def test_the_final_bridge_reaches_no_channel(prod_route, tag):
    # 2.0.0 on develop would be worse than nothing: the version is spent, and later releases do not accept it there.
    # A release candidate rolls out like a dev build, when the dispatch names the develop channel.
    assert routes(prod_route, tag) == ({('develop', True)} if '-' in tag else set())


def test_a_dev_prerelease_rolls_out_on_develop_only(prod_route):
    assert routes(prod_route, '2.0.0-dev.1') == {('develop', True)}


def test_the_bridge_builds_every_1x_board():
    # A rollout checks the build against boards/, which cannot tell that a board is gone from it.
    assert set(all_boards()) >= BOARDS_1X


def test_only_the_develop_pointer_is_moved():
    for path in [ROOT / 'scripts' / 'legacy_cdn.py', *(ROOT / '.github').rglob('*.yml')]:
        text = path.read_text(encoding='utf-8')
        assert 'version-stable.txt' not in text and 'version-beta.txt' not in text, path
