#!/usr/bin/env bash
# Verifies that every non-merge commit in a range carries a Signed-off-by line.
# Usage: tools/check_dco.sh <base-ref> <head-ref>
set -euo pipefail

if [ "$#" -ne 2 ]; then
    echo "usage: $0 <base-ref> <head-ref>" >&2
    exit 2
fi

base="$1"
head="$2"
status=0

for commit in $(git rev-list --no-merges "${base}..${head}"); do
    if ! git log -1 --format=%B "$commit" | grep -Eq '^Signed-off-by: .+ <[^<>@ ]+@[^<>@ ]+>$'; then
        echo "Missing Signed-off-by: $(git log -1 --format='%h %s' "$commit")"
        status=1
    fi
done

if [ "$status" -ne 0 ]; then
    echo
    echo "Every commit needs a sign-off. Fix with: git rebase --signoff <base> (see CONTRIBUTING.md)"
fi
exit "$status"
