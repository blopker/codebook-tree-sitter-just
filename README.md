# tree-sitter-just

A [tree-sitter](https://tree-sitter.github.io) grammar for
[just](https://github.com/casey/just) justfiles.

Written against just's actual lexer and parser (`src/lexer.rs`,
`src/parser.rs` at master), not just the published `GRAMMAR.md`, which is
descriptive and lags the implementation.

## Coverage

Everything just at master parses, including the parts other grammars miss:

- Full expression grammar: `||`, `&&`, `==`, `!=`, `=~`, `!~`, `+`, `++`,
  `/`, `!`, leading `/`, `if` / `else if` / `else`, `assert(...)`, lists,
  function calls, parenthesized groups.
- All eight string forms: raw / cooked × single / triple-quoted, each with
  the `x` shell-expansion prefix, plus multi-line contents in every form.
- Format strings, `f"hello {{name}}"`, in all four quote styles, with real
  `interpolation` nodes inside (nestable).
- Contextual keywords, matching just's lookahead parser: `alias`, `set`,
  `if`, `export`, ... are all valid recipe, variable, and parameter names.
- `import? '...'`, `mod? name 'path'`, `unexport NAME`, `eager NAME := ...`,
  `export NAME := ...`, user-defined functions `name(a, b) := ...`,
  namepaths (`sub::module::recipe`) in aliases and dependencies, mapped
  dependencies `*(dep *args)`, and attribute arguments including
  `key=value` forms.
- Newline behavior faithful to just's lexer: newlines are plain whitespace
  inside `()`, `[]`, `{}`, and `{{ }}` (multi-line lists, multi-line
  interpolations), and `\`-continuations work everywhere else.
- Recipe bodies: indentation-based, with `@`/`-`/`@-`/`-@` line prefixes,
  the `{{{{` literal-brace escape, blank lines inside bodies (a blank line
  between header and body is an error, exactly as in just), shebang lines
  with a `(language)` node for injections, and bodies that end at EOF
  without a newline.

Because settings and attributes are parsed generically (any identifier,
values as expressions), new settings and attributes added to just do not
break the grammar; they are semantic concerns, not parse errors.

## Design notes

- The external scanner (`src/scanner.c`) owns indentation, recipe text,
  format-string content, and the delimiter tokens `( ) [ ] { } {{ }}`. It
  tracks open-delimiter depth so newlines are only insignificant where
  just's lexer says so — a broken recipe header does not swallow the rest
  of the file, and errors stay contained to the line or block that caused
  them.
- Strings expose `string_content` and `escape_sequence` children, and
  backticks expose `command_content`, so spell-checkers and injections can
  target exactly the text they care about.
- `_expression` is a supertype; see `src/node-types.json`.

## Development

```sh
tree-sitter generate
tree-sitter build
tree-sitter test
tree-sitter parse examples/example.just
```

`make help` lists the dev targets (`make check` runs everything CI runs).

## Release

One-time setup: add a `CARGO_REGISTRY_TOKEN` secret to the GitHub repo
(a crates.io API token with publish scope).

From a clean, up-to-date `main`:

```sh
make release VERSION=x.y.z   # runs checks, syncs the version across all
                             # manifests, commits, and tags vx.y.z
git push origin main --tags  # the tag triggers the Release workflow,
                             # which re-runs tests and publishes
                             # codebook-tree-sitter-just to crates.io
```
