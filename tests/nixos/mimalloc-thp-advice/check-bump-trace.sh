#!/usr/bin/env bash
# usage: check-bump-trace.sh <strace output of an evaluation>
set -eu
trace=$1

# BumpMemoryResource reserves 8 GiB regions (defaultReserveSize) and asks the
# kernel not to dump them. Without such a call no region was reserved, and the
# check below would pass for nothing. This matches a whole call on one line;
# if strace splits that call into `<unfinished ...>` and `<... resumed>`
# lines, the guard fails the test spuriously, but it never passes falsely.
if ! grep -Eq 'madvise\(0x[0-9a-f]+, 8589934592, MADV_DONTDUMP\) = 0$' "$trace"; then
  echo "the evaluation reserved no BumpMemoryResource region" >&2
  cat "$trace" >&2
  exit 1
fi

# No `\)` after the advice: strace splits a call that another thread
# interrupts into `MADV_HUGEPAGE <unfinished ...>` and a later resumed line.
if grep -E 'madvise\(0x[0-9a-f]+, 8589934592, MADV_HUGEPAGE' "$trace"; then
  echo "BumpMemoryResource asked for transparent huge pages" >&2
  exit 1
fi
