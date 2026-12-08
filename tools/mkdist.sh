#!/usr/bin/env bash
# Assemble the flat starter release bundle directly via `tddmathcheck init --bin`.
set -euo pipefail
cd "$(dirname "$0")/.."
VERSION=${1:-$(sed -n 's/^VERSION ?= //p' Makefile)}
ARCH=$(uname -m)-linux
bin=".build/dist/tddmathcheck-$VERSION-$ARCH"
stage=".build/dist/tddmathcheck-$VERSION-$ARCH-bundle"
rm -rf "$stage" "$stage.tar.gz" "$stage.tar.gz.sha256" .build/dist/spec-flow-template-* .build/dist/tddmathcheck-*-bundle*

"$bin" init --bin "$stage" >/dev/null

[ ! -e "$stage/SHA256SUMS" ] || { echo "bundle must not contain internal SHA256SUMS" >&2; exit 1; }
[ -z "$(find "$stage" -name '*.md')" ] || { echo "bundle must not contain markdown files" >&2; exit 1; }
[ -f "$stage/Makefile" ] && [ -f "$stage/.gitignore" ] && [ -x "$stage/bin/tddmathcheck" ]
( cd "$stage" && ./bin/tddmathcheck check --strict >/dev/null ) || { echo "starter bundle failed strict check" >&2; exit 1; }

tar --sort=name --mtime='UTC 2020-01-01' --owner=0 --group=0 --numeric-owner \
    -czf "$stage.tar.gz" -C .build/dist "tddmathcheck-$VERSION-$ARCH-bundle"
sha256sum "$stage.tar.gz" > "$stage.tar.gz.sha256"
echo "bundle: $stage.tar.gz"
cat "$stage.tar.gz.sha256"
