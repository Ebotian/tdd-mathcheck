#!/usr/bin/env bash
set -euo pipefail
root=$PWD
tmp=$(mktemp -d)
trap 'rc=$?; if ((rc)); then echo "Regression fixture retained: $tmp" >&2; else rm -rf "$tmp"; fi' EXIT
cp -r "$root"/{config,examples,src} "$tmp"
mkdir "$tmp/.build"
cp "$root/.build/mathcheck" "$tmp/.build/"
cd "$tmp"
printf "%s\n" "isolated regression fixture, fixed test environment" > toolchain.lock
export MATHCHECK_TOOLCHAIN_LOCK="$PWD/toolchain.lock"
bin=.build/mathcheck
runs=.build/evidence
must_block() {
    if "$@" >/dev/null 2>&1; then echo "unexpected success: $*" >&2; exit 1; fi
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
    pin=$("$bin" pins | jq -er --arg key "$key" '.[$key]')
    jq -n --arg id "$key" --arg pin "$pin" --arg kind "$kind" \
       '{schema:1,requires:{($id):{pin:$pin,kind:$kind}}}' > config/profiles/fixture.json
}
"$bin" verify local
[[ ! -w "$(run_dir local)/report.json" ]]
[[ ! -w "$(run_dir local)/codec.wire.vectors/vectors.log" ]]
"$bin" refresh local
jq -e '.tasks["codec.wire.vectors"].source=="reused"' "$(run_dir local)/report.json" >/dev/null
origin=$(jq -r '.tasks["codec.wire.vectors"].origin' "$(run_dir local)/report.json")
rm -f "$runs/$origin/codec.wire.vectors/vectors.log"
must_block "$bin" gate local
gate_json=$("$bin" gate local --json || true)
jq -e '.gate=="blocked" and (.tasks["codec.wire.vectors"]|any(contains("vectors.log")))' <<< "$gate_json" >/dev/null
"$bin" refresh local
jq -e '.tasks["codec.wire.vectors"].source=="executed"' "$(run_dir local)/report.json" >/dev/null
sed -i 's/out.payload = bytes\[1\];/out.payload = 0;/' examples/codec/codec.hpp
must_block "$bin" gate local
gate_json=$("$bin" gate local --json || true)
jq -e '.gate=="blocked" and (.tasks["codec.wire.vectors"]|any(contains("examples/codec/codec.hpp")))' <<< "$gate_json" >/dev/null
must_block "$bin" refresh local
expect_outcome local codec.wire.vectors counterexample
cp "$root/examples/codec/codec.hpp" examples/codec/
"$bin" refresh local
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
"$bin" verify fixture
expect_outcome fixture codec.wire.vectors externally-checked
printf '%s\n' 'echo "boom from stderr" >&2; exit 3' > config/adapters/fixture.sh
fixture_policy codec.wire.vectors externally-checked
must_block "$bin" verify fixture
expect_outcome fixture codec.wire.vectors tool-error
jq -e '.tasks["codec.wire.vectors"].reason | contains("boom from stderr")' "$(run_dir fixture)/report.json" >/dev/null
( cd /tmp && "$root/.build/mathcheck" | grep -q 'Usage:' )
( cd /tmp && "$root/.build/mathcheck" --selftest >/dev/null )
( cd /tmp && "$root/.build/mathcheck" verify --help | grep -q 'mathcheck verify' )
( cd /tmp && "$root/.build/mathcheck" help check | grep -q 'Modules:' )
rc=0
bad_out=$( cd /tmp && "$root/.build/mathcheck" nosuchcmd 2>&1 ) || rc=$?
[[ $rc == 2 ]]
grep -q 'unknown command' <<< "$bad_out"
"$root/.build/mathcheck" init "$tmp/scaffold" >/dev/null
[[ -f "$tmp/scaffold/Makefile" && -f "$tmp/scaffold/.gitignore" && -f "$tmp/scaffold/App.typ" && -x "$tmp/scaffold/bin/mathcheck" ]]
[[ ! -e "$tmp/scaffold/SHA256SUMS" ]]
[[ -z "$(find "$tmp/scaffold" -name '*.md')" ]]
( cd "$tmp/scaffold" && ./bin/mathcheck check --strict >/dev/null && make verify >/dev/null && make gate >/dev/null )
( cd "$tmp/scaffold/src/hello" && "$tmp/scaffold/bin/mathcheck" check --strict >/dev/null )
"$root/.build/mathcheck" -C "$tmp/scaffold" check --strict >/dev/null
"$root/.build/mathcheck" -C "$tmp/scaffold" gate --json local | jq -e '.gate=="passed"' >/dev/null
must_block "$root/.build/mathcheck" init "$tmp/scaffold"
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
