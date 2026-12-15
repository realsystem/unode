#!/bin/sh
# Build and run the host test of the watchdog state machine. Needs only g++ (no ESPHome, no hardware).
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=${TMPDIR:-/tmp}/unode-wdog-test
g++ -std=c++17 -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I"$here/../../esphome/components/unode_wdog" "$here/test_core.cpp" -o "$out"
"$out"
