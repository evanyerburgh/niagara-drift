#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Publish a release to the public repo as one commit (the release skill's step 2).
#   tools/publish_release.sh X.Y [--yes]       a release, from dev's main
#   tools/publish_release.sh X.Y.Z [--yes]     a patch, from dev's release-X.Y; from dev's main when there's no
#                                              release-X.Y (main is still X.Y's line: 0.4.1)
# Work is developed on the private repo (remote "dev") and reaches the public one (remote "origin") only here: dev's
# files at the release, as one commit on top of the public branch, tagged vX.Y (release.yml then builds and signs
# it). Then dev records that commit (merge -s ours: dev's files unchanged), so the next release can check that
# nothing on the public side would be undone. Run after the release PR is merged on dev and
# ./build.sh --release X.Y has built from that commit, clean.
# Nothing public happens until every check has passed and the changes are confirmed (--yes skips the question).
# DEV_REMOTE / PUB_REMOTE / PUB_BASE are for the tests (tests/publish_release_test.sh) and a first patch's base.
set -eu
die() { echo "publish_release: $*" >&2; exit 1; }
V="${1:-}"; YES="${2:-}"
DEV="${DEV_REMOTE:-dev}"; PUB="${PUB_REMOTE:-origin}"
cd "$(git rev-parse --show-toplevel)"

case "$V" in
    [0-9]*.[0-9]*.[0-9]*) BR="release-${V%.*}" ;;      # X.Y.Z: a patch on release-X.Y (or main: below)
    [0-9]*.[0-9]*)        BR=main ;;
    *) die "usage: tools/publish_release.sh X.Y[.Z] [--yes]" ;;
esac
[ -z "$YES" ] || [ "$YES" = --yes ] || die "unknown option $YES"

# 1. where we are: dev's branch, clean, and the release build made from exactly it
git fetch -q "$DEV"
git fetch -q --tags "$PUB"
# a patch whose version has no release branch on dev is main's: nothing newer has merged since X.Y (0.4.1)
[ "$BR" = main ] || git rev-parse -q --verify "$DEV/$BR" >/dev/null || BR=main
[ -z "$(git status --porcelain)" ] || die "the checkout has uncommitted changes"
[ "$(git rev-parse HEAD)" = "$(git rev-parse "$DEV/$BR")" ] || die "check out $BR as on $DEV ($DEV/$BR) first"
PKG="build/niagara-drift-$V.fwsc"
[ -f "$PKG" ] && [ -f "$PKG.tree" ] || die "no $PKG (or its .tree): run ./build.sh --release $V first"
TREE="$(git rev-parse 'HEAD^{tree}')"
[ "$(cat "$PKG.tree")" = "$TREE" ] || die "$PKG wasn't built from this commit (or was built with changes): build it again"
awk -v h="## $V " 'index($0, h) == 1 { f = 1 } END { exit !f }' CHANGELOG.md || die "CHANGELOG.md has no '## $V' entry"
[ -z "$(git ls-remote --tags "$PUB" "refs/tags/v$V")" ] || die "v$V is already on $PUB"

# 2. the public side: its branch (or, for a version's first patch, its release tag); nothing there that dev lacks
if git rev-parse -q --verify "$PUB/$BR" >/dev/null; then
    BASE="${PUB_BASE:-$PUB/$BR}"
else
    BASE="${PUB_BASE:-v${V%.*}}"                         # the first patch of X.Y starts from the tag vX.Y
fi
BASE="$(git rev-parse --verify "$BASE^{commit}")" || die "no public base $BASE"
ME_NAME="Evan Yerburgh"; ME_MAIL="51434640+evanyerburgh@users.noreply.github.com"
RESUME=""
if [ "$(git rev-parse "$BASE^{tree}")" = "$TREE" ]; then
    # the public branch has these files already: a run that pushed the branch but not the tag picks up from there
    [ "$(git log -1 --format=%s "$BASE")" = "Niagara Drift $V" ] && [ "$(git log -1 --format=%ae "$BASE")" = "$ME_MAIL" ] ||
        die "nothing to release: $PUB already has these files"
    RESUME=1; C="$BASE"; BASE="$(git rev-parse "$C^")"
fi
git merge-base --is-ancestor "$BASE" HEAD ||
    die "$PUB has commits dev doesn't ($BASE): merge them into $DEV's $BR first, so the release doesn't undo them"

# 3. the message: the version, its CHANGELOG entry, every other author since the last release (by email, once
# each: not Evan under any name, not Claude, not a bot)
MSG="$(mktemp)"; trap 'rm -f "$MSG"' EXIT
if [ -n "$RESUME" ]; then
    git log -1 --format=%B "$C" > "$MSG"
else
{
    printf 'Niagara Drift %s\n\n' "$V"
    awk -v h="## $V " 'index($0, h) == 1 { on = 1; next } on && /^## / { exit } on' CHANGELOG.md |
        sed -e '/./,$!d' | sed -e ':a' -e '/^\n*$/{$d;N;ba' -e '}'
    AUTH="$(git log --reverse --format='%an <%ae>%n%(trailers:key=Co-authored-by,valueonly)' "$BASE..HEAD" |
            awk -v me="$ME_MAIL" '
                match($0, /<[^>]*>[ \t]*$/) {
                    m = tolower(substr($0, RSTART + 1, RLENGTH - 1)); sub(/>[ \t]*$/, "", m)
                    if (m == tolower(me) || m ~ /(^|[@.])anthropic\.com$/ || m ~ /\[bot\]@/ || m ~ /^noreply@github\.com$/) next
                    if (!(m in seen)) { seen[m] = 1; print }
                }')"
    if [ -n "$AUTH" ]; then
        printf '\n'
        printf '%s\n' "$AUTH" | sed 's/^/Co-authored-by: /'
    fi
} > "$MSG"
fi

# 4. the commit: dev's files, one parent (the public branch), by Evan
[ -n "$RESUME" ] ||
C="$(GIT_AUTHOR_NAME="$ME_NAME" GIT_AUTHOR_EMAIL="$ME_MAIL" GIT_COMMITTER_NAME="$ME_NAME" GIT_COMMITTER_EMAIL="$ME_MAIL" \
     git commit-tree "$TREE" -p "$BASE" -F "$MSG")"
[ "$(git rev-parse "$C^{tree}")" = "$TREE" ] || die "the public commit's files differ from the build's"

# 5. show it, and ask
[ -z "$RESUME" ] || echo "== $PUB $BR already has this release ($(git rev-parse --short "$C")); its tag and dev's record are left to do"
echo "== the public $BR gets, on top of $(git rev-parse --short "$BASE"):"
git diff --stat "$BASE" "$C" | tail -25
echo "== its message:"
sed 's/^/   /' "$MSG"
if [ "$YES" != --yes ]; then
    printf 'Publish Niagara Drift %s to %s (%s, tag v%s)? [y/N] ' "$V" "$PUB" "$BR" "$V"
    read -r ok
    [ "$ok" = y ] || die "nothing published"
fi

# 6-7. the public branch, then the tag (release.yml builds and signs it); a refused push stops before the tag, and a
# refused tag is picked up by running this again (the branch is already there: step 2 sees it)
[ -n "$RESUME" ] || git push -q "$PUB" "$C:refs/heads/$BR"
git tag -d "v$V" >/dev/null 2>&1 || true            # a tag left by a run that couldn't push it (not public: step 1)
GIT_COMMITTER_NAME="$ME_NAME" GIT_COMMITTER_EMAIL="$ME_MAIL" git tag -a "v$V" -m "Niagara Drift $V" "$C"
git push -q "$PUB" "refs/tags/v$V" ||
    die "$PUB $BR has the release ($(git rev-parse --short "$C")) but the tag v$V didn't go: run this again to finish"

# 8. dev records it: its files unchanged, the public commit now in its history
GIT_COMMITTER_NAME="$ME_NAME" GIT_COMMITTER_EMAIL="$ME_MAIL" GIT_AUTHOR_NAME="$ME_NAME" GIT_AUTHOR_EMAIL="$ME_MAIL" \
    git merge -q -s ours --no-ff "$C" -m "Public as Niagara Drift $V ($(git rev-parse --short "$C"))"
git push -q "$DEV" "HEAD:refs/heads/$BR" || die "v$V is public, but $DEV's $BR didn't take its record (it moved?). Finish by hand:
    git fetch $DEV && git merge --no-edit $DEV/$BR && git push $DEV HEAD:refs/heads/$BR
(the next release checks that $DEV has the public commit)"

echo "published Niagara Drift $V: $PUB $BR at $(git rev-parse --short "$C"), tag v$V (release.yml is building it)"
echo "next (the release skill): the release's notes, its package against $PKG, then the site"
