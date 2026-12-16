#!/usr/bin/env bash
# Keeps spec/render/ (the shared Markdown rendering spec, vendored from
# ivynote: client/spec/render) in step with ivynote.
#
#   scripts/sync-render-spec.sh [path]   sync, then verify (local builds)
#   scripts/sync-render-spec.sh --check  verify only (CI and release builds)
#
# The committed copy is what ships: CI never fetches, it only checks that
# spec/render/ still matches the stamp in spec/render/VERSION. Local `make`
# builds sync first and rewrite VERSION when the spec changed, so a spec
# update is committed together with the code that needs it.
#
# Sync source, first match wins:
#   1. [path] or IVYNOTE_SPEC_DIR  an ivynote checkout or its client/spec/render
#   2. ../ivynote                  sibling checkout (picks up uncommitted edits)
#   3. IVYNOTE_SPEC_REPO @ IVYNOTE_SPEC_REF (default ivynote/ivynote @ main),
#      blobless sparse fetch cached in .cache/ivynote-spec. The repo is
#      private: uses IVYNOTE_SPEC_TOKEN, else `gh auth token`, else git
#      credentials.
#   4. none reachable: keep the committed copy (warning).
#
# IVYNOTE_SPEC_SYNC=0 (the default when CI is set) means --check.
# Only README.md, tokens.json, fixtures/ and reference/ are managed; per-client
# dirs (qt/, apple/) are kept. Files are only rewritten when their content
# changed, so an unchanged spec does not trigger rebuilds.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DST="$ROOT/spec/render"
STAMP="$DST/VERSION"
REPO="${IVYNOTE_SPEC_REPO:-https://github.com/ivynote/ivynote.git}"
REF="${IVYNOTE_SPEC_REF:-main}"
CACHE="$ROOT/.cache/ivynote-spec"
SUBDIR="client/spec/render"

log() { echo "sync-spec: $*"; }
warn() {
    if [ -n "${GITHUB_ACTIONS:-}" ]; then echo "::warning::sync-spec: $*"; else echo "sync-spec: warning: $*" >&2; fi
}
die() {
    if [ -n "${GITHUB_ACTIONS:-}" ]; then echo "::error::sync-spec: $*"; else echo "sync-spec: error: $*" >&2; fi
    exit 1
}

post_sync() { :; }
# Qt: CMake regenerates render_tokens.h and core_version.h during the build.

# Hash of the managed files as git stores them (line endings normalized), so
# it is the same on every OS and checkout.
content_hash() {
    (
        cd "$DST"
        { echo README.md; echo tokens.json; find fixtures reference -type f ! -name .DS_Store 2>/dev/null; } |
            LC_ALL=C sort >"$TMP.list"
        # --stdin-paths resolves paths from the repository root.
        sed 's|^|spec/render/|' "$TMP.list" | (cd "$ROOT" && git hash-object --stdin-paths) |
            paste -d' ' - "$TMP.list" | git hash-object --stdin
    )
}
stamp_get() { sed -n "s/^$1=//p" "$STAMP" 2>/dev/null | head -n 1; }

verify() {
    [ -f "$STAMP" ] || die "spec/render/VERSION is missing; run make sync-spec with ivynote reachable and commit spec/render"
    local want have
    want="$(stamp_get content)"
    have="$(content_hash)"
    [ "$want" = "$have" ] ||
        die "spec/render does not match spec/render/VERSION (edited by hand?). Change the spec in ivynote, then run make sync-spec and commit spec/render"
    log "spec/render is ivynote $(stamp_get describe) ($(stamp_get commit | cut -c1-12))"
}

TMP="$(mktemp)"
trap 'rm -f "$TMP" "$TMP.err" "$TMP.list"' EXIT

mode=sync
if [ "${1:-}" = "--check" ]; then
    mode=check
    shift
elif [ "${IVYNOTE_SPEC_SYNC:-$([ -n "${CI:-}" ] && echo 0 || echo 1)}" = "0" ]; then
    mode=check
fi
if [ "$mode" = check ]; then
    verify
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
        echo "/$SUBDIR/" >"$CACHE/.git/info/sparse-checkout"
    fi
    git -C "$CACHE" remote set-url origin "$REPO"
    local deepen=()
    [ "$(git -C "$CACHE" rev-parse --is-shallow-repository)" = true ] && deepen=(--unshallow)
    # Full history (commits and trees only, no blobs) so the stamp can name
    # the release tag the spec belongs to.
    git -C "$CACHE" fetch -q --filter=blob:none --tags ${deepen[@]+"${deepen[@]}"} origin "$REF" &&
        git -C "$CACHE" -c advice.detachedHead=false checkout -q --force FETCH_HEAD
}

SRC=""
DESC=""
if [ -n "${1:-${IVYNOTE_SPEC_DIR:-}}" ]; then
    want="${1:-$IVYNOTE_SPEC_DIR}"
    SRC="$(resolve_dir "$want")" || die "no render spec at $want"
    DESC="$SRC"
elif SRC="$(resolve_dir "$ROOT/../ivynote")"; then
    DESC="$(cd "$SRC" && pwd) (sibling checkout)"
elif fetch_remote 2>"$TMP.err" && is_spec "$CACHE/$SUBDIR"; then
    SRC="$CACHE/$SUBDIR"
    DESC="$REPO@$REF"
else
    err="$(tr '\n' ' ' <"$TMP.err")"
    [ -n "$err" ] || err="$SUBDIR not found at $REF"
    warn "cannot fetch $REPO@$REF ($err); using the committed spec/render (clone ivynote next to this repo, or gh auth login)"
    verify
    post_sync
    exit 0
fi

# The ivynote version the spec belongs to: the last commit that changed it and
# the nearest release tag before that commit (git describe). Stable while the
# spec is unchanged, however far ivynote moves on.
describe="unknown"
commit="unknown"
if top="$(git -C "$SRC" rev-parse --show-toplevel 2>/dev/null)"; then
    rel="$(git -C "$SRC" rev-parse --show-prefix)"
    rel="${rel%/}"
    commit="$(git -C "$top" log -1 --format=%H -- "$rel" ":(exclude)$rel/tools" 2>/dev/null || true)"
    [ -n "$commit" ] || commit="$(git -C "$top" rev-parse HEAD)"
    describe="$(git -C "$top" describe --tags --match 'v[0-9]*' --abbrev=7 "$commit" 2>/dev/null || git -C "$top" rev-parse --short=7 "$commit")"
    if [ -n "$(git -C "$top" status --porcelain -- "$rel" ":(exclude)$rel/tools")" ]; then
        describe="$describe-dirty"
        warn "the spec in $top has uncommitted changes; VERSION says $describe until they are committed in ivynote and synced again"
    fi
else
    warn "$SRC is not in a git checkout; VERSION cannot name an ivynote commit"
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
            if [ ! -f "$1/$rel" ]; then
                rm -f "$2/$rel"
                changed=$((changed + 1))
            fi
        done < <(cd "$2" && find . -type f | sed 's|^\./||')
        find "$2" -depth -type d -empty -delete
    fi
}

copy_file "$SRC/README.md" "$DST/README.md"
copy_file "$SRC/tokens.json" "$DST/tokens.json"
mirror_dir "$SRC/fixtures" "$DST/fixtures"
mirror_dir "$SRC/reference" "$DST/reference"

{
    echo "# Ivynote render spec stamp, written by scripts/sync-render-spec.sh; do not edit."
    echo "# describe/commit: the ivynote commit the spec comes from; content: hash of the files."
    echo "describe=$describe"
    echo "commit=$commit"
    echo "content=$(content_hash)"
} >"$TMP"
if ! cmp -s "$TMP" "$STAMP"; then
    cp "$TMP" "$STAMP"
    changed=$((changed + 1))
fi

if [ "$changed" -eq 0 ]; then
    log "spec/render up to date: ivynote $describe from $DESC"
else
    log "updated $changed file(s) in spec/render: ivynote $describe from $DESC"
    st="$(git -C "$ROOT" status --short -- spec/render 2>/dev/null || true)"
    if [ -n "$st" ]; then
        echo "$st" | sed 's/^/sync-spec:   /'
        warn "spec/render changed; commit it with your change"
    fi
fi
post_sync
