#!/bin/bash
# Merge acidanthera's master into this fork's master, then rebase picker-mods
# onto it. Nothing is pushed unless both succeed.
#
# Run from a full clone of the fork. UPSTREAM overrides the source repository.
set -euo pipefail

UPSTREAM="${UPSTREAM:-https://github.com/acidanthera/OpenCorePkg}"

git fetch origin master picker-mods
git fetch "$UPSTREAM" master
NEW="$(git rev-parse FETCH_HEAD)"

git checkout -q -B master origin/master
if ! git merge --no-edit "$NEW"; then
  git merge --abort
  echo "error: upstream master conflicts with this fork's master" >&2
  exit 2
fi

git checkout -q -B picker-mods origin/picker-mods
OLD_TIP="$(git rev-parse HEAD)"
BASE="$(git show HEAD:.mods-base | tr -d '[:space:]')"
if [ "$BASE" = "$(git rev-parse master)" ]; then
  echo "already up to date"
  git checkout -q master
  git push origin master
  exit 0
fi

if ! git rebase --onto master "$BASE"; then
  git status --short
  git rebase --abort
  echo "error: the mods conflict with the new code and need updating by hand" >&2
  exit 2
fi

git rev-parse master > .mods-base
git add .mods-base
# Keep a single commit for the base marker rather than one per sync.
if [ "$(git diff-tree --no-commit-id --name-only -r HEAD)" = ".mods-base" ]; then
  git commit -q --amend --no-edit
else
  git commit -q -m "picker-mods: rebase onto master"
fi

git checkout -q master
git push --atomic --force-with-lease="picker-mods:$OLD_TIP" origin master picker-mods
