#!/usr/bin/env bash
# Assemble the flat starter release bundle directly via `mathcheck init --bin`.
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION=${1:-$(sed -n 's/^VERSION ?= //p' Makefile)}
ARCH=$(uname -m)-linux
bin=".build/dist/mathcheck-$VERSION-$ARCH"
stage=".build/dist/spec-flow-$VERSION-$ARCH"
rm -rf "$stage" "$stage.tar.gz" "$stage.tar.gz.sha256" .build/dist/spec-flow-template-*

"$bin" init --bin "$stage" >/dev/null

[ ! -e "$stage/SHA256SUMS" ] || { echo "bundle must not contain internal SHA256SUMS" >&2; exit 1; }
[ -z "$(find "$stage" -name '*.md')" ] || { echo "bundle must not contain markdown files" >&2; exit 1; }
[ -f "$stage/Makefile" ] && [ -f "$stage/.gitignore" ] && [ -x "$stage/bin/mathcheck" ]
( cd "$stage" && ./bin/mathcheck check --strict >/dev/null ) || { echo "starter bundle failed strict check" >&2; exit 1; }

tar --sort=name --mtime='UTC 2020-01-01' --owner=0 --group=0 --numeric-owner \
    -czf "$stage.tar.gz" -C .build/dist "spec-flow-$VERSION-$ARCH"
sha256sum "$stage.tar.gz" > "$stage.tar.gz.sha256"
echo "bundle: $stage.tar.gz"
cat "$stage.tar.gz.sha256"
