"""`.grug.yaml` lets the review bot pass over the built page, and nothing else.

`frontend (dist freshness)` rebuilds testdeck/dist from the reviewed source, and
the default branch requires that check. No other path has such a check, so a
second entry would let a file in that nobody and nothing reads.
"""

from pathlib import Path

CONFIG = Path(__file__).resolve().parents[2] / ".grug.yaml"


def test_only_the_built_page_is_passed_over():
    lines = [line for line in CONFIG.read_text(encoding="utf-8").splitlines()
             if line.strip() and not line.startswith("#")]
    assert lines == ["corpus:", '  - "testdeck/dist/**"']
