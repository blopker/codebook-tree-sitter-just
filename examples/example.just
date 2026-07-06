# A tour of justfile syntax, used by CI to smoke-test the queries.
set shell := ["bash", "-uc"]
set dotenv-load

export FOO := "bar" + `date`
eager NOW := `date +%s`
unexport HOME_ALT

alias b := build
alias sub := util::nested::task

import? 'other.just'
mod util 'lib/util.just'

arch_label := if arch() == "x86_64" { "intel" } else if os() != 'macos' { "other" } else { "arm" }
checked := assert(env("CI", "") =~ 'true|1', "not ci")
greeting := f"hello {{ arch_label }}!"
paths := / "etc" / "fstab"
flags := [
  '--verbose',
  '--color=auto',
]

[private, group('ci')]
[doc: 'builds the project']
build target="all" $verbose="no" *flags: deps && (post target)
    @echo "building {{target}} with {{ flags }}"
    -rm -rf out
    echo 'literal {{{{braces}} are fine'

test: build
    cargo test

deps:
    #!/usr/bin/env bash
    set -euo pipefail
    echo hi

post target:
    echo done with {{ target }}
