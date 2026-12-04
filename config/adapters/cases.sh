#!/usr/bin/env bash
set -euo pipefail
entry=$(jq -er '.params.entry' task.json)
scope=$(jq -er '.params.scope' task.json)
inventory=$(jq -er '.params.inventory' task.json)
rc=0
if [[ -x "$entry" ]]; then
    "./$entry" > cases.json || rc=$?
else
    sh "$entry" > cases.json || rc=$?
fi
if ! jq -se --arg scope "$scope" --slurpfile inv "$inventory" -f config/adapters/cases.jq cases.json > assessment.json; then
    if (( rc != 0 )); then
        exit "$rc"
    fi
    jq -n '{outcome:"invalid-report",reason:"Invalid JSON or binding shape",cases:[],missing:[],extra:[],rebound:[]}' > assessment.json
elif (( rc != 0 )) && jq -e '.outcome == "invalid-report"' assessment.json >/dev/null; then
    exit "$rc"
fi
jq -er '.outcome' assessment.json > verdict
jq -c '{outcome,missing,extra,rebound,reason} | with_entries(select(.value!=null and .value!=[]))' assessment.json
