#!/usr/bin/env bash
# usage: check-bump-trace-controls.sh <check-bump-trace.sh>
# Synthetic traces that check-bump-trace.sh must pass or fail, each for its
# own reason, so that a check which can no longer fail is caught.
set -eu
check=$1
d=$(mktemp -d)
dontdump='123   madvise(0x7f0000000000, 8589934592, MADV_DONTDUMP) = 0'

printf '%s\n' "$dontdump" > "$d/clean"
bash "$check" "$d/clean"

expectFail() { # name, message the check must give
  if bash "$check" "$d/$1" 2> "$d/$1.err"; then
    echo "check-bump-trace.sh passed the $1 trace" >&2
    exit 1
  fi
  if ! grep -qF "$2" "$d/$1.err"; then
    echo "check-bump-trace.sh failed the $1 trace for another reason:" >&2
    cat "$d/$1.err" >&2
    exit 1
  fi
}
printf '%s\n' "$dontdump" '123   madvise(0x7f0000000000, 8589934592, MADV_HUGEPAGE) = 0' > "$d/advised"
expectFail advised "BumpMemoryResource asked for transparent huge pages"
printf '%s\n' "$dontdump" '123   madvise(0x7f0000000000, 8589934592, MADV_HUGEPAGE <unfinished ...>' \
  '124   <... madvise resumed>) = 0' > "$d/unfinished"
expectFail unfinished "BumpMemoryResource asked for transparent huge pages"
printf '%s\n' '123   madvise(0x7f0000000000, 1073741824, MADV_DONTDUMP) = 0' > "$d/noregion"
expectFail noregion "the evaluation reserved no BumpMemoryResource region"
