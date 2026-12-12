---
name: sync-with-nats-server
description: Bring this tree-sitter grammar up to date with the nats-server config lexer/parser on nats-server main, prove it with the upstream oracle, and open a PR for review. Use for the fortnightly sync run, or whenever asked whether the grammar still matches nats-server.
---

# Keep the grammar in sync with nats-server

This grammar describes the syntax that `nats-server` accepts in its config
files. There is exactly one authority on that syntax: the Go code in
`github.com/nats-io/nats-server/v2/conf`. Everything else (docs, blog posts,
example configs, "it looks like JSON/HCL", what the grammar or corpus already
says) is a guess. The grammar was first written by reverse engineering and
guessing, and most of its bugs have come from trusting an obvious reading over
what `conf/lex.go` actually does. This skill exists so we stop doing that.

## What is authoritative, in order

1. `conf/lex.go` decides which tokens exist and where they end. It is a
   state machine: the same character means different things in key position,
   value position, array position and map position. Read the state functions
   (`lexTop`, `lexKeyStart`, `lexKey`, `lexKeyEnd`, `lexValue`, `lexString`,
   `lexArrayValue`, `lexMapKeyStart`, `lexNumberOrDateOrStringOrIP`,
   `lexConvenientNumber`, `lexBlock`, ...) rather than the comments.
2. `conf/parse.go` decides what the tokens mean: variable lookup and scoping,
   `include`, the bcrypt `$2a$...` special case, which errors are lexical.
3. `conf/lex_test.go` and `conf/parse_test.go` say what upstream *intends*.
   The oracle extracts their inputs automatically (see below).
4. Running the real parser beats reading it. `tools/upstream-oracle` runs
   `conf.Parse` at the pinned commit; when in doubt, ask it.

Not authoritative for this repo: `server/opts.go` and option names. The grammar
is option-agnostic; option schemas are the business of `nats-server-lsp`.

## Lessons already paid for

Each of these was, or would have been, a bug from an obvious reading. Check
any change against them.

- **Keys are not `[A-Za-z0-9_]+`.** `lexKey` takes everything up to whitespace,
  `=` or `:`. Hyphens, Unicode (`prod-に`), dots, leading digits and `$SYS` are
  all plain keys (17d9b41; nats-server-lsp a829e1c).
- **`//` is not always a comment.** URLs contain `//`. Comment handling in
  `src/scanner.c` has to run in the right order (70c3bc5).
- **The key separator is optional.** `port 4222` is a pair; `cluster { }`
  needs no `=`. `lexKeyEnd` also skips newlines, so a key and its value may be
  on different lines, but `key =` followed by a newline is an error.
- **`#` after a key is a value, not a comment.** `lexValue` hands `#secret` to
  `lexString`. Inside arrays and between statements `#` starts a comment.
- **Durations are not numbers to the lexer.** `30s`, `100ms`, `1h` lex as
  strings, and option handlers parse them later. Size suffixes are
  `k m g t p e` followed by any of `b B i I`; so `2m` is the integer
  2,000,000, not two minutes. A suffix followed by anything else
  (`0K1abc`, `5e7bcd`) makes the whole token a string (nats-server #8263).
  We give unquoted strings shaped like Go durations their own `duration`
  node, purely so editors can highlight them; that is a presentation choice
  on top of the lexer's verdict, not a different verdict.
- **`$` starts a variable whenever it starts an unquoted value**, whatever
  follows: `$2a$11$...` lexes as a variable and `parse.go` rescues bcrypt
  hashes. Variables are never expanded inside quotes (nats-server-lsp 956d922),
  and any `key = value` inside a block defines a block-scoped variable
  (nats-server-lsp ccd61e2).
- **There is more syntax than JSON:** single-quoted strings (no escapes),
  quoted keys (`"my account" { }`, `'prod-east' = 1`), raw block strings
  `( ... )` whose closing `)` must sit alone on its own line, `;` as an
  optional terminator, `,` between top-level statements, a top-level `{ }`
  wrapper (plain JSON is a valid config), ISO 8601 Zulu datetimes, and a
  case-insensitive `include` keyword.
- **Upstream has bugs; do not copy them.** At the time of writing,
  `a = [1, 2]` is rejected by nats-server (an integer directly followed by
  `]` falls into `lexString`). The grammar accepts it. Rejecting what upstream
  rejects is nice to have; accepting what upstream accepts is required.

## Rules that keep this on the rails

- The bar is **no false errors**: every input that `conf.Parse` accepts must
  parse without ERROR or MISSING nodes. The only exceptions are entries in
  `test/upstream/known-divergences.txt`, each with a reason that cites
  `conf/lex.go`. Being more lenient than upstream is allowed.
- Every grammar change is justified by upstream code or upstream tests, named
  in the commit message (file, function, and upstream commit or PR number).
  Never edit an expected tree in `test/corpus/` just to make a test pass.
- Node names and fields are an API used by `queries/` and by editors. If a
  change renames, adds or removes a node type, update `queries/*.scm`, the
  README grammar diagram and `docs/editors/` in the same PR, and say so at the
  top of the PR description.
- Regenerate `src/parser.c` with the repo-pinned CLI
  (`node_modules/.bin/tree-sitter`, from `package.json`). Never edit generated
  files by hand. Other CLI versions rewrite `src/tree_sitter/*.h` and the
  header of `parser.c`; if you see that churn, you used the wrong binary.
- Do not bump the package version; releases are cut by hand.
- `.nats-server-sync` and the pin in `tools/upstream-oracle/go.mod` must name
  the same commit. `scripts/upstream-conformance.sh` refuses to run otherwise.
- Never delete a probe in `test/upstream/probes/`. Add one for every bug you
  fix, named after the feature.

## Procedure

### 0. Set up

```sh
npm ci                                   # provides node_modules/.bin/tree-sitter
export PATH="$PWD/node_modules/.bin:$PATH"
go version                               # Go needed for the oracle; it fetches its own toolchain
git clone --filter=blob:none https://github.com/nats-io/nats-server.git /tmp/nats-server
```

### 1. See what changed upstream

```sh
base=$(sed -n 's/^commit=//p' .nats-server-sync)
target=$(git -C /tmp/nats-server rev-parse origin/main)
git -C /tmp/nats-server log --oneline "$base..$target" -- conf/
git -C /tmp/nats-server diff "$base..$target" -- conf/
```

Read the whole `conf/` diff, including tests. For each commit, note whether
it changes lexing (token boundaries or types: `lex.go`), parsing semantics
(`parse.go`), or neither (copyright, API plumbing). Look up the upstream PR
for intent when the diff is subtle.

If nothing under `conf/` changed and step 3 passes, stop: report "no changes"
and do not open a PR just to move the marker.

### 2. Move the oracle to the target commit

```sh
cd tools/upstream-oracle
go get github.com/nats-io/nats-server/v2@"$target"
go mod tidy
cd ../..
```

Keep the `go` directive no higher than upstream's own `go.mod` needs. Then
update `.nats-server-sync` with the full `$target` SHA and its commit date.

### 3. Run the conformance check

```sh
scripts/upstream-conformance.sh --nats-server /tmp/nats-server -v
```

It extracts upstream's test inputs at the pinned commit into
`test/upstream/.extracted/`, adds the probes and (with `--nats-server`) every
`.conf` file in the nats-server tree, and compares the oracle's verdict with
tree-sitter's. `FALSE-ERROR` lines are what you must fix.

To see exactly how upstream tokenizes an input, drop a throwaway test into
the nats-server checkout (do not commit it):

```go
// /tmp/nats-server/conf/zz_test.go
package conf
import "testing"
func TestZZ(t *testing.T) {
	for _, s := range []string{"a = [1, 2]\n", "port 4222\n"} {
		lx, out := lex(s), ""
		for {
			it := lx.nextItem()
			out += " " + it.typ.String() + "(" + it.val + ")"
			if it.typ == itemEOF || it.typ == itemError { break }
		}
		t.Logf("%q:%s", s, out)
	}
}
```

Run it with `go test -v -run TestZZ ./conf/` inside `/tmp/nats-server`.

### 4. Change the grammar

For each upstream change or false error:

1. Write the failing corpus test first, in the right `test/corpus/*.txt`
   file, and a probe in `test/upstream/probes/<feature>.conf`.
2. Change `src/scanner.c` (token boundaries live here) and/or `grammar.js`.
3. `tree-sitter generate && tree-sitter test`
4. `tree-sitter parse examples/*.conf --stat` must report no errors.
5. `scripts/upstream-conformance.sh` must report `false-error=0`.
6. Update queries and docs if node types changed.

One logical change per commit. The commit message says which upstream
behaviour it follows and where that behaviour lives.

### 5. Open the PR

Branch from `main`, push, and open one PR for review. If an open sync PR
already exists, update that branch instead of opening a second one. Title:
`Sync grammar with nats-server <short-sha>`. The description must have:

- the range `<base>..<target>` and the list of upstream commits touching
  `conf/`, each linked, with one line on whether it needed a grammar change;
- conformance numbers before and after (`agree / lenient / known / false-error`);
- any node-type or query change, called out first;
- anything added to `known-divergences.txt`, and any upstream bug found
  (worth reporting to nats-io);
- anything you were unsure about, as an explicit question for the reviewer.

### When to stop and ask instead

Open a draft PR with your findings, or just report, rather than pushing
guesses, when: upstream rewrote large parts of `lex.go`; a fix would rename
node types used by editors; you cannot reach `false-error=0` without adding
known divergences; or the toolchain (Node, tree-sitter CLI, Go) is broken in a
way that is not about the grammar.
