#!/usr/bin/env bash
# Launch the LATEST carbon build: scans the known build locations (main repo
# + any worktrees) and execs the most recently built binary, passing files
# through — so the desktop icon never runs a stale binary after a rebuild
# or a branch experiment.
set -u
candidates=(
  /home/alex/elements/carbon/build/carbon
  /home/alex/elements/carbon-wt-*/build/carbon
)
newest=""
newest_t=0
for c in ${candidates[@]}; do
  [ -x "$c" ] || continue
  t=$(stat -c %Y "$c" 2>/dev/null || echo 0)
  if [ "$t" -gt "$newest_t" ]; then newest_t=$t; newest="$c"; fi
done
if [ -z "$newest" ]; then
  notify-send "Carbon" "No built binary found — run cmake --build build in ~/elements/carbon" 2>/dev/null
  exit 1
fi
exec "$newest" "$@"
