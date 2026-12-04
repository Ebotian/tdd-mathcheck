#!/usr/bin/env bash
set -eu
cbmc --version
entry=$(jq -er '.params.entry' task.json)
bound=$(jq -er '.params.unwind' task.json)
required=$(jq -ce '.params.assertions | select(length>0)' task.json)
options=("$entry" --cpp11 --unwind "$bound" --json-ui)
code=0
cbmc "${options[@]}" --unwinding-assertions --trace > properties.json || code=$?
if [[ $code == 10 ]]; then
    if jq -e 'any(.[] | .result[]?; .status=="FAILURE" and (.property|contains(".unwind.")))' properties.json >/dev/null; then
        echo insufficient-bound > verdict
    else
        jq -e 'any(.[] | .result[]?; .status=="FAILURE")' properties.json >/dev/null
        echo counterexample > verdict
    fi
    exit 0
fi
[[ $code == 0 ]]
jq -e --argjson ids "$required" '
  any(.[]; .cProverStatus=="success") and
  ([.[] | .result[]?] as $r | ($r|length)>0 and
  all($r[]; .status=="SUCCESS") and
  (($ids - [$r[].description])|length)==0)' properties.json >/dev/null
# Succeeding assertions can be unreachable; check each named assertion's reachability.
cbmc "${options[@]}" --cover assertion > reachability.json
if jq -e --argjson ids "$required" '
  (($ids - [.[] | .goals[]? | select(.status=="satisfied") | .description])|length)==0
' reachability.json >/dev/null; then
    echo bounded > verdict
else
    echo vacuous > verdict
fi
