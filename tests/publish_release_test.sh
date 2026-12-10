#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# tools/publish_release.sh on a scratch pair of repos (a private "dev", a public "pub"): a release lands on the
# public side as one commit with dev's files, tagged, credited, and recorded on dev; each check refuses what it should;
# a patch starts its public branch from the version's tag.
set -eu
SCRIPT="$(cd "$(dirname "$0")/.." && pwd)/tools/publish_release.sh"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
export DEV_REMOTE=dev PUB_REMOTE=pub GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
fail() { echo "publish_release_test: FAIL: $*" >&2; exit 1; }
refuses() {   # refuses WHY VERSION: the script must stop, saying WHY (a phrase of its message), and publish nothing
    why="$1"; shift
    before="$(git ls-remote pub | sort)"
    if sh "$SCRIPT" "$@" --yes >"$T/out" 2>&1; then fail "it published although $WHAT"; fi
    grep -q "$why" "$T/out" || { cat "$T/out"; fail "refused, but not because $WHAT"; }
    [ "$(git ls-remote pub | sort)" = "$before" ] || fail "the public repo changed although $WHAT"
}
built() {     # a stand-in for ./build.sh --release V: the package and the tree it came from
    mkdir -p build; : > "build/niagara-drift-$1.fwsc"; git rev-parse 'HEAD^{tree}' > "build/niagara-drift-$1.fwsc.tree"
}

git init -q --bare -b main "$T/dev.git"; git init -q --bare -b main "$T/pub.git"
git init -q -b main "$T/w"; cd "$T/w"
git config user.name "Evan Yerburgh"; git config user.email "51434640+evanyerburgh@users.noreply.github.com"
git remote add dev "$T/dev.git"; git remote add pub "$T/pub.git"
printf 'build/\n' > .gitignore
printf '# Changes\n\n## 0.1 (2026-10)\n\n- The first.\n' > CHANGELOG.md
git add -A; git commit -q -m "0.1"
git push -q dev main; git push -q pub main
git tag -a v0.1 -m v0.1; git push -q pub v0.1

# the work after the move: private, by someone else, by a bot, by Evan under another name, one crediting a third person
echo a > a.txt; git add a.txt
git -c user.name="Pat Doe" -c user.email=pat@example.com commit -q -m "A borrowed piece"
echo c > c.txt; git add c.txt
git -c user.name="claude[bot]" -c user.email="209825114+claude[bot]@users.noreply.github.com" commit -q -m "A bot's fix"
echo d > d.txt; git add d.txt
git -c user.name="evanyerburgh" commit -q -m "Merged on GitHub

Co-authored-by: Pat D. <PAT@example.com>"
printf '# Changes\n\n## 0.2 (2026-11)\n\n- The second.\n\n## 0.1 (2026-10)\n\n- The first.\n' > CHANGELOG.md
git add -A; git commit -q -m "The release PR

Co-authored-by: Sam Roe <sam@example.com>
Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
git push -q dev main

WHAT="there's no build"; refuses "no build/" 0.2
echo x > a.txt; built 0.2
WHAT="the checkout has changes"; refuses "uncommitted" 0.2
git checkout -q a.txt
echo y > b.txt; git add b.txt; git commit -q -m "after the build"; git push -q dev main
WHAT="the build is from another commit"; refuses "wasn't built from" 0.2
built 0.2
built 0.3
WHAT="the CHANGELOG has no entry"; refuses "no '## 0.3'" 0.3
git checkout -q -b elsewhere; git commit -q --allow-empty -m "not on dev"; built 0.2
WHAT="HEAD isn't dev's main"; refuses "check out main" 0.2
git checkout -q main; built 0.2

sh "$SCRIPT" 0.2 --yes >"$T/out" 2>&1 || { cat "$T/out"; fail "the release was refused"; }
git fetch -q pub; git fetch -q dev
C="$(git rev-parse pub/main)"
[ "$(git rev-parse "$C^{tree}")" = "$(git rev-parse 'dev/main^1^{tree}')" ] ||
    fail "the public files aren't dev's"
[ "$(git rev-list --parents -n1 "$C" | wc -w)" -eq 2 ] || fail "the public commit has more than one parent"
[ "$(git rev-parse "$C^")" = "$(git rev-parse 'v0.1^{commit}')" ] || fail "the public commit isn't on the old public main"
git log -1 --format=%B "$C" > "$T/msg"
head -1 "$T/msg" | grep -qx "Niagara Drift 0.2" || fail "the message's title"
grep -qx -- "- The second." "$T/msg" || fail "the message lacks the CHANGELOG entry"
grep -q -- "- The first." "$T/msg" && fail "the message has the older entry"
grep -qx "Co-authored-by: Pat Doe <pat@example.com>" "$T/msg" || fail "the other author isn't credited"
grep -qx "Co-authored-by: Sam Roe <sam@example.com>" "$T/msg" || fail "the co-author isn't credited"
grep -qi "anthropic\|Evan Yerburgh\|evanyerburgh\|\[bot\]" "$T/msg" && fail "Evan, Claude or a bot credited as co-authors"
[ "$(grep -ci "pat@example.com" "$T/msg")" -eq 1 ] || fail "Pat credited more than once (two names, one email)"
git log -1 --format=%B "$C" | grep -q "borrowed" && fail "a dev commit message went public"
[ "$(git log -1 --format='%an <%ae>' "$C")" = "Evan Yerburgh <51434640+evanyerburgh@users.noreply.github.com>" ] ||
    fail "the public commit's author"
[ "$(git ls-remote pub refs/tags/v0.2 | wc -l)" -eq 1 ] || fail "no tag v0.2 on the public repo"
[ "$(git rev-parse 'v0.2^{commit}')" = "$C" ] || fail "the tag isn't on the public commit"
[ "$(git rev-parse 'dev/main^2')" = "$C" ] || fail "dev doesn't record the public commit"
[ "$(git rev-parse 'dev/main^{tree}')" = "$(git rev-parse "$C^{tree}")" ] || fail "dev's files changed"
git ls-remote dev 'refs/tags/*' | grep -q . && fail "a tag reached dev"

WHAT="the tag is already public"; refuses "already on pub" 0.2

# something lands on the public main that dev doesn't have: the next release must stop, not undo it
git checkout -q -b fix "$C"; echo typo > site.txt; git add site.txt; git commit -q -m "A fix on the public side"
git push -q pub fix:main; git checkout -q main
printf '# Changes\n\n## 0.3 (2026-12)\n\n- The third.\n\n' > CHANGELOG.md; git commit -q -am "0.3"; git push -q dev main
built 0.3
WHAT="the public main has a commit dev lacks"; refuses "has commits dev doesn't" 0.3
git merge -q --no-edit pub/main; git push -q dev main; built 0.3
# the tag's push is refused once: the branch is public, no tag; a second run finishes it
printf '#!/bin/sh\nwhile read o n r; do case "$r" in refs/tags/*) exit 1;; esac; done\n' > "$T/pub.git/hooks/pre-receive"
chmod +x "$T/pub.git/hooks/pre-receive"
sh "$SCRIPT" 0.3 --yes >"$T/out" 2>&1 && fail "0.3 published although its tag was refused"
grep -q "run this again" "$T/out" || { cat "$T/out"; fail "a refused tag doesn't say how to finish"; }
git fetch -q pub; C3="$(git rev-parse pub/main)"
[ -z "$(git ls-remote pub refs/tags/v0.3)" ] || fail "v0.3 public although refused"
rm "$T/pub.git/hooks/pre-receive"
sh "$SCRIPT" 0.3 --yes >"$T/out" 2>&1 || { cat "$T/out"; fail "0.3's second run, after a refused tag, was refused"; }
git fetch -q pub; git fetch -q dev
[ "$(git rev-parse pub/main)" = "$C3" ] || fail "the second run made another public commit"
[ "$(git rev-parse 'v0.3^{commit}')" = "$C3" ] && [ -n "$(git ls-remote pub refs/tags/v0.3)" ] || fail "the second run's tag"
[ "$(git rev-parse 'dev/main^2')" = "$C3" ] || fail "dev doesn't record 0.3 after the second run"
git cat-file -e pub/main:site.txt 2>/dev/null || fail "the public fix was undone"

# a patch on 0.2: dev's release-0.2 from the tag; the public release-0.2 is made from v0.2
git checkout -q -b release-0.2 'v0.2^{commit}'
printf '# Changes\n\n## 0.2.1 (2026-11)\n\n- A fix.\n\n## 0.2 (2026-11)\n\n- The second.\n' > CHANGELOG.md
git commit -q -am "0.2.1"; git push -q dev release-0.2; built 0.2.1
# dev refuses the record once (as if it moved): the release is public and the script says how to finish
printf '#!/bin/sh\nexit 1\n' > "$T/dev.git/hooks/pre-receive"; chmod +x "$T/dev.git/hooks/pre-receive"
sh "$SCRIPT" 0.2.1 --yes >"$T/out" 2>&1 && fail "the patch said done although dev refused its record"
grep -q "Finish by hand" "$T/out" || { cat "$T/out"; fail "a refused record doesn't say how to finish"; }
rm "$T/dev.git/hooks/pre-receive"
git fetch -q dev && git merge -q --no-edit dev/release-0.2 && git push -q dev HEAD:refs/heads/release-0.2
git fetch -q pub; git fetch -q dev
[ "$(git rev-parse 'dev/release-0.2^2')" = "$(git rev-parse pub/release-0.2)" ] || fail "dev doesn't record the patch"
[ "$(git rev-parse 'pub/release-0.2^')" = "$(git rev-parse 'v0.2^{commit}')" ] || fail "the patch isn't on v0.2"
[ "$(git rev-parse 'v0.2.1^{commit}')" = "$(git rev-parse pub/release-0.2)" ] || fail "the patch's tag"
[ "$(git rev-parse pub/main)" = "$(git rev-parse 'v0.3^{commit}')" ] || fail "the patch moved the public main"

# a patch with no release branch on dev (main is still that version's line, as 0.4.1): it goes on the public main
git checkout -q main
printf '# Changes\n\n## 0.3.1 (2026-12)\n\n- A fix to 0.3.\n\n## 0.3 (2026-12)\n\n- The third.\n' > CHANGELOG.md
git commit -q -am "0.3.1"; git push -q dev main; built 0.3.1
sh "$SCRIPT" 0.3.1 --yes >"$T/out" 2>&1 || { cat "$T/out"; fail "a patch from main was refused"; }
git fetch -q pub; git fetch -q dev
[ "$(git rev-parse 'pub/main^')" = "$C3" ] || fail "the patch from main isn't on the public main"
[ "$(git rev-parse 'v0.3.1^{commit}')" = "$(git rev-parse pub/main)" ] || fail "the patch from main's tag"
[ "$(git rev-parse 'dev/main^2')" = "$(git rev-parse pub/main)" ] || fail "dev's main doesn't record the patch"
git rev-parse -q --verify pub/release-0.3 >/dev/null && fail "a patch from main made a release branch"

echo "publish_release_test: ok"
