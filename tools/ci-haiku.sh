#!/bin/sh
# Run in the disposable Haiku guest, from a clean checkout.
set -eu
test "$(uname -s)" = Haiku
test "$(uname -m)" = x86_64 || test "$(uname -p)" = x86_64

# pkgman downloads occasionally fail with an interrupted system call.
pkgman refresh || pkgman refresh
pkgman install -y libsdl2 libslirp || pkgman install -y libsdl2 libslirp

scratch=$(mktemp -d "${TMPDIR:-/tmp}/blue-ci.XXXXXX")
trap 'rm -rf "$scratch"' EXIT
export HOME="$scratch"
make -j2 hpkg
df -h
export BLUE_TEST_VERBOSE=1
make -j2 test

version=$(make -s version)
pkg="$PWD/build/blue-$version-1-x86_64.hpkg"
set -- build/*.hpkg
test "$#" = 1
test -s "$pkg"

# Inspect the compiled attributes, independently of the staging .PackageInfo.
package list -i "$pkg" > "$scratch/info"
cat "$scratch/info"
for field in 'name: blue' "version: $version-1" 'architecture: x86_64' \
    'vendor: mcbridet' 'packager: mcbridet'; do
    grep -Fxq "$(printf '\t%s' "$field")" "$scratch/info" || {
        echo "Expected package attribute: $field" >&2
        exit 1
    }
done

root="$scratch/extracted"
mkdir "$root"
package extract -C "$root" "$pkg"
test -x "$root/apps/Blue"
test "$(readlink "$root/bin/blue")" = ../apps/Blue
test "$(readlink "$root/data/deskbar/menu/Applications/Blue")" = ../../../../apps/Blue
cmp LICENSE "$root/data/licenses/GNU AGPL v3"
cmp LICENSE "$root/documentation/packages/blue/LICENSE"
cmp THIRD-PARTY-NOTICES.md "$root/documentation/packages/blue/THIRD-PARTY-NOTICES.md"
"$root/bin/blue" --version --settings none > "$scratch/version"
cat "$scratch/version"
grep -Fq "Blue $version " "$scratch/version"
