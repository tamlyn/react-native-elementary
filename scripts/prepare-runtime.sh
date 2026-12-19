#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
root=$PWD
cd cpp/vendor/elementary
if [ ! -f runtime/elem/Runtime.h ]; then
  echo 'Run git submodule update --init --recursive before building native code.' >&2
  exit 1
fi
# Never reset local changes. Fail if a new runtime revision no longer matches.
for patch in "$root"/scripts/*.patch; do
  if ! git apply --reverse --check "$patch" 2>/dev/null; then
    git apply "$patch"
  fi
done
