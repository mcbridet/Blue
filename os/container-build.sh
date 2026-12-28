#!/bin/sh
# os/build.sh's, in the container: /src is Blue's tree (read-only), /work the blue-os volume, /out build/os
set -eu

BUILDROOT_VERSION=2026.11
BUILDROOT_URL=https://gitlab.com/buildroot.org/buildroot.git

export HOME=/work/home BR2_DL_DIR=/work/dl BLUE_TREE=/work/blue-src
mkdir -p "$HOME" "$BR2_DL_DIR"

br=/work/buildroot
if [ "$(cat "$br/.blue-version" 2> /dev/null)" != "$BUILDROOT_VERSION" ]; then
	rm -rf "$br"
	git clone -q --depth 1 -b "$BUILDROOT_VERSION" "$BUILDROOT_URL" "$br"
	echo "$BUILDROOT_VERSION" > "$br/.blue-version"
fi

# What builds Blue (and its icons, for the startup screen)
mkdir -p "$BLUE_TREE"
rsync -a --delete --include=/src/ --include=/third_party/ --include=/art/ --include=/Makefile --include=/LICENSE \
	--include=/THIRD-PARTY-NOTICES.md --exclude='/*' /src/ "$BLUE_TREE/"

out=/work/out/$TARGET
make -s -C "$br" O="$out" BR2_EXTERNAL=/src/os/external "blue_${TARGET}_defconfig" > /dev/null
if [ $# -gt 0 ]; then
	make -C "$out" "$@"
	exit
fi
# (Blue and the startup screen from the source just copied, when they've been built before)
for pkg in blue blue-splash; do
	if ls -d "$out/build/$pkg-"[0-9]* > /dev/null 2>&1; then
		make -C "$out" "$pkg-rebuild"
	fi
done
# (a compile job for each 2 GB of memory, as many as the processors: LLVM's and Clang's take that much each)
jobs=$(awk '/^MemTotal/ { print int($2 / 2097152) }' /proc/meminfo)
[ "$jobs" -gt "$(nproc)" ] && jobs=$(nproc)
[ "$jobs" -lt 1 ] && jobs=1
make -C "$out" -j3 BR2_JLEVEL="$jobs"
cp "$out/images/blue-$TARGET.img" /out/
[ "$TARGET" = rpi5 ] && cp "$out/images/Image" /out/blue-rpi5-Image
echo "build/os/blue-$TARGET.img"
