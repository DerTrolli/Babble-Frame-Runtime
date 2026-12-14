#!/usr/bin/env bash
# Merges the newest upstream main into a new sync/upstream-<date> branch and pushes it, so that CI can test it
# before it goes into main. Usage: tools/sync_upstream.sh [--no-push]
set -euo pipefail
UPSTREAM_URL="https://github.com/Project-Babble/Babble-Frame-Runtime.git"
cd "$(git rev-parse --show-toplevel)"
if [[ -n "$(git status --porcelain --untracked-files=no)" ]]; then
    echo "The work tree has changes; commit or stash them first." >&2
    exit 1
fi
git remote get-url upstream >/dev/null 2>&1 || git remote add upstream "$UPSTREAM_URL"
git fetch --quiet upstream main
git fetch --quiet origin main
new=$(git rev-list --count origin/main..upstream/main)
if [[ "$new" == 0 ]]; then
    echo "Up to date with upstream."
    exit 0
fi
branch="sync/upstream-$(date +%Y%m%d)"
git checkout --quiet -B "$branch" origin/main
if ! git merge --no-edit upstream/main; then
    echo "Merge conflict in:" >&2
    git diff --name-only --diff-filter=U >&2
    git merge --abort
    exit 2
fi
echo "Merged $new upstream commit(s) into $branch."
if [[ "${1:-}" != "--no-push" ]]; then
    git push --quiet -u origin "$branch"
    echo "Pushed $branch. Merge it into main when CI is green."
fi
