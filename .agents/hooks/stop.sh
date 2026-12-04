#!/usr/bin/env bash
mkdir -p .build
exec 9>.build/stop-hook.lock
flock 9
if make verify PROFILE=local; then
    rm -f .build/stop-failures
    exit 0
fi
count=0
[[ ! -f .build/stop-failures ]] || read -r count < .build/stop-failures
printf '%s\n' "$((count+1))" > .build/stop-failures
if (( count+1 >= 3 )); then
    echo "Three failed attempts. Inspect the evidence report before continuing." >&2
    exit 0
fi
exit 2
