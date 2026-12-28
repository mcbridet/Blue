#!/bin/sh
# Blue's bootable images, built by Buildroot (os/external) in a podman container:
#
#   os/build.sh x86_64      build/os/blue-x86_64.img: a PC's USB stick (UEFI)
#   os/build.sh rpi5        build/os/blue-rpi5.img: a Raspberry Pi 5's or 500's SD card or USB stick
#
# Further arguments are Buildroot make targets, run instead of the whole build (menuconfig, linux-menuconfig,
# blue-rebuild, savedefconfig ...). The container (os/Containerfile) keeps Buildroot, its downloads, ccache and each
# target's output in the podman volume blue-os, so a later build redoes only what changed; Blue's source is copied in
# each time (what builds it, not the disk images beside it) and Blue rebuilt from it.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
target=${1:-}
case $target in
x86_64 | rpi5) ;;
*)
	echo "usage: os/build.sh x86_64|rpi5 [buildroot make target...]" >&2
	exit 2
	;;
esac
shift

podman build -q -t blue-os-builder -f "$root/os/Containerfile" "$root/os" > /dev/null
mkdir -p "$root/build/os"
tty=
[ -t 0 ] && [ -t 1 ] && tty=-it
exec podman run --rm $tty -v blue-os:/work -v "$root:/src:ro" -v "$root/build/os:/out" -e TARGET="$target" \
	blue-os-builder sh /src/os/container-build.sh "$@"
