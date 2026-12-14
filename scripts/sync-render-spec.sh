#!/usr/bin/env bash
# Syncs the shared Markdown rendering spec from an ivynote checkout into
# spec/render/, excluding tools/ and preserving Qt snapshots in spec/render/qt/.
set -euo pipefail

usage() {
    echo "Usage: $0 <path-to-ivynote-checkout>" >&2
    exit 1
}

if [[ $# -ne 1 ]]; then
    usage
fi

SRC_ROOT="${1%/}/client/spec/render"
if [[ ! -f "${SRC_ROOT}/tokens.json" || ! -f "${SRC_ROOT}/README.md" ]]; then
    echo "error: ${SRC_ROOT} does not look like client/spec/render" >&2
    exit 1
fi

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DST_ROOT="${REPO_ROOT}/spec/render"

mkdir -p "${DST_ROOT}"
cp "${SRC_ROOT}/README.md" "${DST_ROOT}/README.md"
cp "${SRC_ROOT}/tokens.json" "${DST_ROOT}/tokens.json"

for dir in fixtures reference; do
    rm -rf "${DST_ROOT:?}/${dir}"
    cp -R "${SRC_ROOT}/${dir}" "${DST_ROOT}/${dir}"
done

echo "Synced render spec from ${SRC_ROOT} to ${DST_ROOT}"
