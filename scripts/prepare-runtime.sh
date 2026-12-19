#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
src=cpp/vendor/elementary-upstream/runtime
dest=cpp/vendor/elementary
for header in Runtime.h third-party/choc/choc third-party/signalsmith-stretch/signalsmith-stretch.h; do
  if [ ! -e "$src/elem/$header" ]; then
    echo "Missing $header. Run git submodule update --init --recursive first." >&2
    exit 1
  fi
done
# Never overwrite an older checkout's submodule or an unrecognized directory.
if [ -e "$dest" ] && { [ -e "$dest/.git" ] || [ ! -f "$dest/.generated" ]; }; then
  echo "Move the old checkout at $dest aside before preparing the runtime." >&2
  exit 1
fi
stage=$(mktemp -d cpp/vendor/.runtime.XXXXXX)
trap 'rm -rf "$stage"' EXIT
mkdir "$stage/next"
cp -R "$src" "$stage/next/runtime"
find "$stage/next/runtime" -name .git -type f -delete
for patch in scripts/*.patch; do
  git apply --directory="$stage/next" "$patch"
done
touch "$stage/next/.generated"
if [ -d "$dest" ]; then mv "$dest" "$stage/previous"; fi
mv "$stage/next" "$dest" || { mv "$stage/previous" "$dest"; exit 1; }
