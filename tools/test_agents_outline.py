#!/usr/bin/env python3
"""The AGENTS.md repo part matches the shared outline (mod-dungeon-clear#196).

The block above ``<!-- repo-specific below -->`` is the synced public-repo
policy. The part under that marker has no H1 and carries Layout, Commands,
Checks, Traps, Deploy, Ownership, in that order. CLAUDE.md is the pointer
to AGENTS.md. A fact that used to live only in the long CLAUDE.md workflow
is in the repo part.
"""
from __future__ import annotations

import hashlib
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MARKER = "<!-- repo-specific below -->"
# Shared block above the marker. templates/public-repo at infra-public
# 612d47091b60777ed0652c6502353f481ccbe53c, compared the way
# template_drift.py splits the file: the marker line itself is not included.
AGENTS_SHARED_SHA256 = "3ff7905d82bba6155973a936da7c814bf9786f59061f386ee7c96f5938ef4df5"
CLAUDE_SHARED_SHA256 = "4af6430e49f308b2af37aed322e6a5c073d3cdf76f08a72e7d2826f99d7cef8d"
HEADINGS = (
    "## Layout",
    "## Commands",
    "## Checks",
    "## Traps",
    "## Deploy",
    "## Ownership",
)


def _repo_part(text: str) -> str:
    if MARKER not in text:
        return ""
    return text.split(MARKER, 1)[1]


def _shared_block(text: str) -> bytes:
    """Bytes above the marker line, excluding the marker line."""
    lines = text.encode().splitlines(keepends=True)
    kept = []
    for line in lines:
        if line.rstrip(b"\r\n") == MARKER.encode():
            break
        kept.append(line)
    else:
        return b""
    return b"".join(kept)


class AgentsOutline(unittest.TestCase):
    def test_the_repo_part_has_no_h1_and_the_six_headings_in_order(self):
        text = (ROOT / "AGENTS.md").read_text()
        part = _repo_part(text)
        self.assertTrue(part, "AGENTS.md has no repo-specific marker")
        h1 = [line for line in part.splitlines() if line.startswith("# ")]
        self.assertEqual(h1, [])
        places = [part.find(heading) for heading in HEADINGS]
        self.assertTrue(all(place >= 0 for place in places), places)
        self.assertEqual(places, sorted(places))

    def test_claude_md_is_the_pointer_and_the_old_workflow_moved(self):
        claude = (ROOT / "CLAUDE.md").read_text()
        agents = _repo_part((ROOT / "AGENTS.md").read_text())
        self.assertIn("this file is just the pointer", claude)
        self.assertIn(MARKER, claude)
        self.assertNotIn("The five rules", claude)
        self.assertIn("dc-feature.sh", agents)

    def test_shared_block_matches_the_pinned_template(self):
        agents = _shared_block((ROOT / "AGENTS.md").read_text())
        claude = _shared_block((ROOT / "CLAUDE.md").read_text())
        self.assertEqual(hashlib.sha256(agents).hexdigest(), AGENTS_SHARED_SHA256)
        self.assertEqual(hashlib.sha256(claude).hexdigest(), CLAUDE_SHARED_SHA256)
        self.assertEqual(claude.decode().count("\n\n"), 3)

    def test_the_repo_part_says_the_pin_without_a_private_path(self):
        agents = _repo_part((ROOT / "AGENTS.md").read_text())
        self.assertNotIn("UPSTREAM-PINS.env", agents)
        self.assertIn("pinned by full digest", agents)
        self.assertIn("quadseven/prod", agents)


if __name__ == "__main__":
    unittest.main()
