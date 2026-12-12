# tree-sitter-nats-server-conf

A [tree-sitter](https://tree-sitter.github.io/) grammar for [NATS server](https://nats.io/) configuration files.

Provides syntax highlighting, code folding, indentation, and structural navigation for `.conf` files used by `nats-server`.

## Features

The grammar handles the full NATS server configuration format:

- **Comments**: `#` and `//` line comments
- **Key-value pairs**: with `=`, `:` or plain whitespace as the separator
- **Keys**: bare (anything up to whitespace, `=` or `:`, so `foo-bar`, `$SYS`, `prod-に`) or quoted with `"` or `'`
- **Blocks**: `cluster { }`, `jetstream { }`, `tls { }`, etc.; nesting to any depth; a top-level `{ }` wrapper, so plain JSON parses
- **Terminators**: newline, `;` or `,`
- **Arrays**: `[value1, value2]` with commas or newlines, comments allowed between values
- **Strings**: `"..."` with escape sequences, `'...'` raw, `( ... )` raw multi-line blocks, and unquoted strings (URLs, paths, IP addresses, subjects)
- **Numbers**: integers and floats; integers may carry size suffixes (`k`, `MB`, `GiB`, `p`, `e`, ...)
- **Durations**: unquoted `30s`, `1h30m`, `100ms` get their own `duration` node (highlighted as a number). To nats-server's lexer they are strings that option handlers parse with Go's `time.ParseDuration`; note that `2m` is the integer 2,000,000 to the lexer, not two minutes
- **Datetimes**: ISO 8601 Zulu, `2024-01-15T12:00:00Z`
- **Booleans**: `true`/`false`, `yes`/`no`, `on`/`off` (case insensitive)
- **Variables**: `$VARNAME` references (bcrypt hashes such as `$2a$11$...` are strings)
- **Include directives**: `include ./path/to/file.conf`

The grammar is checked against nats-server's own parser; see
[Staying in sync with nats-server](#staying-in-sync-with-nats-server).

## Quick Start

```bash
# Install dependencies
npm install
# This is more reliable than the npm approach, so we've split it out.
# Assumes that you have rust/cargo installed and ~/.cargo/bin in $PATH already.
command -v tree-sitter || cargo install tree-sitter-cli

# Generate the parser
tree-sitter generate

# Run tests
tree-sitter test

# Parse a file
tree-sitter parse examples/basic.conf
```

## Building

```bash
# Build the shared library
make

# Install system-wide
sudo make install
```

## Editor Integration

- [Neovim](docs/editors/neovim.md) — nvim-treesitter setup with highlighting, folding, and indentation
- [Helix](docs/editors/helix.md) — languages.toml configuration and query installation
- [VS Code](docs/editors/vscode.md) — Extension setup with TextMate grammar fallback
- [Emacs](docs/editors/emacs.md) — Built-in treesit (29+) and emacs-tree-sitter setup
- [Zed](docs/editors/zed.md) — Extension with tree-sitter grammar and query files
- [Nova](docs/editors/nova.md) — Panic Nova extension with syntax definition

## Grammar Structure

```
source_file
├── comment              # or // line comments
├── include_directive    include <path>
├── pair                 key = value,  key: value,  key value
│   ├── key              identifier | quoted_key
│   └── value
│       ├── string       "double", 'single', ( block ), or bare_string
│       ├── number       42, -1, 3.14, 1GB, 2MiB
│       ├── boolean      true/false/yes/no/on/off
│       ├── datetime     2024-01-15T12:00:00Z
│       ├── duration     30s, 1h30m, 100ms
│       ├── variable_reference  $VARNAME
│       └── array        [...]
├── block_definition     name { ... }
│   └── block            { statements... }
└── block                top-level { ... } (JSON style)
```

## Language Bindings

Bindings are available for:

- **C** — `bindings/c/`
- **Go** — `bindings/go/` + `go.mod`
- **Node.js** — `bindings/node/`
- **Python** — `bindings/python/` + `pyproject.toml`
- **Rust** — `bindings/rust/` + `Cargo.toml`
- **Swift** — `bindings/swift/` + `Package.swift`

## Examples

See the [`examples/`](examples/) directory for sample configuration files:

- `basic.conf` — Simple server setup
- `cluster.conf` — Cluster with routes and TLS
- `jetstream.conf` — JetStream with accounts
- `full.conf` — Comprehensive configuration

## Staying in sync with nats-server

The authority on config syntax is nats-server's `conf` package. A small Go
tool, `tools/upstream-oracle`, runs that parser at the commit recorded in
`.nats-server-sync`, and `task test:upstream` (run in CI) checks that every
input nats-server accepts also parses here: our probes, the inputs from
upstream's own lexer and parser tests, and optionally every `.conf` file in a
nats-server checkout. The update procedure is
[`.claude/skills/sync-with-nats-server/SKILL.md`](.claude/skills/sync-with-nats-server/SKILL.md).

## License

MIT — see [LICENSE](LICENSE).
