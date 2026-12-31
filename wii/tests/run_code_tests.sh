#!/bin/bash
# Builds and runs test_code.cpp on this computer, checking memory use too.
set -euo pipefail
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
g++ -std=gnu++20 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover \
	-o "$out/test" test_code.cpp ../source/text.cpp ../source/resample.cpp
"$out/test"
