"""Firmware version strings: strict semver, plus the historical `v` prefix the repository's oldest tags carry."""

import semver


def parse_version(text: str) -> semver.Version:
    """Parse a version or tag such as `1.5.0-rc.2+abc` or `v0.8.1`. Raises ValueError naming the value."""
    try:
        return semver.Version.parse(text.strip().removeprefix('v'))
    except ValueError:
        raise ValueError(f'Invalid semver version: {text!r}') from None


# The migration firmware (the bridge) is numbered 2.x: it looks up its own release's www image on the repository
# server, which only a 2.x-numbered build does, and a 1.x-numbered one could never leave littlefs over the air.
BRIDGE_MAJOR = 2


def is_bridge_version(text: str) -> bool:
    try:
        return semver.Version.parse(text).major == BRIDGE_MAJOR
    except ValueError:
        return False
