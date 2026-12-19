#!/usr/bin/env bash
# Build wetypex-slim RPMs from the mounted repository inside the builder container.
set -euo pipefail

REPO_ROOT="${REPO_ROOT:-/workspace}"
NAME=wetypex-slim
SPEC="$REPO_ROOT/packaging/$NAME.spec"
TOPDIR="$REPO_ROOT/build/rpmbuild"
OUTDIR="$REPO_ROOT/dist/rpm"

cd "$REPO_ROOT"

VERSION="$(sed -nE 's/^project\(wetypex-slim VERSION ([^ )]+).*/\1/p' CMakeLists.txt | head -n1)"
if [[ -z "$VERSION" ]]; then
  echo "error: unable to determine project version from CMakeLists.txt" >&2
  exit 1
fi

SPEC_VERSION="$(awk 'toupper($1) == "VERSION:" { print $2; exit }' "$SPEC")"
if [[ "$VERSION" != "$SPEC_VERSION" ]]; then
  echo "error: CMakeLists.txt version ($VERSION) != spec Version ($SPEC_VERSION)" >&2
  exit 1
fi

echo "==> Building $NAME $VERSION RPM"

rm -rf "$TOPDIR"
mkdir -p "$TOPDIR"/{BUILD,RPMS,SOURCES,SPECS,SRPMS}

SOURCE_TARBALL="$TOPDIR/SOURCES/$NAME-$VERSION.tar.gz"
FILE_LIST="$(mktemp)"
trap 'rm -f "$FILE_LIST"' EXIT

if git -C "$REPO_ROOT" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
  git -C "$REPO_ROOT" ls-files -z --cached --others --exclude-standard |
    while IFS= read -r -d '' file; do
      [[ -e "$REPO_ROOT/$file" ]] && printf '%s\0' "$file"
    done >"$FILE_LIST"
else
  (
    cd "$REPO_ROOT"
    find . -mindepth 1 \
      \( -path ./build -o -path ./dist -o -path ./.git \) -prune -o \
      -printf '%P\0'
  ) >"$FILE_LIST"
fi

tar -C "$REPO_ROOT" --null --files-from="$FILE_LIST" \
  --transform="s,^,$NAME-$VERSION/," \
  -czf "$SOURCE_TARBALL"

cp "$SPEC" "$TOPDIR/SPECS/$NAME.spec"

rpmbuild --define "_topdir $TOPDIR" -ba "$TOPDIR/SPECS/$NAME.spec"

rm -rf "$OUTDIR"
mkdir -p "$OUTDIR"
find "$TOPDIR/RPMS" "$TOPDIR/SRPMS" -type f -name '*.rpm' -print0 |
  while IFS= read -r -d '' rpm; do
    cp -v "$rpm" "$OUTDIR/"
  done

echo "==> RPMs written to $OUTDIR"
ls -lh "$OUTDIR"
