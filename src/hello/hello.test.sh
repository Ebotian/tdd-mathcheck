#!/bin/sh
set -eu
. src/hello/hello.sh
actual=$(greet World)
jq -n --arg actual "$actual" '{
  scope:"hello", coverage:"complete", cases:[{
    id:"hello::[HELLO-01] greet World", spec_id:"HELLO-01",
    status:(if $actual=="Hello, World!" then "passed" else "failed" end),
    message:(if $actual=="Hello, World!" then null else "got " + ($actual|tojson) end)
  }]
}'
