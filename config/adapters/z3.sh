#!/usr/bin/env bash
set -eu
z3 --version
model=$(jq -er '.params.model' task.json)
claim=$(jq -er '.params.claim' task.json)
# Both queries share the exact prelude. Check the input domain first.
{ cat "$model"; printf '\n(check-sat)\n'; } > domain.smt2
{ cat "$model"; printf '\n(assert (not '; cat "$claim"; printf '))\n(check-sat)\n'; } > counterexample.smt2
domain=$(z3 -smt2 domain.smt2)
printf '%s\n' "$domain" > domain.out
case "$domain" in
  sat) ;;
  unsat) echo vacuous > verdict; exit 0 ;;
  unknown) echo unknown > verdict; exit 0 ;;
  *) exit 2 ;;
esac
answer=$(z3 -smt2 counterexample.smt2)
printf '%s\n' "$answer" > solver.out
case "$answer" in
  unsat) echo unsat > verdict ;;
  sat) printf '(get-model)\n' >> counterexample.smt2
       z3 -smt2 counterexample.smt2 > countermodel.txt
       echo counterexample > verdict ;;
  unknown) echo unknown > verdict ;;
  *) exit 2 ;;
esac
