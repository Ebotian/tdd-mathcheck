#!/usr/bin/env bash
set -euo pipefail
root=$PWD
bin="$root/.build/tddmathcheck"
export TDDMATHCHECK_APPROVE_NONINTERACTIVE=1
tmp_parent=/home/ebt/.cache/agy-tmp
mkdir -p "$tmp_parent"
tmp=$(mktemp -d "$tmp_parent/tddmc-ctx.XXXXXX")
trap 'rc=$?; if ((rc)); then echo "Context-opt fixture retained: $tmp" >&2; else rm -rf "$tmp"; fi' EXIT

proj="$tmp/scale_demo"
mkdir -p "$proj/src/mod0" "$proj/src/mod1" "$proj/src/mod2" "$proj/src/mod3" "$proj/test"
cat > "$proj/package.json" <<'EOF'
{
  "name": "scale-demo",
  "version": "1.0.0",
  "private": true
}
EOF

# Build 31 source files with layered DAG: core -> parser -> codec -> router -> api
cat > "$proj/src/core.ts" <<'EOF'
export function coreVal(n: number): number { return n + 1; }
EOF
cat > "$proj/src/parser.ts" <<'EOF'
import { coreVal } from "./core";
export function parseVal(n: number): number { return coreVal(n) * 2; }
EOF
cat > "$proj/src/codec.ts" <<'EOF'
import { coreVal } from "./core";
import { parseVal } from "./parser";
export function encodeVal(n: number): number { return parseVal(n) + coreVal(n); }
EOF
cat > "$proj/src/router.ts" <<'EOF'
import { encodeVal } from "./codec";
export function routeVal(n: number): number { return encodeVal(n) + 10; }
EOF
cat > "$proj/src/api.ts" <<'EOF'
import { coreVal } from "./core";
import { routeVal } from "./router";
export function handleVal(n: number): number { return routeVal(n) + coreVal(0); }
EOF

for i in $(seq 1 26); do
    dir="mod$((i % 4))"
    cat > "$proj/src/$dir/util_$i.ts" <<EOF
export function util_$i(x: number): number { return x + $i; }
EOF
done

# 80 test cases across 5 suites (core, parser, codec, router, api)
make_suite() {
    local name=$1 file=$2 fn=$3 imp=$4 count=$5 expect_zero=$6
    {
        echo 'import { expect, test } from "bun:test";'
        echo "import { $fn } from \"$imp\";"
        for k in $(seq 1 "$count"); do
            if (( k == 1 )); then
                echo "test(\"$name case $k\", () => { expect($fn(1)).toBe($expect_zero); });"
            else
                echo "test(\"$name case $k\", () => { expect(typeof $fn($k)).toBe(\"number\"); });"
            fi
        done
    } > "$proj/test/$file.test.ts"
}

make_suite "core"   "core"   "coreVal"   "../src/core"   16 2
make_suite "parser" "parser" "parseVal"  "../src/parser" 16 4
make_suite "codec"  "codec"  "encodeVal" "../src/codec"  16 6
make_suite "router" "router" "routeVal"  "../src/router" 16 16
make_suite "api"    "api"    "handleVal" "../src/api"    16 17

# 1. Verify prime card budget and zero-governance-leak
prime_out=$("$bin" prime)
prime_bytes=${#prime_out}
(( prime_bytes < 850 ))
if grep -qiE 'approve|retire|enroll' <<< "$prime_out"; then
    echo "prime leaked forbidden governance verb" >&2
    exit 1
fi

# 2. Adopt + approve + verify
"$bin" adopt "$proj" >/dev/null
"$bin" -C "$proj" approve local --reason "freeze 31-file 80-case baseline" >/dev/null
pass_brief=$("$bin" -C "$proj" verify local)
grep -q '^@STATE PASS ' <<< "$pass_brief"
grep -q 'cases=80/80' <<< "$pass_brief"
grep -q '^@ACTION DONE ' <<< "$pass_brief"

# 3. Verify schema-2 inventory achieves >60% size reduction vs flat schema-1 equivalent (both pretty-printed)
inv_bytes=$(wc -c < "$proj/.tddmc/inventories/unit.json")
flat_bytes=$(jq '[.suites | to_entries[] | .key as $s | .value.req as $r | .value.cases[] | {id:($s+"::"+.),requirements:$r}] | {scope:"unit",cases:.}' "$proj/.tddmc/inventories/unit.json" | wc -c)
if (( inv_bytes * 100 >= flat_bytes * 40 )); then
    echo "Expected >60% compact inventory reduction: compact=$inv_bytes flat=$flat_bytes" >&2
    exit 1
fi

# 4. Break bottom-layer src/core.ts -> cascading failure across core, parser, codec, router, api
sed -i 's/return n + 1;/return -999;/' "$proj/src/core.ts"
fail_brief=$("$bin" -C "$proj" verify local 2>&1 || true)
latest_run=$(cat "$proj/.tddmc/run/evidence/latest-local")
report_bytes=$(wc -c < "$proj/.tddmc/run/evidence/$latest_run/report.json")
brief_bytes=${#fail_brief}

grep -q '^@STATE BLOCKED ' <<< "$fail_brief"
grep -q '^@FAIL  1\. req=CORE ' <<< "$fail_brief"
grep -q '^@CASCADE ' <<< "$fail_brief"
grep -q '^@ACTION EDIT_RW_AND_VERIFY ' <<< "$fail_brief"
if grep -qiE 'approve|retire' <<< "$fail_brief"; then
    echo "brief leaked forbidden governance verb" >&2
    exit 1
fi

# Assert >10x reduction vs full report.json and single-screen <= 1200 bytes
if (( brief_bytes > 1200 || brief_bytes * 10 >= report_bytes )); then
    echo "Expected compact brief <=1200 bytes and >10x smaller than report: brief=$brief_bytes report=$report_bytes" >&2
    exit 1
fi

# 5. Tamper with contract (package.json) -> STOP_HUMAN_REVIEW without approve
printf '\n' >> "$proj/package.json"
drift_brief=$("$bin" -C "$proj" gate local 2>&1 || true)
grep -q '^@ACTION STOP_HUMAN_REVIEW ' <<< "$drift_brief"
if grep -qi 'approve' <<< "$drift_brief"; then
    echo "drift brief leaked approve" >&2
    exit 1
fi

echo "context-opt benchmark passed (inv: ${inv_bytes}B vs ${flat_bytes}B flat; brief: ${brief_bytes}B vs ${report_bytes}B report)."
