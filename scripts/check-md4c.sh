#!/bin/sh
# third_party/md4c is a copy. This proves it is still the release it says it is.
set -e
dir=$(mktemp -d)
curl -fsSL https://github.com/mity/md4c/archive/refs/tags/release-0.5.2.tar.gz | tar xz -C "$dir"
for f in md4c.c md4c.h entity.c entity.h; do
  diff --strip-trailing-cr "$dir/md4c-release-0.5.2/src/$f" "third_party/md4c/$f"
done
