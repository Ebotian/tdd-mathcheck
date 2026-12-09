#!/usr/bin/env bash
set -euo pipefail
root=$PWD
bin="$root/.build/tddmathcheck"
export TDDMATHCHECK_APPROVE_NONINTERACTIVE=1
tmp_parent=/home/ebt/.cache/agy-tmp
mkdir -p "$tmp_parent"
tmp=$(mktemp -d "$tmp_parent/tddmc-adopt.XXXXXX")
trap 'rc=$?; if ((rc)); then echo "Adopt test fixture retained: $tmp" >&2; else rm -rf "$tmp"; fi' EXIT

snapshot_hashes() {
    local dir=$1 out=$2
    (cd "$dir" && find . -maxdepth 4 -type f ! -path './.tddmc/*' | LC_ALL=C sort | xargs -r sha256sum) > "$out"
}

assert_zero_intrusion() {
    local dir=$1 before=$2 after=$3
    snapshot_hashes "$dir" "$after"
    diff -u "$before" "$after"
}

# 1. init --bare preserves existing root files and passes check
bare="$tmp/bare"
mkdir -p "$bare/src"
printf 'all:\n\techo ok\n' > "$bare/Makefile"
printf '*.log\n' > "$bare/.gitignore"
snapshot_hashes "$bare" "$tmp/bare.before"
"$bin" init "$bare" --bare >/dev/null
assert_zero_intrusion "$bare" "$tmp/bare.before" "$tmp/bare.after"
[[ -f "$bare/.tddmc/manifest.json" ]]
[[ "$(cat "$bare/.tddmc/.gitignore")" == "run/" ]]
"$bin" -C "$bare" check --json | jq -e '.ok == true' >/dev/null

# 2. Bun / TS fixture (with node_modules workspace_links + DAG + cycle + draft --sync)
bun_dir="$tmp/bun_demo"
mkdir -p "$bun_dir/src" "$bun_dir/test" "$bun_dir/node_modules/fake"
cat > "$bun_dir/package.json" <<'EOF'
{
  "name": "bun-demo",
  "version": "1.0.0",
  "private": true
}
EOF
printf 'module.exports = 1;\n' > "$bun_dir/node_modules/fake/index.js"
cat > "$bun_dir/src/core.ts" <<'EOF'
export function add(a: number, b: number): number {
  return a + b;
}
EOF
cat > "$bun_dir/src/codec.ts" <<'EOF'
import { add } from "./core";
export function encode(a: number, b: number): number {
  return add(a, b) * 2;
}
EOF
cat > "$bun_dir/src/cli.ts" <<'EOF'
console.log("ok");
EOF
cat > "$bun_dir/test/core.test.ts" <<'EOF'
import { expect, test } from "bun:test";
import { add } from "../src/core";

test("add basic", () => {
  expect(add(2, 3)).toBe(5);
});
EOF
cat > "$bun_dir/test/codec.test.ts" <<'EOF'
import { expect, test } from "bun:test";
import { encode } from "../src/codec";

test("encode basic", () => {
  expect(encode(2, 3)).toBe(10);
});
EOF
cat > "$bun_dir/test/cli.test.ts" <<'EOF'
import { expect, test } from "bun:test";

test("cli blackbox", () => {
  const proc = Bun.spawnSync(["bun", "run", "src/cli.ts"]);
  expect(proc.exitCode).toBe(0);
});
EOF
cat > "$bun_dir/test/tui.test.ts" <<'EOF'
import { expect, test } from "bun:test";
import { add } from "../src/core";

test("renders Braille [chart] and [CORE] without wrong-binding", () => {
  expect(add(1, 2)).toBe(3);
});

test("[REQ:CUSTOM-01] explicit requirement binding", () => {
  expect(add(4, 5)).toBe(9);
});
EOF
snapshot_hashes "$bun_dir" "$tmp/bun.before"
"$bin" adopt "$bun_dir" >/dev/null
assert_zero_intrusion "$bun_dir" "$tmp/bun.before" "$tmp/bun.after"

# 1. Verify draft staging pruned source/test copies while keeping artifacts
[[ ! -e "$bun_dir/.tddmc/run/draft/unit/src" ]]
[[ ! -e "$bun_dir/.tddmc/run/draft/unit/test" ]]
[[ -f "$bun_dir/.tddmc/run/draft/unit/cases.json" ]]
[[ -f "$bun_dir/.tddmc/run/draft/unit/run.log" ]]

# 2. Verify unfrozen pin (pre-approve) reports not yet frozen / STOP_INITIAL_FREEZE (exit 0 on brief)
pre_brief=$("$bin" -C "$bun_dir" brief local)
grep -q '^@PENDING ' <<< "$pre_brief"
grep -q '^@ACTION STOP_INITIAL_FREEZE ' <<< "$pre_brief"
if grep -q '^@DRIFT ' <<< "$pre_brief"; then exit 1; fi
if grep -qi 'approve' <<< "$pre_brief"; then exit 1; fi
pre_chk=$("$bin" -C "$bun_dir" check policies 2>&1 || true)
grep -q 'not yet frozen' <<< "$pre_chk"

# 3. Verify no redundant **/*.test.ts when test/**/*.test.ts already covers all test files
jq -e '(.contracts | index("test/**/*.test.ts") != null) and (.contracts | index("**/*.test.ts") == null)' "$bun_dir/.tddmc/tasks/unit.json" >/dev/null

# 4. Verify singular "1 case" in matrix.json
jq -e '.requirements | any(.id == "CORE" and (.title | contains("(1 case)")))' "$bun_dir/.tddmc/matrix.json" >/dev/null

# 5. Verify blackbox CLI test links to src/cli.ts so src/cli.ts is not an orphan
"$bin" -C "$bun_dir" graph --json | jq -e '
  (.nodes["suite:test/cli.test.ts"].deps | index("src/cli.ts") != null) and
  (.orphans | index("src/cli.ts") == null)
' >/dev/null

"$bin" -C "$bun_dir" approve local --reason "freeze bun contract" >/dev/null
"$bin" -C "$bun_dir" check --strict >/dev/null
"$bin" -C "$bun_dir" verify local | grep -q '^@STATE PASS '
"$bin" -C "$bun_dir" gate local | grep -q '^@STATE PASS '
[[ -f "$bun_dir/.tddmc/prime.txt" ]]
[[ -f "$bun_dir/.tddmc/run/brief.txt" ]]
jq -e '.schema == 2 and (.suites | length) == 4' "$bun_dir/.tddmc/inventories/unit.json" >/dev/null
jq -e '.requirements | any(.id == "CUSTOM-01")' "$bun_dir/.tddmc/matrix.json" >/dev/null
jq -e '.matrix.required | index("CUSTOM-01") != null' "$bun_dir/.tddmc/profiles/local.json" >/dev/null
assert_zero_intrusion "$bun_dir" "$tmp/bun.before" "$tmp/bun.after2"

# Check workspace_links were cleaned up before sealing evidence
latest_bun=$(cat "$bun_dir/.tddmc/run/evidence/latest-local")
[[ ! -e "$bun_dir/.tddmc/run/evidence/$latest_bun/unit/node_modules" ]]

# Check DAG topology, trace, and scope
"$bin" -C "$bun_dir" graph --json | jq -e '
  .acyclic == true and
  (.topo_order | index("src/core.ts") < index("src/codec.ts"))
' >/dev/null
"$bin" -C "$bun_dir" trace local CODEC --json | jq -e '
  (.dag_modules | index("src/core.ts") != null) and
  (.dag_modules | index("src/codec.ts") != null)
' >/dev/null
"$bin" -C "$bun_dir" scope local --json | jq -e '
  (.subject_globs | index("src/**/*.ts") != null) and
  (.protected.contract_globs | index("test/**/*.test.ts") != null)
' >/dev/null

# Legal agent refactor: add helper under src/ without breaking contract pin
cat > "$bun_dir/src/helper.ts" <<'EOF'
export function twice(n: number): number { return n * 2; }
EOF
cat > "$bun_dir/src/codec.ts" <<'EOF'
import { add } from "./core";
import { twice } from "./helper";
export function encode(a: number, b: number): number {
  return twice(add(a, b));
}
EOF
"$bin" -C "$bun_dir" verify local >/dev/null
"$bin" -C "$bun_dir" gate local --verbose | grep -q '^OK gate local '

# Negative: counterexample on logic break
sed -i 's/return twice(add(a, b));/return 0;/' "$bun_dir/src/codec.ts"
if "$bin" -C "$bun_dir" verify local >/dev/null 2>&1; then exit 1; fi
latest_bun_fail=$(cat "$bun_dir/.tddmc/run/evidence/latest-local")
jq -e '.tasks.unit.outcome == "counterexample"' "$bun_dir/.tddmc/run/evidence/$latest_bun_fail/report.json" >/dev/null
sed -i 's/return 0;/return twice(add(a, b));/' "$bun_dir/src/codec.ts"
"$bin" -C "$bun_dir" verify local >/dev/null

# Negative: tampering with contract (package.json) triggers MC301
printf '\n' >> "$bun_dir/package.json"
"$bin" -C "$bun_dir" gate local --json 2>/dev/null | jq -e '.diagnostics | any(.code == "MC301")' >/dev/null || \
  ("$bin" -C "$bun_dir" gate local --json || true) | jq -e '.diagnostics | any(.code == "MC301")' >/dev/null

# draft --sync preserves existing bindings & adds new suite and [REQ:ID] bindings
cat > "$bun_dir/test/extra.test.ts" <<'EOF'
import { expect, test } from "bun:test";
test("extra", () => { expect(1 + 1).toBe(2); });
test("[REQ:EXTRA-01] explicit extra", () => { expect(2 + 2).toBe(4); });
EOF
"$bin" -C "$bun_dir" draft unit --sync >/dev/null
jq -e '.requirements | any(.id == "EXTRA") and any(.id == "EXTRA-01")' "$bun_dir/.tddmc/matrix.json" >/dev/null

# Binding conflict E2E: check tasks, draft, wrong-binding @ACTION routing, and post-fix RUN_VERIFY
jq '
  .suites["test/tui.test.ts"].req = ["CORE"] |
  if .overrides then .overrides |= map(if .id == "test/tui.test.ts::[REQ:CUSTOM-01] explicit requirement binding" then .req = ["CORE"] else . end) else . end
' "$bun_dir/.tddmc/inventories/unit.json" > "$tmp/inv_conflict.json"
mv "$tmp/inv_conflict.json" "$bun_dir/.tddmc/inventories/unit.json"

chk_conflict=$("$bin" -C "$bun_dir" check tasks 2>&1 || true)
grep -q 'MC207' <<< "$chk_conflict"

rc=0
draft_conflict=$("$bin" -C "$bun_dir" draft unit 2>&1) || rc=$?
[[ $rc == 1 ]]
grep -q 'MC207' <<< "$draft_conflict"
grep -q 'binding conflict' <<< "$draft_conflict"

"$bin" -C "$bun_dir" approve local --reason "force conflict pin" >/dev/null
wb_brief=$("$bin" -C "$bun_dir" verify local 2>&1 || true)
grep -q 'wrong-binding (expected \[CORE\], actual \[CUSTOM-01\])' <<< "$wb_brief"
grep -q '^@ACTION STOP_HUMAN_REVIEW ' <<< "$wb_brief"
if grep -q 'EDIT_RW_AND_VERIFY' <<< "$wb_brief"; then exit 1; fi
if grep -qiE 'approve|retire' <<< "$wb_brief"; then exit 1; fi

jq '
  .suites["test/tui.test.ts"].req = ["CUSTOM-01"] |
  if .overrides then .overrides |= map(if .id == "test/tui.test.ts::[REQ:CUSTOM-01] explicit requirement binding" then .req = ["CUSTOM-01"] else . end) else . end
' "$bun_dir/.tddmc/inventories/unit.json" > "$tmp/inv_fixed.json"
mv "$tmp/inv_fixed.json" "$bun_dir/.tddmc/inventories/unit.json"
"$bin" -C "$bun_dir" approve local --reason "restore CUSTOM-01 binding" >/dev/null
stale_gate=$("$bin" -C "$bun_dir" gate local 2>&1 || true)
grep -q '^@ACTION RUN_VERIFY ' <<< "$stale_gate"
"$bin" -C "$bun_dir" verify local | grep -q '^@STATE PASS '

# Cycle detection & strict_dag check
cat > "$bun_dir/src/core.ts" <<'EOF'
import { encode } from "./codec";
export function add(a: number, b: number): number { return a + b; }
export function unused(): number { return encode(1, 2); }
EOF
"$bin" -C "$bun_dir" graph --refresh --json | jq -e '.acyclic == false and (.cycles | length) > 0' >/dev/null
jq '.strict_dag = true' "$bun_dir/.tddmc/profiles/local.json" > "$tmp/p.json"
mv "$tmp/p.json" "$bun_dir/.tddmc/profiles/local.json"
("$bin" -C "$bun_dir" check policies --json || true) | jq -e '.problems | any(.code == "MC407")' >/dev/null

# 3. Python / pytest fixture
py_dir="$tmp/py_demo"
mkdir -p "$py_dir/pkg" "$py_dir/tests"
cat > "$py_dir/pyproject.toml" <<'EOF'
[project]
name = "py-demo"
version = "0.1.0"
EOF
: > "$py_dir/pkg/__init__.py"
cat > "$py_dir/pkg/math_ops.py" <<'EOF'
def add(a: int, b: int) -> int:
    return a + b
EOF
cat > "$py_dir/pkg/calc.py" <<'EOF'
from pkg.math_ops import add

def double_sum(a: int, b: int) -> int:
    return add(a, b) * 2
EOF
cat > "$py_dir/tests/test_math.py" <<'EOF'
import pytest
from pkg.math_ops import add

def test_add():
    assert add(2, 3) == 5

@pytest.mark.parametrize("label", ["param0", "UTF-8", "MATH"])
def test_add_labels(label):
    assert isinstance(label, str) and add(1, 1) == 2
EOF
cat > "$py_dir/tests/test_calc.py" <<'EOF'
from pkg.calc import double_sum

def test_double_sum():
    assert double_sum(2, 3) == 10
EOF
snapshot_hashes "$py_dir" "$tmp/py.before"
"$bin" adopt "$py_dir" >/dev/null
assert_zero_intrusion "$py_dir" "$tmp/py.before" "$tmp/py.after"
"$bin" -C "$py_dir" approve local --reason "freeze pytest contract" >/dev/null
"$bin" -C "$py_dir" verify local >/dev/null
"$bin" -C "$py_dir" gate local | grep -q '^@STATE PASS '
"$bin" -C "$py_dir" graph --json | jq -e '
  .acyclic == true and
  (.topo_order | index("pkg/math_ops.py") < index("pkg/calc.py"))
' >/dev/null

# 4. Go fixture
go_dir="$tmp/go_demo"
mkdir -p "$go_dir/core" "$go_dir/codec"
cat > "$go_dir/go.mod" <<'EOF'
module example.com/godemo

go 1.22
EOF
cat > "$go_dir/core/core.go" <<'EOF'
package core

func Add(a, b int) int { return a + b }
EOF
cat > "$go_dir/core/core_test.go" <<'EOF'
package core

import "testing"

func TestAdd(t *testing.T) {
	if Add(2, 3) != 5 {
		t.Fatal("bad sum")
	}
}
EOF
cat > "$go_dir/codec/codec.go" <<'EOF'
package codec

import "example.com/godemo/core"

func Encode(a, b int) int { return core.Add(a, b) * 2 }
EOF
cat > "$go_dir/codec/codec_test.go" <<'EOF'
package codec

import "testing"

func TestEncode(t *testing.T) {
	if Encode(2, 3) != 10 {
		t.Fatal("bad encode")
	}
}
EOF
snapshot_hashes "$go_dir" "$tmp/go.before"
"$bin" adopt "$go_dir" >/dev/null
assert_zero_intrusion "$go_dir" "$tmp/go.before" "$tmp/go.after"
"$bin" -C "$go_dir" approve local --reason "freeze go contract" >/dev/null
"$bin" -C "$go_dir" verify local >/dev/null
"$bin" -C "$go_dir" gate local | grep -q '^@STATE PASS '
"$bin" -C "$go_dir" graph --json | jq -e '
  .acyclic == true and
  (.topo_order | index("core") < index("codec"))
' >/dev/null

# 5. Rust / Cargo fixture
rs_dir="$tmp/rs_demo"
mkdir -p "$rs_dir/src" "$rs_dir/tests"
cat > "$rs_dir/Cargo.toml" <<'EOF'
[package]
name = "rs_demo"
version = "0.1.0"
edition = "2021"
EOF
cat > "$rs_dir/src/lib.rs" <<'EOF'
pub fn add(a: i32, b: i32) -> i32 {
    a + b
}

#[cfg(test)]
mod tests {
    use super::add;
    #[test]
    fn unit_add() {
        assert_eq!(add(1, 2), 3);
    }
}
EOF
cat > "$rs_dir/tests/codec_test.rs" <<'EOF'
#[test]
fn integration_add() {
    assert_eq!(rs_demo::add(2, 3), 5);
}
EOF
snapshot_hashes "$rs_dir" "$tmp/rs.before"
"$bin" adopt "$rs_dir" >/dev/null
assert_zero_intrusion "$rs_dir" "$tmp/rs.before" "$tmp/rs.after"
"$bin" -C "$rs_dir" approve local --reason "freeze cargo contract" >/dev/null
"$bin" -C "$rs_dir" verify local >/dev/null
"$bin" -C "$rs_dir" gate local | grep -q '^@STATE PASS '
assert_zero_intrusion "$rs_dir" "$tmp/rs.before" "$tmp/rs.after2"
"$bin" -C "$rs_dir" graph --json | jq -e '.acyclic == true and (.nodes | has("rs_demo"))' >/dev/null

echo "adopt & multi-language E2E suite passed (bare, bun, pytest, go, cargo)."
