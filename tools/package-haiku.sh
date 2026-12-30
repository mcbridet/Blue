#!/bin/sh
# Run via make hpkg on Haiku x86-64. Stage only Blue and its notices.
set -eu
build=$1
version=$2
stage=$(mktemp -d "$build/haiku.XXXXXX")
trap 'rm -rf "$stage"' EXIT
mkdir -p "$stage/apps" "$stage/bin" "$stage/data/deskbar/menu/Applications" \
    "$stage/data/licenses" "$stage/documentation/packages/blue"
cp "$build/blue" "$stage/apps/Blue"
strip "$stage/apps/Blue"
"$build/haiku-icon" "$stage/apps/Blue"
setversion "$stage/apps/Blue" -app $(echo "$version" | tr . ' ') -short "$version" -long "Blue $version"
mimeset -f "$stage/apps/Blue"
ln -s ../apps/Blue "$stage/bin/blue"
ln -s ../../../../apps/Blue "$stage/data/deskbar/menu/Applications/Blue"
cp LICENSE "$stage/data/licenses/GNU AGPL v3"
cp THIRD-PARTY-NOTICES.md LICENSE "$stage/documentation/packages/blue/"
cat > "$stage/.PackageInfo" <<EOF
name blue
version $version-1
architecture x86_64
summary "Classic Mac OS and Pippin runtime"
description "Run classic Mac applications and games on Haiku. Supply your own Mac OS disk image. Experimental Haiku build."
vendor "mcbridet"
packager "mcbridet"
copyrights { "2026 Blue authors" }
licenses { "GNU AGPL v3" }
urls { "https://blue.tx.au/" }
provides {
    blue = $version-1
    app:blue = $version-1
    cmd:blue = $version-1
}
requires {
    haiku
    lib:libstdc++
    lib:libgcc_s
    libsdl2 >= 2.0.18
    libslirp
}
EOF
package create -C "$stage" "$build/blue-$version-1-x86_64.hpkg"
