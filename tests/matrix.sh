#!/usr/bin/env bash
set -euo pipefail
root=$PWD
tmp=$(mktemp -d)
trap 'rc=$?; if ((rc)); then echo "Matrix fixture retained: $tmp" >&2; else rm -rf "$tmp"; fi' EXIT
cp -r "$root"/{config,examples,src} "$tmp"
mkdir "$tmp/.build"
cp "$root/.build/tddmathcheck" "$tmp/.build/"
cd "$tmp"
export TDDMATHCHECK_APPROVE_NONINTERACTIVE=1
job=config/tasks/hello.behavior.json
bin=.build/tddmathcheck
# A runner independent of the approved two-case, many-to-many inventory.
echo 'cat observations.json' > emit.sh
chmod +x emit.sh
jq '.params.entry="emit.sh" | .contracts+=["emit.sh"] | .subjects+=["observations.json"]' "$job" > task
mv task "$job"
echo '{"scope":"hello","cases":[{"id":"a","requirements":["HELLO-01","HELLO-02"]},{"id":"b","requirements":["HELLO-02"]}]}' > config/inventories/hello.json
base='{"scope":"hello","coverage":"complete","cases":[{"id":"a","spec_ids":["HELLO-02","HELLO-01"],"status":"passed"},{"id":"b","spec_id":"HELLO-02","status":"passed"}]}'
echo "$base" > observations.json
pin=$("$bin" pins --json | jq -r '.["hello.behavior"]')
jq --arg pin "$pin" '.requires={"hello.behavior":{kind:"tested",pin:$pin}}|.matrix.required=["HELLO-01","HELLO-02"]' config/profiles/local.json > config/profiles/matrix.json
check() {
    local filter=$1 want=$2 row1=$3 row2=$4 rc=0
    jq "$filter" <<< "$base" > observations.json
    "$bin" verify matrix > check.log 2>&1 || rc=$?
    local file
    file=".build/evidence/$(cat .build/evidence/latest-matrix)/report.json"
    [[ ($want == tested && $rc == 0) || ($want != tested && $rc != 0) ]]
    if ! jq -e --arg w "$want" --arg a "$row1" --arg b "$row2" '
       .tasks["hello.behavior"].outcome==$w and
       .matrix.rows["HELLO-01"].state==$a and .matrix.rows["HELLO-02"].state==$b and
       ([.matrix.rows[].edges[]]|sort) == ([.matrix.columns[].edges[]]|sort)' "$file" >/dev/null; then
        cat check.log >&2; echo "Unexpected matrix for filter: $filter" >&2; exit 1
    fi
}
check '.' tested supported supported
check '.cases=[]' inventory-mismatch open open
check '.cases[0].spec_ids=["HELLO-02"]' inventory-mismatch open open
check '.cases+= [.cases[0] + {id:"extra"}]' inventory-mismatch open open
check '.cases+= [.cases[0]]' invalid-report open open
check '.cases[0].spec_ids=[""]' invalid-report open open
check '.cases[0].status="invalid"' invalid-report open open
check '.cases[1].status="skipped"' skipped supported open
check '.cases[1].status="failed"' counterexample supported counterexample
check '.coverage="partial" | .cases=.cases[:1]' partial open open
check '.coverage="partial" | .cases[1].status="failed"' counterexample open counterexample
check '.' tested supported supported
# A changed catalog invalidates gate-only inspection too.
printf '\n' >> config/matrix.json
if "$bin" gate matrix > check.log 2>&1; then exit 1; fi
grep -q 'MC302' check.log
grep -q 'requirement catalog pin mismatch' check.log
if grep -qi 'approve' check.log; then exit 1; fi
# Unrelated/unknown row references cannot become supported.
jq '.columns["hello.behavior"].inventory="absent.json"' config/matrix.json > invalid
mv invalid config/matrix.json
pin=$(cat config/matrix.json config/retired.jsonl | sha256sum | cut -d' ' -f1)
jq --arg pin "$pin" '.matrix.sha256=$pin' config/profiles/matrix.json > config/profiles/tmp
mv config/profiles/tmp config/profiles/matrix.json
if "$bin" verify matrix > check.log 2>&1; then exit 1; fi
grep -q 'inventory must be an approved contract' check.log
echo "VCRM direction, scope, case truth table and policy checks passed."
# Explicitly approved empty inventory is legal. It supplies no requirement evidence.
cp "$root/config/matrix.json" config/matrix.json
echo '{"scope":"hello","cases":[]}' > config/inventories/hello.json
jq '.cases=[]' <<< "$base" > observations.json
pin=$("$bin" pins --json | jq -r '.["hello.behavior"]')
jq --arg pin "$pin" '.requires={"hello.behavior":{kind:"tested",pin:$pin}} | .matrix.required=[]' config/profiles/local.json > config/profiles/matrix.json
"$bin" verify matrix >/dev/null
file=".build/evidence/$(cat .build/evidence/latest-matrix)/report.json"
jq -e '.accepted_at_run and .matrix.rows["HELLO-01"].state=="uncovered" and .tasks["hello.behavior"].assessment.cases==[]' "$file" >/dev/null
jq '.matrix.required=["HELLO-01"]' config/profiles/matrix.json > new && mv new config/profiles/matrix.json
if "$bin" verify matrix >/dev/null 2>&1; then exit 1; fi
if "$bin" gate matrix >/dev/null 2>&1; then exit 1; fi
file=".build/evidence/$(cat .build/evidence/latest-matrix)/report.json"
jq -e '.tasks["hello.behavior"].accepted_at_run and .matrix.gaps==["HELLO-01"] and (.accepted_at_run|not)' "$file" >/dev/null
# A comparison-only profile has no case denominator.
jq 'del(.requires["hello.behavior"]) | .matrix.required=["CODEC-WIRE"]' config/profiles/local.json > config/profiles/vectors.json
echo 'regression image' > toolchain.lock
export TDDMATHCHECK_TOOLCHAIN_LOCK="$PWD/toolchain.lock"
"$bin" verify vectors >/dev/null
"$bin" report vectors
jq -e '.case_groups==[] and .counts.total==1 and .matrix.rows["CODEC-RT"].state=="partial-profile"' .build/merged.json >/dev/null
# Reapproving edited text changes the cache key for that specific binding.
jq '(.requirements[]|select(.id=="CODEC-RT").title)+=" (revised scope)"' config/matrix.json > changed
mv changed config/matrix.json
pin=$(cat config/matrix.json config/retired.jsonl | sha256sum | cut -d' ' -f1)
jq --arg pin "$pin" '.matrix.sha256=$pin' config/profiles/vectors.json > changed
mv changed config/profiles/vectors.json
"$bin" refresh vectors >/dev/null
file=".build/evidence/$(cat .build/evidence/latest-vectors)/report.json"
jq -e '.tasks["codec.wire.vectors"].source=="executed"' "$file" >/dev/null

# Verify cases.sh exit code handling (valid failed JSON vs crash without valid report).
echo '{"scope":"hello","cases":[{"id":"a","requirements":["HELLO-01","HELLO-02"]},{"id":"b","requirements":["HELLO-02"]}]}' > config/inventories/hello.json
cat <<'EOF' > emit.sh
#!/bin/sh
cat observations.json
exit 1
EOF
chmod +x emit.sh
pin=$("$bin" pins --json | jq -r '.["hello.behavior"]')
jq --arg pin "$pin" '.requires={"hello.behavior":{kind:"tested",pin:$pin}} | .matrix.required=["HELLO-01"]' config/profiles/local.json > config/profiles/cases_rc.json
"$bin" approve cases_rc --reason "matrix cases_rc setup" >/dev/null
jq '.cases[0].status="failed" | .cases[0].message="expected World"' <<< "$base" > observations.json
if "$bin" verify cases_rc > check.log 2>&1; then exit 1; fi
file=".build/evidence/$(cat .build/evidence/latest-cases_rc)/report.json"
jq -e '.tasks["hello.behavior"].outcome=="counterexample"' "$file" >/dev/null
grep -q 'expected World' check.log

cat <<'EOF' > emit.sh
#!/bin/sh
echo "fatal crash" >&2
exit 2
EOF
chmod +x emit.sh
"$bin" approve cases_rc --reason "matrix cases_rc crash" >/dev/null
if "$bin" verify cases_rc >/dev/null 2>&1; then exit 1; fi
file=".build/evidence/$(cat .build/evidence/latest-cases_rc)/report.json"
jq -e '.tasks["hello.behavior"].outcome=="tool-error" and (.tasks["hello.behavior"].reason | contains("fatal crash"))' "$file" >/dev/null

# Verify modular registry checks and Git HEAD drift / multi-retire in a fresh git repo.
git init -q
git config user.name "spec-flow-test"
git config user.email "test@example.com"
cp "$root/config/matrix.json" config/matrix.json
cp "$root/config/inventories/hello.json" config/inventories/hello.json
cp "$root/config/tasks/hello.behavior.json" config/tasks/hello.behavior.json
: > config/retired.jsonl
: > config/approvals.jsonl
cp "$root/config/profiles/local.json" config/profiles/local.json
rm -f config/profiles/matrix.json config/profiles/vectors.json config/profiles/cases_rc.json config/profiles/release.json
"$bin" approve local --reason "baseline approve" >/dev/null
git add config examples src
git commit -qm "baseline"

"$bin" enroll HELLO-03 "Temporary row"
"$bin" retire HELLO-02 >/dev/null
"$bin" retire HELLO-03 >/dev/null
"$bin" approve local --reason "retire HELLO-02 and HELLO-03" >/dev/null
"$bin" check registry --json | jq -e '.ok == true and (.drift | length) > 0' >/dev/null
"$bin" check --json | jq -e '.ok == true and .project.git_head == true' >/dev/null

git add config/matrix.json config/retired.jsonl config/approvals.jsonl config/profiles/local.json
git commit -qm "retired two"

jq '.requirements |= map(select(.id != "HELLO-01"))' config/matrix.json > mtmp && mv mtmp config/matrix.json
"$bin" approve local --reason "post-vanish approve" >/dev/null
if "$bin" check registry > check.log 2>&1; then exit 1; fi
grep -q 'vanished without retirement' check.log

git checkout -- config/matrix.json config/retired.jsonl config/approvals.jsonl config/profiles/local.json
printf '{"id":"HELLO-FAKE","title":"tampered","retired_after":"%064d"}\n' 0 > config/retired.jsonl
if "$bin" check registry > check.log 2>&1; then exit 1; fi
grep -q 'tombstones were edited' check.log

git checkout -- config/retired.jsonl
printf '{"schema":1,"approved_at":"2026-01-01T00:00:00Z","profile":"local","reason":"tampered","tasks":{}}\n' > config/approvals.jsonl
if "$bin" check registry > check.log 2>&1; then exit 1; fi
grep -q 'MC205' check.log
echo "cases.sh exit-code and modular git registry checks passed."
