#!/usr/bin/env bash
set -eu
rocq --version
rocqchk --version
mapfile -t units < <(jq -er '.params.units[]' task.json)
dir=$(jq -er '.params.dir' task.json)
claim=$(jq -er '.params.claim' task.json)
for unit in "${units[@]}"; do (cd "$dir" && rocq compile "$unit.v"); done
(cd "$dir" && rocq compile "$claim.v") > assumptions.txt
cat assumptions.txt
# Acceptance is intentionally strict: a checked claim with no extra axioms.
if [[ "$(cat assumptions.txt)" != "Closed under the global context" ]]; then
    echo open-assumptions > verdict
    exit 0
fi
(cd "$dir" && rocqchk -silent "$claim")
echo kernel-checked > verdict
