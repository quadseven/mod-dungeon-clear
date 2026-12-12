#!/usr/bin/env bash
# Thin sync caller: replaces the shared block of AGENTS.md with the
# infra-public template at a pinned SHA, keeping the repo-specific part
# below the `<!-- repo-specific below -->` marker intact.
#
# Usage: bash tools/sync_agents.sh [sha]
#   sha   - infra-public commit SHA (default: df4a912260dcd6624a40f0c6cac6ce37870f0e9b)
#
# Writes AGENTS.md in place. Exits nonzero if the marker is missing or
# the download fails.

set -euo pipefail

SHA="${1:-df4a912260dcd6624a40f0c6cac6ce37870f0e9b}"
REPO="quadseven/infra-public"
PATH="templates/public-repo/AGENTS.md"
AGENTS="AGENTS.md"
MARKER="<!-- repo-specific below -->"

tmp="$(mktemp)"
trap 'rm -f "$tmp"' EXIT

if ! curl -fsS "https://raw.githubusercontent.com/${REPO}/${SHA}/${PATH}" > "$tmp"; then
  echo "sync_agents: failed to download ${REPO}@${SHA}:${PATH}" >&2
  exit 1
fi

if ! grep -qF "$MARKER" "$tmp"; then
  echo "sync_agents: downloaded template lacks the $MARKER marker" >&2
  exit 1
fi

# Split the template at the marker: everything up to and including the
# marker line is the synced block.
synced="$(sed -n "1,/^${MARKER}$/p" "$tmp")"

if ! grep -qF "$MARKER" "$AGENTS"; then
  echo "sync_agents: local $AGENTS lacks the $MARKER marker" >&2
  exit 1
fi

# Keep everything from the marker line to end of file as the repo part.
repo_part="$(sed -n "/^${MARKER}$/,\$p" "$AGENTS")"

{
  printf '%s\n' "$synced"
  printf '%s\n' "$repo_part"
} > "$AGENTS"

echo "sync_agents: synced ${REPO}@${SHA} into $AGENTS"