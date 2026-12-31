#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
cargo fmt --check
cargo test --locked
cargo clippy --locked --all-targets -- -D warnings
lua tests/lua_api.lua
# One compiler invocation per file, including paths containing whitespace.
find openmw -type f -name '*.lua' -exec sh -ec 'for file do luac -p "$file"; done' sh {} +
python3 -B scripts/test_check_openmw.py
python3 -B scripts/check_docs.py
