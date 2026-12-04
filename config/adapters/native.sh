#!/usr/bin/env bash
set -eu
g++ --version
g++ -std=c++23 -Wall -Wextra -Werror -pedantic-errors "$(jq -er '.params.entry' task.json)" -o check
if ./check > vectors.log; then echo tested > verdict; else echo counterexample > verdict; fi
