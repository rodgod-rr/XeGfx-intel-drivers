#!/bin/sh
set -eu
cd "$(dirname "$0")"
bin=$(mktemp "${TMPDIR:-/tmp}/xifb-ten.XXXXXX")
trap 'unlink "$bin"' EXIT
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror host/xifb_ten_test.cpp -o "$bin"
"$bin"
