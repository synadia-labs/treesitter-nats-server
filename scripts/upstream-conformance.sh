#!/usr/bin/env bash
# Compare the tree-sitter grammar against the real nats-server config parser.
#
# The oracle (tools/upstream-oracle) runs github.com/nats-io/nats-server/v2/conf
# at the version pinned in tools/upstream-oracle/go.mod.  For every input we
# ask the oracle for a verdict and ask tree-sitter whether the parse tree has
# ERROR or MISSING nodes.
#
#   FALSE-ERROR  upstream accepts, tree-sitter errors       -> FAIL (fix grammar,
#                or list in test/upstream/known-divergences.txt with a reason)
#   LENIENT      upstream rejects, tree-sitter parses       -> reported, allowed
#
# Inputs:
#   test/upstream/probes/*.conf           curated probes (checked in)
#   snippets extracted from the pinned upstream conf/*_test.go, regenerated
#   into test/upstream/.extracted/ (gitignored) on every run
#   with --nats-server DIR: every *.conf in that nats-server checkout
#
# Usage: scripts/upstream-conformance.sh [--nats-server DIR] [--verbose]
set -euo pipefail

repo_root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$repo_root"

ns_dir=""
verbose=false
while [ $# -gt 0 ]; do
  case "$1" in
    --nats-server) ns_dir="$2"; shift 2 ;;
    --verbose|-v) verbose=true; shift ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done

if [ -x node_modules/.bin/tree-sitter ]; then
  TS="$repo_root/node_modules/.bin/tree-sitter"
else
  TS="$(command -v tree-sitter)" || { echo "tree-sitter CLI not found" >&2; exit 2; }
fi

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

( cd tools/upstream-oracle && go build -o "$work/oracle" . )
# -extract uses `go list -m`, so it must run inside the oracle's module.
extracted="$repo_root/test/upstream/.extracted"
rm -rf "$extracted"
if ! ( cd tools/upstream-oracle && "$work/oracle" -extract "$extracted" ) 2>"$work/extract.log"; then
  cat "$work/extract.log" >&2; exit 2
fi
sed 's/^/# /' "$work/extract.log"
pinned="$(cd tools/upstream-oracle && go list -m -f '{{.Version}}' github.com/nats-io/nats-server/v2)"
marker="$(sed -n 's/^commit=//p' .nats-server-sync)"
echo "# oracle pinned to: $pinned; .nats-server-sync commit=$marker"
# Guardrail: the oracle pin and the recorded sync commit must name the same commit.
case "$pinned" in
  *-"${marker:0:12}") ;;
  *) echo "ERROR: tools/upstream-oracle/go.mod pins $pinned but .nats-server-sync says $marker" >&2; exit 2 ;;
esac

"$TS" generate >/dev/null

inputs=()
for f in test/upstream/probes/*.conf test/upstream/.extracted/*.conf; do
  [ -e "$f" ] && inputs+=("$f")
done
if [ -n "$ns_dir" ]; then
  while IFS= read -r -d '' f; do inputs+=("$f"); done \
    < <(find "$ns_dir" -name '*.conf' -not -path '*/node_modules/*' -print0)
fi

known_file=test/upstream/known-divergences.txt
is_known() {
  # known-divergences.txt: "<basename> <reason...>", '#' comments allowed
  [ -f "$known_file" ] && grep -qE "^$(basename "$1" | sed 's/[.[\*^$]/\\&/g')([[:space:]]|$)" "$known_file"
}

false_errors=0; lenient=0; agree=0; known=0
for f in "${inputs[@]}"; do
  verdict="$("$work/oracle" "$f" | awk '{print $1}')"
  if "$TS" parse -q "$f" >/dev/null 2>&1; then ts=ok; else ts=error; fi
  case "$verdict/$ts" in
    VALID/error|SEMANTIC/error)
      if is_known "$f"; then
        known=$((known+1)); $verbose && echo "KNOWN        $f"
      else
        false_errors=$((false_errors+1)); echo "FALSE-ERROR  $f"
      fi ;;
    INVALID/ok)
      lenient=$((lenient+1)); $verbose && echo "LENIENT      $f" ;;
    *)
      agree=$((agree+1)); $verbose && echo "agree        $verdict/$ts $f" ;;
  esac
done

echo "# inputs=${#inputs[@]} agree=$agree lenient=$lenient known-divergence=$known false-error=$false_errors"
[ "$false_errors" -eq 0 ]
