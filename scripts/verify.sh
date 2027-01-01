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
rustfmt --edition 2024 --check native/bridge.rs
rustc --edition 2024 --test -D warnings native/bridge.rs -o target/test-native-bridge
target/test-native-bridge
for file in tests/native/*.lua; do luac -p "$file"; done
python3 -B scripts/test_native_trial.py
cargo build --locked --bin omwse
python3 -B scripts/test_launcher.py target/debug/omwse
c++ -std=c++20 -Wall -Wextra -Werror tests/field.cpp -o target/test-field
target/test-field
c++ -std=c++20 -Wall -Wextra -Werror tests/transcript.cpp -o target/test-transcript
target/test-transcript
c++ -std=c++20 -Wall -Wextra -Werror tests/ink.cpp -o target/test-ink
target/test-ink
python3 -B scripts/test_style_integration.py
c++ -std=c++20 -Wall -Wextra -Werror tests/scroll.cpp -o target/test-scroll
target/test-scroll
