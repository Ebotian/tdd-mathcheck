#!/usr/bin/env bash
set -euo pipefail

targets=()
if (($# > 0)); then
    targets=("$@")
else
    for path in src config tests tools template examples App.typ AGENTS.md README.md; do
        [[ -e "$path" ]] && targets+=("$path")
    done
fi

((${#targets[@]} > 0)) || exit 0

failed=0
check_rule() {
    local rule=$1 flags=$2 pattern=$3
    local matches
    matches=$(grep "$flags" --exclude=check_prose.sh -- "$pattern" "${targets[@]}" || true)
    if [[ -n "$matches" ]]; then
        while IFS= read -r line; do
            local loc=${line%%:*}
            local rest=${line#*:}
            local lineno=${rest%%:*}
            local text=${rest#*:}
            printf '%s:%s: error[prose]: %s: %s\n' "$loc" "$lineno" "$rule" "${text#"${text%%[![:space:]]*}"}" >&2
        done <<< "$matches"
        failed=1
    fi
}

check_rule "an-before-consonant" "-rnHP" \
    '(?<![\x24A-Za-z0-9_./-])\b[Aa]n[ \t]+(?!(?:hour|honest|honor|honour|heir|herb|homage|[AEFHILMNORSX][A-Z0-9_-]*\b))[bcdfghjklmnpqrstvwxyz][a-z]+'

check_rule "a-before-vowel" "-rnHP" \
    '(?<![\x24A-Za-z0-9_./-])\b[Aa][ \t]+(?!(?:uni[a-z]*|use[a-z]*|usag[a-z]*|util[a-z]*|utf[a-z0-9_-]*|one[a-z]*|once\b|eu[a-z]+|uri\b|url\b|uuid\b|and\b|or\b|is\b|in\b|of\b|on\b|at\b|as\b|if\b|are\b))[aeiou][a-z]+'

check_rule "repeated-word" "-rniHP" \
    '(?<![\x24A-Za-z0-9_./-])\b(the|a|an|is|are|to|of|in|on|for|with|and|or|that|this|from|by)[ \t]+\1\b'

exit "$failed"
