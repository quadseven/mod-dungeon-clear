"""The Test Deck's workflow must start on every pull request.

Its dist check is meant to be a required one. GitHub starts no run for a pull
request that a path filter leaves out, and a required check that never starts
holds that pull request for good. The runner is named, because `ubuntu-latest`
moved to 26.04, which has no Python 3.9 for setup-python.
"""

import re
from pathlib import Path

WORKFLOW = Path(__file__).resolve().parents[2] / ".github" / "workflows" / "testdeck.yml"


def _block(text, key, indent):
    """The lines under KEY, which stands INDENT spaces deep, comments left out."""
    lines = [line for line in text.splitlines() if line.strip() and not line.lstrip().startswith("#")]
    start = lines.index(" " * indent + key + ":")
    found = []
    for line in lines[start + 1:]:
        if len(line) - len(line.lstrip()) <= indent:
            break
        found.append(line)
    return found


def test_no_filter_keeps_a_pull_request_out():
    assert _block(WORKFLOW.read_text(encoding="utf-8"), "pull_request", 2) == []


def test_the_dist_check_keeps_the_name_that_the_rule_asks_for():
    job = _block(WORKFLOW.read_text(encoding="utf-8"), "frontend", 2)
    assert "    name: frontend (dist freshness)" in job
    assert not [line for line in job if re.match(r"    (if|needs|strategy):", line)]


def test_each_job_names_its_runner():
    runners = re.findall(r"^    runs-on: (.+)$", WORKFLOW.read_text(encoding="utf-8"), re.MULTILINE)
    assert runners == ["ubuntu-24.04", "ubuntu-24.04"]
