#!/bin/sh
# Tries a bootable image (os/build.sh's) in QEMU:
#
#   os/run-qemu.sh x86_64 [--fresh] [--headless] [--pcap FILE]
#       The PC image as a USB stick on a q35 PC with UEFI (QEMU's edk2): emulated, so slow on Apple silicon.
#   os/run-qemu.sh rpi5 [--fresh] [--headless]
#       The Pi image's system and kernel on QEMU's virt machine (HVF on Apple silicon: fast). QEMU has no Pi 5, so
#       the Pi's own boot (config.txt and its firmware) is only tried on a Pi.
#
# It runs a copy of the image, build/os/qemu-TARGET.img, made 8 GB so the BLUE drive grows at the first start as it
# does on a stick; --fresh makes the copy again, for another first start. The serial console (a shell, root) is the
# terminal, or with --headless (no window) the socket build/os/qemu-TARGET.console, logged in
# build/os/qemu-TARGET.serial; QEMU's monitor is the socket build/os/qemu-TARGET.monitor (screendump FILE.png -f png).
# --pcap FILE records the frames on the machine's network (QEMU's NAT, which gives each Ethernet address one of its own
# by DHCP: the bridged Mac OS's too) for tcpdump or Wireshark.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
out=$root/build/os
target=${1:-}
shift || true
fresh= headless= pcap= want_pcap=
for arg; do
	if [ -n "$want_pcap" ]; then
		pcap=$arg want_pcap=
		continue
	fi
	case $arg in
	--fresh) fresh=1 ;;
	--headless) headless=1 ;;
	--pcap) want_pcap=1 ;;
	*) target= ;;
	esac
done
case $target in
x86_64 | rpi5) ;;
*)
	echo "usage: os/run-qemu.sh x86_64|rpi5 [--fresh] [--headless] [--pcap FILE]" >&2
	exit 2
	;;
esac

img=$out/blue-$target.img
copy=$out/qemu-$target.img
[ -f "$img" ] || { echo "no $img: os/build.sh $target first" >&2; exit 1; }
if [ -n "$fresh" ] || [ ! -f "$copy" ] || [ "$img" -nt "$copy" ]; then
	cp "$img" "$copy"
	truncate -s 8G "$copy"
fi

share=$(dirname "$(command -v qemu-system-aarch64 || command -v qemu-system-x86_64)")/../share/qemu
monitor=$out/qemu-$target.monitor
rm -f "$monitor"
if [ -n "$headless" ]; then
	console=$out/qemu-$target.console
	rm -f "$console"
	io="-display none -chardev socket,id=ser,path=$console,server=on,wait=off,logfile=$out/qemu-$target.serial
		-serial chardev:ser"
else
	io="-serial mon:stdio"
fi
# (CoreAudio's backend with fewer buffers than its 4: with those it waits for more than SDL's 2 periods of 1024 frames
# in the guest, and virtio sound never starts)
audio=coreaudio,out.buffer-count=2
[ "$(uname -s)" = Darwin ] || audio=pa

net="-netdev user,id=net -device virtio-net-pci,netdev=net"
[ -z "$pcap" ] || net="$net -object filter-dump,id=dump,netdev=net,file=$pcap"
common="-m 4G -smp 4 $net -device qemu-xhci -device usb-kbd -device usb-mouse
	-audiodev $audio,id=snd
	-monitor unix:$monitor,server,nowait $io"

case $target in
x86_64)
	vars=$out/qemu-x86_64.vars
	# (new each time: boot entries the firmware kept for another layout of the machine's devices send it to its shell)
	cp "$share/edk2-i386-vars.fd" "$vars"
	# shellcheck disable=SC2086
	exec qemu-system-x86_64 -M q35 -cpu max -vga none $common \
		-drive "if=pflash,format=raw,readonly=on,file=$share/edk2-x86_64-code.fd" \
		-drive "if=pflash,format=raw,file=$vars" \
		-drive "if=none,id=stick,format=raw,file=$copy" -device usb-storage,drive=stick,removable=on \
		-device intel-hda -device hda-output,audiodev=snd -device virtio-gpu-pci
	;;
rpi5)
	accel=tcg cpu=cortex-a76
	if [ "$(uname -s)" = Darwin ] && [ "$(uname -m)" = arm64 ]; then
		accel=hvf cpu=host
	fi
	# shellcheck disable=SC2086
	exec qemu-system-aarch64 -M virt -accel $accel -cpu $cpu $common \
		-kernel "$out/blue-rpi5-Image" \
		-append "root=PARTUUID=424c5545-02 rootfstype=squashfs ro rootwait quiet loglevel=3 console=ttyAMA0 consoleblank=0" \
		-drive "if=none,id=disk,format=raw,file=$copy" -device virtio-blk-pci,drive=disk \
		-device virtio-sound-pci,audiodev=snd,streams=1 -device virtio-gpu-pci
	;;
esac
