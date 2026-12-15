#!/usr/bin/env bash
set -Eeuo pipefail
[[ $# = 1 && ! -e "$1" ]] || { echo 'Usage: test-clone-source.sh NEW_FIXTURE_DIRECTORY'; exit 2; }
importer=$(realpath "$(dirname "${BASH_SOURCE[0]}")/clone-source.sh")
mkdir -p "$1"
cd "$1"
fixture=$PWD
git init --initial-branch=fixture origin
git -C origin config user.name 'Source Fixture'
git -C origin config user.email fixture@example.invalid
printf 'first\n' >origin/input
git -C origin add input
git -C origin commit -m first
printf 'second\n' >origin/input
git -C origin commit -am second
git clone --depth=1 "file://$fixture/origin" shallow
git -C shallow bundle create "$fixture/source.bundle" fixture
if git clone --branch fixture source.bundle missing-boundary >first-failure.log 2>&1; then
  echo 'FAIL: shallow bundle unexpectedly cloned without its boundary'; exit 1;
fi
grep -q 'Failed to traverse parents' first-failure.log
cp shallow/.git/shallow source.bundle.shallow
bash "$importer" "$fixture/source.bundle" fixture restored
test "$(git -C restored rev-parse HEAD)" = "$(git -C shallow rev-parse HEAD)"
cmp shallow/input restored/input
git -C restored fsck --connectivity-only
git -C origin bundle create "$fixture/complete.bundle" fixture
bash "$importer" "$fixture/complete.bundle" fixture complete
test "$(git -C complete rev-parse HEAD)" = "$(git -C origin rev-parse HEAD)"
git -C complete fsck --connectivity-only
printf 'invalid\n' >invalid.bundle.shallow
cp source.bundle invalid.bundle
if bash "$importer" "$fixture/invalid.bundle" fixture invalid >invalid.log 2>&1; then
  echo 'FAIL: invalid boundary was accepted'; exit 1;
fi
test ! -e invalid
echo 'PASS: shallow import, complete import and invalid-boundary refusal'
