"""The committed web build tool must not pin a known-vulnerable Vite.

GHSA-p4f5-76q4-ffq7 is patched in 6.4.6, 7.3.8, 8.1.7, 8.2.5 and 8.3.7.
This locks that requirement to the committed lockfile without needing a
network audit.
"""

import json
from pathlib import Path

WEB_DIR = Path(__file__).resolve().parent.parent / "web"

VULNERABLE_RANGES = (
    ((4, 0, 0), (6, 4, 6)),
    ((7, 0, 0), (7, 3, 8)),
    ((8, 0, 0), (8, 1, 7)),
    ((8, 2, 0), (8, 2, 5)),
    ((8, 3, 0), (8, 3, 7)),
)


def _version_tuple(version):
    return tuple(int(part) for part in version.split(".")[:3])


def _locked_vite_version():
    lock = json.loads((WEB_DIR / "package-lock.json").read_text(encoding="utf-8"))
    return lock["packages"]["node_modules/vite"]["version"]


def test_locked_vite_is_outside_every_vulnerable_range():
    version = _version_tuple(_locked_vite_version())
    for low, high in VULNERABLE_RANGES:
        assert not (low <= version < high), (
            f"testdeck/web locks Vite {'.'.join(map(str, version))}, "
            "which is in a known vulnerable range for GHSA-p4f5-76q4-ffq7"
        )
