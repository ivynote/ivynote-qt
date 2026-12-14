#!/usr/bin/env bash
# Syncs the shared Markdown rendering spec (ivynote: client/spec/render) into
# spec/render/. `make` runs this before every build, so builds always use the
# current spec; the vendored copy in git is the offline fallback.
#
# Source, first match wins:
#   1. $1 or IVYNOTE_SPEC_DIR  - an ivynote checkout or its client/spec/render
#   2. ../ivynote              - sibling checkout (local development; picks up
#                                uncommitted spec edits)
#   3. IVYNOTE_SPEC_REPO @ IVYNOTE_SPEC_REF (default ivynote/ivynote @ main),
#      shallow sparse fetch cached in .cache/ivynote-spec. The repo is private:
#      uses IVYNOTE_SPEC_TOKEN, else `gh auth token`, else git credentials.
#   4. the vendored spec/render (warning; error when IVYNOTE_SPEC_STRICT=1)
#
# IVYNOTE_SPEC_SYNC=0 skips syncing entirely. Only README.md, tokens.json,
# fixtures/ and reference/ are managed; per-client dirs (qt/, apple/) are kept.
# Files are only rewritten when their content changed, so an unchanged spec
# does not trigger rebuilds.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DST="$ROOT/spec/render"
REPO="${IVYNOTE_SPEC_REPO:-https://github.com/ivynote/ivynote.git}"
REF="${IVYNOTE_SPEC_REF:-main}"
CACHE="$ROOT/.cache/ivynote-spec"
SUBDIR="client/spec/render"

log() { echo "sync-spec: $*"; }
warn() {
    if [ -n "${GITHUB_ACTIONS:-}" ]; then echo "::warning::sync-spec: $*"; else echo "sync-spec: warning: $*" >&2; fi
}

post_sync() { :; }
# Qt: CMake regenerates render_tokens.h from tokens.json during the build.

if [ "${IVYNOTE_SPEC_SYNC:-1}" = "0" ]; then
    log "skipped (IVYNOTE_SPEC_SYNC=0), using vendored spec/render"
    post_sync
    exit 0
fi

is_spec() { [ -f "$1/tokens.json" ] && [ -f "$1/README.md" ] && [ -d "$1/fixtures" ]; }

resolve_dir() {
    local p="${1%/}"
    if is_spec "$p/$SUBDIR"; then echo "$p/$SUBDIR"; elif is_spec "$p"; then echo "$p"; else return 1; fi
}

fetch_remote() {
    local token="${IVYNOTE_SPEC_TOKEN:-}"
    if [ -z "$token" ] && command -v gh >/dev/null 2>&1; then
        token="$(gh auth token 2>/dev/null || true)"
    fi
    # Pass the token as a header via the environment: it never lands in
    # .git/config or in the process list.
    if [ -n "$token" ]; then
        local basic
        basic="$(printf 'x-access-token:%s' "$token" | base64 | tr -d '\n')"
        export GIT_CONFIG_COUNT=1
        export GIT_CONFIG_KEY_0="http.https://github.com/.extraheader"
        export GIT_CONFIG_VALUE_0="Authorization: Basic $basic"
    fi
    export GIT_TERMINAL_PROMPT=0
    if [ ! -d "$CACHE/.git" ]; then
        rm -rf "$CACHE"
        mkdir -p "$CACHE"
        git -C "$CACHE" init -q
        git -C "$CACHE" remote add origin "$REPO"
        git -C "$CACHE" config core.sparseCheckout true
        echo "/$SUBDIR/" > "$CACHE/.git/info/sparse-checkout"
    fi
    git -C "$CACHE" remote set-url origin "$REPO"
    git -C "$CACHE" fetch -q --depth 1 --filter=blob:none origin "$REF" &&
        git -C "$CACHE" -c advice.detachedHead=false checkout -q --force FETCH_HEAD
}

ERR="$(mktemp)"
trap 'rm -f "$ERR"' EXIT
SRC=""
DESC=""
if [ -n "${1:-${IVYNOTE_SPEC_DIR:-}}" ]; then
    want="${1:-$IVYNOTE_SPEC_DIR}"
    SRC="$(resolve_dir "$want")" || { echo "sync-spec: error: no render spec at $want" >&2; exit 1; }
    DESC="$SRC"
elif SRC="$(resolve_dir "$ROOT/../ivynote")"; then
    DESC="$(cd "$SRC" && pwd) (sibling checkout)"
elif fetch_remote 2>"$ERR" && is_spec "$CACHE/$SUBDIR"; then
    SRC="$CACHE/$SUBDIR"
    DESC="$REPO@$REF ($(git -C "$CACHE" rev-parse --short HEAD))"
else
    err="$(tr '\n' ' ' < "$ERR")"
    [ -n "$err" ] || err="$SUBDIR not found at $REF"
    if [ "${IVYNOTE_SPEC_STRICT:-0}" = "1" ]; then
        echo "sync-spec: error: cannot fetch $REPO@$REF (IVYNOTE_SPEC_STRICT=1): $err" >&2
        echo "sync-spec: set IVYNOTE_SPEC_TOKEN to a token that can read $REPO" >&2
        exit 1
    fi
    warn "cannot fetch $REPO@$REF ($err); building with the vendored spec/render (set IVYNOTE_SPEC_TOKEN or clone ivynote next to this repo)"
    post_sync
    exit 0
fi

changed=0
copy_file() { # src dst
    if [ ! -f "$2" ] || ! cmp -s "$1" "$2"; then
        mkdir -p "$(dirname "$2")"
        cp "$1" "$2"
        changed=$((changed + 1))
    fi
}
mirror_dir() { # src dst
    local rel
    if [ -d "$1" ]; then
        while IFS= read -r rel; do copy_file "$1/$rel" "$2/$rel"; done < <(cd "$1" && find . -type f ! -name .DS_Store | sed 's|^\./||')
    fi
    if [ -d "$2" ]; then
        while IFS= read -r rel; do
            if [ ! -f "$1/$rel" ]; then rm -f "$2/$rel"; changed=$((changed + 1)); fi
        done < <(cd "$2" && find . -type f | sed 's|^\./||')
        find "$2" -depth -type d -empty -delete
    fi
}

copy_file "$SRC/README.md" "$DST/README.md"
copy_file "$SRC/tokens.json" "$DST/tokens.json"
mirror_dir "$SRC/fixtures" "$DST/fixtures"
mirror_dir "$SRC/reference" "$DST/reference"

if [ "$changed" -eq 0 ]; then
    log "spec/render up to date with $DESC"
else
    log "updated $changed file(s) in spec/render from $DESC"
    if git -C "$ROOT" rev-parse --git-dir >/dev/null 2>&1; then
        st="$(git -C "$ROOT" status --short -- spec/render)"
        if [ -n "$st" ]; then
            echo "$st" | sed 's/^/sync-spec:   /'
            warn "spec/render differs from the committed copy; commit it with your change"
        fi
    fi
fi
post_sync
