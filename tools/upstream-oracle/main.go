// Command upstream-oracle asks the real nats-server configuration parser
// (github.com/nats-io/nats-server/v2/conf) whether inputs are lexically and
// syntactically valid.  It is the source of truth that the tree-sitter grammar
// is checked against: see .claude/skills/sync-with-nats-server/SKILL.md.
//
// Usage:
//
//	upstream-oracle FILE...          # one verdict line per file
//	upstream-oracle -corpus DIR      # every *.txt corpus file under DIR
//	upstream-oracle -extract OUTDIR  # write the config snippets found in the
//	                                 # pinned nats-server conf/*_test.go files
//	                                 # to OUTDIR, one .conf file per snippet
//
// Verdicts:
//
//	VALID    the upstream lexer and parser accepted the input
//	SEMANTIC the input lexed and parsed, but conf.Parse failed later for a
//	         reason the grammar cannot see (undefined $variable, missing
//	         include file, integer out of range, ...).  Treat as valid syntax.
//	INVALID  the upstream lexer rejected the input ("Parse error on line ..."),
//	         or the parser found a key with no value ("config is invalid")
package main

import (
	"bufio"
	"crypto/sha256"
	"flag"
	"fmt"
	"go/ast"
	"go/parser"
	"go/token"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"

	"github.com/nats-io/nats-server/v2/conf"
)

func verdict(src string) (string, string) {
	_, err := conf.Parse(src)
	if err == nil {
		return "VALID", ""
	}
	msg := err.Error()
	// "Parse error on line" is a lexer error.  "config is invalid" is the
	// parser rejecting a key with no value at end of input; also syntax.
	if strings.HasPrefix(msg, "Parse error on line") || strings.HasPrefix(msg, "config is invalid") {
		return "INVALID", msg
	}
	return "SEMANTIC", msg
}

// corpusCases splits a tree-sitter corpus file into (name, input) pairs.
func corpusCases(path string) ([][2]string, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	var (
		cases [][2]string
		name  string
		input []string
		state int // 0 = seeking header, 1 = in header, 2 = input, 3 = expected tree
	)
	isRule := func(s, ch string) bool {
		t := strings.TrimSpace(s)
		return len(t) >= 3 && strings.Trim(t, ch) == ""
	}
	flush := func() {
		if name != "" {
			cases = append(cases, [2]string{name, strings.Join(input, "\n")})
		}
		name, input = "", nil
	}
	sc := bufio.NewScanner(f)
	sc.Buffer(make([]byte, 1024*1024), 1024*1024)
	for sc.Scan() {
		line := sc.Text()
		switch {
		case isRule(line, "=") && (state == 0 || state == 3):
			flush()
			state = 1
		case isRule(line, "=") && state == 1:
			state = 2
		case state == 1:
			name = strings.TrimSpace(line)
		case state == 2 && isRule(line, "-"):
			state = 3
		case state == 2:
			input = append(input, line)
		}
	}
	flush()
	return cases, sc.Err()
}

// upstreamConfDir finds the conf package source of the pinned nats-server
// module in the Go module cache.
func upstreamConfDir() (string, error) {
	out, err := exec.Command("go", "list", "-m", "-f", "{{.Dir}}", "github.com/nats-io/nats-server/v2").Output()
	if err != nil {
		return "", fmt.Errorf("go list: %w", err)
	}
	return filepath.Join(strings.TrimSpace(string(out)), "conf"), nil
}

// extract writes every string literal passed as the first argument of
// lex(), test(), Parse() or ParseWithChecks() in the upstream conf tests, plus
// package-level string variables passed by name, to outDir.  These are the
// inputs upstream itself uses to pin down lexer and parser behaviour, so they
// are the best regression corpus we can get for free.
func extract(outDir string) error {
	dir, err := upstreamConfDir()
	if err != nil {
		return err
	}
	if err := os.MkdirAll(outDir, 0o755); err != nil {
		return err
	}
	fset := token.NewFileSet()
	n := 0
	for _, name := range []string{"lex_test.go", "parse_test.go"} {
		f, err := parser.ParseFile(fset, filepath.Join(dir, name), nil, 0)
		if err != nil {
			return err
		}
		vars := map[string]string{}
		for _, d := range f.Decls {
			g, ok := d.(*ast.GenDecl)
			if !ok {
				continue
			}
			for _, sp := range g.Specs {
				vs, ok := sp.(*ast.ValueSpec)
				if !ok {
					continue
				}
				for i, id := range vs.Names {
					if i < len(vs.Values) {
						if bl, ok := vs.Values[i].(*ast.BasicLit); ok && bl.Kind == token.STRING {
							if v, err := strconv.Unquote(bl.Value); err == nil {
								vars[id.Name] = v
							}
						}
					}
				}
			}
		}
		seen := map[string]bool{}
		ast.Inspect(f, func(node ast.Node) bool {
			call, ok := node.(*ast.CallExpr)
			if !ok || len(call.Args) == 0 {
				return true
			}
			var fn string
			switch x := call.Fun.(type) {
			case *ast.Ident:
				fn = x.Name
			default:
				return true
			}
			switch fn {
			case "lex", "test", "Parse", "ParseWithChecks":
			default:
				return true
			}
			var src string
			switch a := call.Args[0].(type) {
			case *ast.BasicLit:
				if a.Kind != token.STRING {
					return true
				}
				v, err := strconv.Unquote(a.Value)
				if err != nil {
					return true
				}
				src = v
			case *ast.Ident:
				v, ok := vars[a.Name]
				if !ok {
					return true
				}
				src = v
			default:
				return true
			}
			if seen[src] {
				return true
			}
			seen[src] = true
			// Name by content hash, not line number, so that names (and any
			// entries in known-divergences.txt) survive upstream edits.
			sum := sha256.Sum256([]byte(src))
			out := filepath.Join(outDir, fmt.Sprintf("%s_%x.conf", strings.TrimSuffix(name, ".go"), sum[:4]))
			if err := os.WriteFile(out, []byte(src), 0o644); err == nil {
				n++
			}
			return true
		})
	}
	fmt.Fprintf(os.Stderr, "extracted %d snippets from %s\n", n, dir)
	return nil
}

func main() {
	corpus := flag.String("corpus", "", "directory of tree-sitter corpus *.txt files")
	extractTo := flag.String("extract", "", "write upstream conf test snippets into this directory")
	flag.Parse()
	if *extractTo != "" {
		if err := extract(*extractTo); err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(2)
		}
		return
	}
	if *corpus != "" {
		files, _ := filepath.Glob(filepath.Join(*corpus, "*.txt"))
		for _, fn := range files {
			cases, err := corpusCases(fn)
			if err != nil {
				fmt.Fprintln(os.Stderr, err)
				os.Exit(2)
			}
			for _, c := range cases {
				v, msg := verdict(c[1])
				fmt.Printf("%-8s %s :: %s", v, filepath.Base(fn), c[0])
				if msg != "" {
					fmt.Printf("  [%s]", msg)
				}
				fmt.Println()
			}
		}
		return
	}
	for _, fn := range flag.Args() {
		data, err := os.ReadFile(fn)
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(2)
		}
		v, msg := verdict(string(data))
		fmt.Printf("%-8s %s", v, fn)
		if msg != "" {
			fmt.Printf("  [%s]", msg)
		}
		fmt.Println()
	}
}
