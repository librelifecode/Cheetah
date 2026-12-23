#!/bin/sh
# Builds the package. A tagged release keeps the plain version (1.3.2); later commits are
# numbered after it (1.3.2+r4), so that apt sees every update as newer.
set -e
base=$(sed -n 's/^VERSION := //p' Makefile)
since=0
for tag in "v$base-beta" "v$base"; do
    if git rev-parse -q --verify "refs/tags/$tag" >/dev/null; then since=$(git rev-list --count "$tag..HEAD"); break; fi
done
[ "$since" = 0 ] && version=$base || version=$base+r$since
make deb VERSION="$version"
