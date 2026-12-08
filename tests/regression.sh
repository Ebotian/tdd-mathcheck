#!/usr/bin/env bash
set -euo pipefail
root=$PWD
tmp=$(mktemp -d)
trap 'rc=$?; if ((rc)); then echo "Regression fixture retained: $tmp" >&2; else rm -rf "$tmp"; fi' EXIT
cp -r "$root"/{config,examples,src} "$tmp"
mkdir "$tmp/.build"
cp "$root/.build/tddmathcheck" "$tmp/.build/"
cd "$tmp"
printf "%s\n" "isolated regression fixture, fixed test environment" > toolchain.lock
export TDDMATHCHECK_TOOLCHAIN_LOCK="$PWD/toolchain.lock"
bin=.build/tddmathcheck
runs=.build/evidence
must_block() {
    if "$@" >/dev/null 2>&1; then echo "unexpected success: $*" >&2; exit 1; fi
}
expect_rc() {
    local want=$1
    shift
    local rc=0
    "$@" >/dev/null 2>&1 || rc=$?
    if [[ "$rc" != "$want" ]]; then
        echo "expected exit $want, got $rc: $*" >&2
        exit 1
    fi
}
run_dir() { printf '%s/%s' "$runs" "$(cat "$runs/latest-$1")"; }
outcome() { jq -er --arg key "$2" '.tasks[$key].outcome' "$(run_dir "$1")/report.json"; }
expect_outcome() {
    local profile=$1 key=$2 expected=$3 actual
    actual=$(outcome "$profile" "$key")
    if [[ "$actual" != "$expected" ]]; then
        local log
        log="$PWD/$(run_dir "$profile")/$key/run.log"
        printf 'Expected %s, observed %s for %s. Log: %s\n' "$expected" "$actual" "$key" "$log" >&2
        [[ ! -f "$log" ]] || tail -n 12 "$log" >&2
        return 1
    fi
}
# Only the disposable fixtures update their own approved policy.
fixture_policy() {
    local key=$1 kind=$2
    pin=$("$bin" pins --json | jq -er --arg key "$key" '.[$key]')
    jq -n --arg id "$key" --arg pin "$pin" --arg kind "$kind" \
       '{schema:1,requires:{($id):{pin:$pin,kind:$kind}}}' > config/profiles/fixture.json
}

verify_out=$("$bin" verify local)
if grep -q '"tested"' <<< "$verify_out"; then exit 1; fi
if grep -q '"\.build/' <<< "$verify_out"; then exit 1; fi
grep -q '^report: \.build/evidence/' <<< "$verify_out"
jq -e '.gate=="passed"' .build/merged.json >/dev/null
[[ ! -w "$(run_dir local)/report.json" ]]
[[ ! -w "$(run_dir local)/codec.wire.vectors/vectors.log" ]]

"$bin" gate local | grep -q '^OK gate local run='
"$bin" pins | grep -qE '^codec\.wire\.vectors  [0-9a-f]{64}$'
"$bin" trace local | grep -q '^rows$'
"$bin" trace local --json | jq -e '.rows["HELLO-01"]=="supported"' >/dev/null

"$bin" refresh local >/dev/null
jq -e '.tasks["codec.wire.vectors"].source=="reused"' "$(run_dir local)/report.json" >/dev/null
origin=$(jq -r '.tasks["codec.wire.vectors"].origin' "$(run_dir local)/report.json")
rm -f "$runs/$origin/codec.wire.vectors/vectors.log"
expect_rc 1 "$bin" gate local
gate_json=$("$bin" gate local --json || true)
jq -e '.gate=="blocked" and (.tasks["codec.wire.vectors"]|any(contains("vectors.log"))) and (.diagnostics|any(.code=="MC404"))' <<< "$gate_json" >/dev/null
"$bin" refresh local >/dev/null
jq -e '.tasks["codec.wire.vectors"].source=="executed"' "$(run_dir local)/report.json" >/dev/null

sed -i 's/out.payload = bytes\[1\];/out.payload = 0;/' examples/codec/codec.hpp
rc=0
subj_gate=$("$bin" gate local 2>&1) || rc=$?
[[ $rc == 1 ]]
expected_subj_block=$'config/profiles/local.json: error[MC404]: codec.wire.vectors: subject changed: examples/codec/codec.hpp\n  fix[MC404]: tddmathcheck verify local\n  repro[MC404]: tddmathcheck gate local'
[[ "$subj_gate" == *"$expected_subj_block"* ]]
gate_json=$("$bin" gate local --json || true)
jq -e '
  .gate=="blocked" and
  (.tasks["codec.wire.vectors"]|any(contains("examples/codec/codec.hpp"))) and
  (.diagnostics|any(.code=="MC404" and .fix=="tddmathcheck verify local" and .repro=="tddmathcheck gate local"))
' <<< "$gate_json" >/dev/null
must_block "$bin" refresh local
expect_outcome local codec.wire.vectors counterexample
cp "$root/examples/codec/codec.hpp" examples/codec/
"$bin" refresh local >/dev/null

# Verify tampered contract detection (MC301, no approve hint) and hardened approve.
printf '\n# tampered\n' >> src/hello/hello.test.sh
"$bin" scope local --json | jq -e '
  (.protected.adapters | index("config/adapters/cases.sh") != null) and
  (.protected.adapters | index("config/adapters/cases.probe") != null) and
  (.protected.contracts | index("src/hello/hello.test.sh") != null) and
  (.protected.policy | index("config/approvals.jsonl") != null) and
  (.subjects | index("src/hello/hello.sh") != null)
' >/dev/null
"$bin" scope | grep -q '^protected\.policy$'
rc=0
chk_out=$("$bin" check 2>&1) || rc=$?
[[ $rc == 1 ]]
grep -Fq "error[MC301]: contract pin mismatch 'hello.behavior'" <<< "$chk_out"
grep -Fq "note[MC301]: modified contract 'src/hello/hello.test.sh'" <<< "$chk_out"
grep -Fq 'repro[MC301]: tddmathcheck check policies' <<< "$chk_out"
if grep -qi 'approve' <<< "$chk_out"; then exit 1; fi
rc=0
gate_out=$("$bin" gate local 2>&1) || rc=$?
[[ $rc == 1 ]]
expected_gate_block=$'config/profiles/local.json: error[MC301]: contract pin mismatch \'hello.behavior\'\n  note[MC301]: policy pin updates require explicit human review\n  repro[MC301]: tddmathcheck gate local\nconfig/profiles/local.json: error[MC404]: hello.behavior: contract changed: src/hello/hello.test.sh\n  note[MC404]: re-running verify applies only when contract and catalog pins match policy\n  repro[MC404]: tddmathcheck gate local'
[[ "$gate_out" == *"$expected_gate_block"* ]]
if grep -q 'fix\[MC404\]' <<< "$gate_out"; then exit 1; fi
if grep -q 'tddmathcheck verify' <<< "$gate_out"; then exit 1; fi
if grep -qi 'approve' <<< "$gate_out"; then exit 1; fi
gate_tamper_json=$("$bin" gate local --json || true)
jq -e '
  .gate=="blocked" and
  (.diagnostics|any(.code=="MC301" and .what=="contract pin mismatch '\''hello.behavior'\''" and .repro=="tddmathcheck gate local" and (has("fix")|not))) and
  (.diagnostics|any(.code=="MC404" and (.what|contains("contract changed: src/hello/hello.test.sh")) and .repro=="tddmathcheck gate local" and (has("fix")|not)))
' <<< "$gate_tamper_json" >/dev/null

expect_rc 2 "$bin" approve local
rc=0
ni_err=$("$bin" approve local --reason "no tty" < /dev/null 2>&1) || rc=$?
[[ $rc == 2 ]]
grep -q 'MC105' <<< "$ni_err"
if grep -q 'TDDMATHCHECK_APPROVE_NONINTERACTIVE' <<< "$ni_err"; then exit 1; fi
TDDMATHCHECK_APPROVE_NONINTERACTIVE=1 "$bin" approve local hello.behavior --reason "regression approve" >/dev/null
TDDMATHCHECK_APPROVE_NONINTERACTIVE=1 "$bin" approve release hello.behavior --reason "regression approve" >/dev/null
jq -se 'any(.[]; .schema==1 and .profile=="local" and .reason=="regression approve" and .tasks["hello.behavior"].files["src/hello/hello.test.sh"]!=null)' config/approvals.jsonl >/dev/null
"$bin" check >/dev/null
cp "$root/src/hello/hello.test.sh" src/hello/
cp "$root/config/profiles/local.json" "$root/config/profiles/release.json" config/profiles/
: > config/approvals.jsonl
"$bin" verify local >/dev/null

jq '.scope.valid_messages=1' config/tasks/codec.wire.vectors.json > small
mv small config/tasks/codec.wire.vectors.json
must_block "$bin" verify local
expect_outcome local codec.wire.vectors unapproved
cp "$root/config/tasks/codec.wire.vectors.json" config/tasks/
jq '.tools += ["absent-example-tool-123"]' config/tasks/codec.wire.vectors.json > missing
mv missing config/tasks/codec.wire.vectors.json
fixture_policy codec.wire.vectors tested
must_block "$bin" verify fixture
expect_outcome fixture codec.wire.vectors unavailable

# Verify --no-report and --json on verify.
cp "$root/config/tasks/codec.wire.vectors.json" config/tasks/
fixture_policy codec.wire.vectors tested
rm -f .build/merged.json
"$bin" verify fixture --no-report >/dev/null
[[ ! -e .build/merged.json ]]
"$bin" verify fixture --json | jq -e '.ok==true and .gate=="passed" and .merged_report==".build/merged.json"' >/dev/null
[[ -f .build/merged.json ]]

# Demonstrate adding an external backend and preserving unknown and timeout outcomes.
cp "$root/config/tasks/codec.wire.vectors.json" config/tasks/
jq '.backend="fixture" | .seconds=1' config/tasks/codec.wire.vectors.json > plugin
mv plugin config/tasks/codec.wire.vectors.json
printf '%s\n' 'echo unknown > verdict' > config/adapters/fixture.sh
fixture_policy codec.wire.vectors externally-checked
must_block "$bin" verify fixture
expect_outcome fixture codec.wire.vectors unknown
printf '%s\n' 'sleep 5' > config/adapters/fixture.sh
fixture_policy codec.wire.vectors externally-checked
must_block "$bin" verify fixture
expect_outcome fixture codec.wire.vectors timeout
printf '%s\n' 'echo externally-checked > verdict' > config/adapters/fixture.sh
fixture_policy codec.wire.vectors externally-checked
"$bin" verify fixture >/dev/null
expect_outcome fixture codec.wire.vectors externally-checked
printf '%s\n' 'echo "boom from stderr" >&2; exit 3' > config/adapters/fixture.sh
fixture_policy codec.wire.vectors externally-checked
must_block "$bin" verify fixture
expect_outcome fixture codec.wire.vectors tool-error
jq -e '.tasks["codec.wire.vectors"].reason | contains("boom from stderr")' "$(run_dir fixture)/report.json" >/dev/null

( cd /tmp && "$root/.build/tddmathcheck" | grep -q 'Usage:' )
( cd /tmp && "$root/.build/tddmathcheck" --selftest >/dev/null )
( cd /tmp && "$root/.build/tddmathcheck" verify --help | grep -q 'tddmathcheck verify' )
( cd /tmp && "$root/.build/tddmathcheck" help check | grep -q 'Modules:' )
rc=0
bad_out=$( cd /tmp && "$root/.build/tddmathcheck" nosuchcmd 2>&1 ) || rc=$?
[[ $rc == 2 ]]
grep -q 'unknown command' <<< "$bad_out"

"$root/.build/tddmathcheck" init "$tmp/scaffold" >/dev/null
[[ -f "$tmp/scaffold/Makefile" && -f "$tmp/scaffold/.gitignore" && -f "$tmp/scaffold/App.typ" && -f "$tmp/scaffold/tddmathcheck.json" && -x "$tmp/scaffold/bin/tddmathcheck" ]]
[[ ! -e "$tmp/scaffold/SHA256SUMS" ]]
[[ -z "$(find "$tmp/scaffold" -name '*.md')" ]]
( cd "$tmp/scaffold" && ./bin/tddmathcheck check --strict >/dev/null && make verify >/dev/null && make gate >/dev/null && make scope >/dev/null )
( cd "$tmp/scaffold/src/hello" && "$tmp/scaffold/bin/tddmathcheck" check --strict >/dev/null )
"$root/.build/tddmathcheck" -C "$tmp/scaffold" check --strict >/dev/null
"$root/.build/tddmathcheck" -C "$tmp/scaffold" gate --json local | jq -e '.gate=="passed"' >/dev/null
must_block "$root/.build/tddmathcheck" init "$tmp/scaffold"
printf 'native regression checks passed\n'
if [[ ${1:-} != --formal ]]; then exit 0; fi

fixture_policy reducer.frame.model unsat
printf '\n(assert false)\n' >> examples/reducer/model.smt2
must_block "$bin" verify fixture
expect_outcome fixture reducer.frame.model vacuous
sed 's/(store before target incoming)/before/' "$root/examples/reducer/model.smt2" > examples/reducer/model.smt2
must_block "$bin" verify fixture
expect_outcome fixture reducer.frame.model counterexample
test -s "$(run_dir fixture)/reducer.frame.model/countermodel.txt"
fixture_policy reducer.frame.cpp bounded
sed -i 's/= report.members;/|= report.members;/' examples/reducer/reducer.hpp
must_block "$bin" verify fixture
expect_outcome fixture reducer.frame.cpp counterexample
jq -e 'any(.[] | .result[]?; .description=="target exact" and .status=="FAILURE" and (.trace|length)>0)' \
   "$(run_dir fixture)/reducer.frame.cpp/properties.json" >/dev/null
cp "$root/examples/reducer/reducer.hpp" examples/reducer/
sed -i 's/target < 4/target < 4 \&\& target > 5/' examples/reducer/check.cpp
fixture_policy reducer.frame.cpp bounded
must_block "$bin" verify fixture
expect_outcome fixture reducer.frame.cpp vacuous
cp "$root/examples/reducer/check.cpp" examples/reducer/
jq '.params.unwind=1 | .scope.unwind=1' config/tasks/reducer.frame.cpp.json > short
mv short config/tasks/reducer.frame.cpp.json
fixture_policy reducer.frame.cpp bounded
must_block "$bin" verify fixture
expect_outcome fixture reducer.frame.cpp insufficient-bound
fixture_policy codec.roundtrip.model kernel-checked
if ! "$bin" verify fixture >/dev/null 2>&1; then
    echo "Rocq positive control did not establish the baseline." >&2
    expect_outcome fixture codec.roundtrip.model kernel-checked
    exit 1
fi
sed -i '/^Proof\./,$d' examples/codec/Codec.v
echo Admitted. >> examples/codec/Codec.v
must_block "$bin" verify fixture
expect_outcome fixture codec.roundtrip.model open-assumptions
grep -q 'Axioms:' "$(run_dir fixture)/codec.roundtrip.model/assumptions.txt"
echo 'formal backend regression checks passed'
