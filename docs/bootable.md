# Bootable images

Blue's bootable images start a computer straight into Blue, from a USB
stick or an SD card, with nothing else on the computer used or needed:

| Image | For |
|---|---|
| `blue-x86_64.img` | A PC (x86-64) with UEFI firmware, from a USB stick |
| `blue-rpi5.img` | A Raspberry Pi 5 or 500, from an SD card or a USB stick |

Each is a small Linux, built by [Buildroot](https://buildroot.org) in
`os/`, whose only program is Blue. It starts the way a Mac does: no menu
and no text, the startup grey with Blue's icon as soon as the system has
the screen, then Blue's launcher, full screen (or, with **Start this Mac
as Blue opens** on, in the launcher's Settings, the Mac at once). Quitting
Blue turns the computer off.

## Using one

Write the image to a USB stick or SD card of 4 GB or more with
[balenaEtcher](https://etcher.balena.io), Raspberry Pi Imager ("Use
custom") or `dd`, then start the computer from it:

- **A PC:** the firmware's boot menu (usually F12, F11, F10, F9, F8 or
  Esc as it starts) and the stick. Secure Boot must be off: the kernel
  isn't signed.
- **An Intel Mac:** hold Option as it starts and choose **Blue** (Blue's
  icon). See [Intel Macs](#intel-macs).
- **A Raspberry Pi 5 or 500:** the SD card starts it; a USB stick does
  when there's no card.

The first start grows the stick's **BLUE** drive to fill it. BLUE is exFAT,
so a Mac or a PC can put Mac OS CD images on it: then start from the stick
again and choose one in the launcher, under BLUE. Blue keeps its settings
file, disk images, NVRAM and prints in BLUE's `blue` folder, and its
messages in `blue/log.txt`. Other USB sticks and SD cards plugged in are
places in the launcher's file browser too, by their names (a computer's own
disks only for reading).

For Wi-Fi, add the network to `blue/wifi.conf` on BLUE (it shows how).
Ethernet needs nothing: with a cable in as the Mac starts, Mac OS is on the
network itself (bridged: the address is your router's, AppleTalk works,
and there's no virtual printer), and otherwise, Wi-Fi say, it's behind NAT
as in a window ([devices.md](devices.md#networking)).

Each start writes what the system found on the computer to
`blue/system.txt` on BLUE (about 20 seconds in): the model, its graphics,
sound, keyboards and mice, network, drivers and the kernel's messages. When
something doesn't work on a computer, that's what tells why.

### Intel Macs

The PC image starts Intel Macs with 64-bit EFI (2008 on; not the first
Core Duo and Core 2 Duo ones of 2006 and 2007, whose EFI is 32-bit) the
same way: from the startup manager (Option held as the Mac starts), as
**Blue**. Nothing on the Mac's own disk is changed, and it starts
macOS again as usual afterwards.

- **Keyboard:** the top row is F1 to F12 (F12 opens Blue's menu); hold fn
  for volume (Mac OS's own volume: fn-F10 mute, fn-F11 down, fn-F12 up).
  The eject key ejects the CD (as Mac OS's Put Away and Eject do). Command
  is the Mac's Command key and Option its Option key.
- **Keyboard and mouse:** wired ones, and Apple's Magic Keyboard and Magic
  Trackpad on their USB cable, work. There's no Bluetooth: Apple's wireless
  keyboard and mouse may still work, as they do in the startup manager,
  but if they don't, plug in a wired keyboard and mouse. MacBooks' own
  keyboards and trackpads work up to 2017.
- **Macs with a T2 chip** (2018 to 2020, and the iMac Pro) only start from a
  stick once allowed: start up holding Command-R, then Utilities > Startup
  Security Utility: **No Security**, and **Allow booting from external or
  removable media**. Their own keyboards, trackpads and speakers go
  through the T2, which Blue's system can't use yet: use a USB keyboard and
  mouse, and HDMI or USB sound.
- **The iMac14,4's speakers** (21.5-inch, mid 2014) are a tweeter and a
  woofer each side, each on a channel of its own, and the sound chip sends
  them nothing unless it plays 4 channels. On that model Blue plays its
  sound so (`BLUE_AUDIO_CROSSOVER=2500`, set by `session`: treble above
  2.5 kHz to the tweeters, bass to the woofers). Headphones on it hear the
  left speaker's two halves, one in each ear, for now.
- **Wi-Fi:** most Macs' Wi-Fi is Broadcom's, whose firmware for Macs only
  comes with macOS, so it isn't there: use Ethernet (or Thunderbolt
  Ethernet), or a USB Wi-Fi adapter.

Kernel options for Macs (`board/x86_64/linux.fragment`): the dual-GPU
MacBook Pros' switch (`apple-gmux`), Apple's EFI device properties, the
SMC, MacBooks' trackpads (`bcm5974`) and SPI keyboards (`applespi`), the
Magic Mouse and Trackpad, Cirrus Logic sound (CS420x, CS8409), Thunderbolt,
and Marvell Ethernet; `hid_apple.fnmode=2` on the command line. The EFI
partition's `.VolumeIcon.icns` (`board/x86_64/mkicns.py`, from
`art/png`) is the icon the startup manager shows.

## The disk

| Partition | |
|---|---|
| 1 `BLUEBOOT` (FAT) | PC: the kernel as `\EFI\BOOT\BOOTX64.EFI`, started by the firmware itself, with its command line built in. Pi: `config.txt`, `cmdline.txt`, the kernel, its device trees and overlays. |
| 2 (squashfs, zstd) | The system, read-only. What it writes goes in memory (`/run`, `/tmp`). |
| 3 `BLUE` (exFAT) | Blue's: 64 MB in the image, grown at the first start. |

PCs have a GPT disk (the system's PARTUUID is
`424c5545-0000-4000-8000-000000000002`); the Pi has an MBR one (disk
signature `0x424c5545`, so the system is `PARTUUID=424c5545-02`).

exFAT can't be grown, so at the first start (`/usr/libexec/blue/data`) a
BLUE with more than 256 MB of the disk beyond it is given a new file system
in the bigger partition, but only while it's empty, as the image left it,
or with no more in it than a Mac or a PC leaves on a drive it looks at.

## How it starts

BusyBox's init runs `/etc/inittab`:

1. `/usr/libexec/blue/startup`: `/proc`, `/sys`, `/dev`, and tmpfs on
   `/run`, `/tmp` and `/mnt`; the startup screen (`blue-splash`); BLUE
   found (the third partition of the root file system's disk), grown and
   mounted at `/mnt/BLUE`; udev, which loads the drivers; the startup
   screen again, on the GPU's own driver's screen; then the network
   (`/usr/libexec/blue/network`: wpa_supplicant for Wi-Fi, dhcpcd, ntpd),
   in the background.
2. `/usr/libexec/blue/session`: `blue launch` with SDL's KMS/DRM video and
   ALSA's sound, `HOME` and `XDG_CONFIG_HOME` BLUE, and `BLUE_READ_AHEAD=1`:
   USB sticks are slow at reading a little here and there, as Mac OS does,
   so each disk and CD image is read into memory in the background as it's
   attached, when it fits in half the memory free (`blue/log.txt` says how
   long that took). When Blue quits (0), the computer turns off; when it
   stops any other way it's started again, up to 5 times a minute.
3. A shell (root) on the serial console: `ttyS0` on a PC, the Pi 5's debug
   UART (`ttyAMA10`), `ttyAMA0` in QEMU.

There's no text console on the screen at all (`CONFIG_FRAMEBUFFER_CONSOLE`
is off), so nothing draws there but `blue-splash` and Blue. `blue-splash`
(`os/external/package/blue-splash`) draws the startup grey (`#BFBFBF`)
and Blue's icon (128 pixels, 256 on screens 1440 or more high, 512 at 2880)
on `/dev/fb0`, the kernel's framebuffer: the firmware's at first
(simpledrm), then the GPU driver's. The kernel shows that framebuffer again
whenever no program has the screen, so the startup screen is there between
the launcher and the Mac, and as the computer turns off.

Drives plugged in are mounted by udev's `90-blue-drives.rules` and
`/usr/libexec/blue/drive`, under `/mnt` (where Blue's file browser looks):
read-write when they're removable, read-only when they're inside the
computer.

## Blue with no window system

Under SDL's KMS/DRM there's no window system: the window is the screen.
Blue notices (`SDL_VIDEODRIVER` is `kmsdrm`, or there's neither X11 nor
Wayland) and:

- makes its window the whole screen, at the screen's size, and never
  resizes it (`whole_screen` in `src/display.c`): the launcher and the Mac's
  screen follow it instead;
- opens OpenGL for the 3D engine only once the window has the screen, and
  only on EGL's surfaceless platform, which opens render nodes alone
  (`gl_no_window_system()` in `src/gl.c`): a software renderer opening the
  GPU's primary node first would take the screen from the window;
- puts the JIT's SIGSEGV and SIGBUS handler back in front once the window is
  open (`jit_claim_faults()`): SDL's evdev keyboard puts its own there, to
  give the console its keyboard back on a crash, and it would take the
  faults the JIT's guest memory makes on purpose, raising each anew.

SDL itself is patched (`os/external/patches/sdl2`) to scan out XRGB8888, not
ARGB8888, which some displays' planes don't take (QEMU's virtio-gpu
doesn't).

## Hardware

- **PCs:** Intel (iris, crocus), AMD (radeonsi, r600) and NVIDIA
  (nouveau) graphics through Mesa, llvmpipe for anything else, VMware's
  and QEMU's virtual GPUs; Intel HD Audio and USB sound; Intel, Qualcomm
  Atheros, MediaTek, Realtek and Broadcom Wi-Fi with their firmware; the
  common Ethernet chips and USB Ethernet; laptops' I2C touchpads. Not yet:
  sound on laptops whose only sound is Intel's DSP (SOF), Broadcom Wi-Fi
  that needs Broadcom's own driver (many older MacBooks), and a T2 Mac's
  own keyboard, trackpad and speakers (see [Intel Macs](#intel-macs)).
- **Raspberry Pi 5 and 500:** the Pi's GPU (v3d and vc4), HDMI sound,
  Wi-Fi. Blue's 3D engine wants OpenGL 3.3, more than the Pi's GPU has
  (3.1), so 3D is drawn by Blue's software rasterizer there.

## Building

```sh
os/build.sh x86_64     # or: make os-x86_64
os/build.sh rpi5       # or: make os-rpi5
```

Buildroot builds everything, toolchain to image, in a podman container
(`os/Containerfile`), with its work in the podman volume `blue-os`: the
first build of each takes an hour or two (x86_64's longest, with LLVM and
Clang for Mesa), later ones only what changed. Blue's source is copied in
each time and Blue built again. On a Mac, give podman's machine room:
`podman machine set --memory 12288 --cpus 8`.

Further arguments are Buildroot's make targets, instead of the build:
`os/build.sh rpi5 linux-menuconfig`, `os/build.sh x86_64 blue-rebuild`.

| | |
|---|---|
| `os/external/configs/` | The two Buildroot configurations |
| `os/external/package/blue` | Blue, from the copied source |
| `os/external/package/blue-splash` | The startup screen |
| `os/external/board/common` | Both: the system's files (`rootfs-overlay`), the kernel's options (`linux.fragment`), `post-image.sh` (BLUE's file system, then genimage) |
| `os/external/board/x86_64`, `rpi5` | Each: the kernel's options, the disk (`genimage.cfg`), the Pi's `config.txt` and `cmdline.txt` |
| `os/external/patches` | Patches to Buildroot's packages (`BR2_GLOBAL_PATCH_DIR`) |

## Trying them in QEMU

```sh
os/run-qemu.sh rpi5         # the Pi image on QEMU's virt machine (HVF: fast)
os/run-qemu.sh x86_64       # the PC image on a UEFI q35 PC (emulated: slow)
```

Each runs a copy of the image (`build/os/qemu-TARGET.img`) made 8 GB, so
BLUE grows as it would on a stick; `--fresh` starts again from the image.
QEMU has no Raspberry Pi 5, so the Pi image's kernel and system run on its
virt machine (the kernel has virt's devices too, and virtio sound: QEMU's
Intel HD Audio has no codec that answers there), without the Pi's boot.
`--headless` runs it without a window, with the serial console in
`build/os/qemu-TARGET.serial`; the monitor is the socket
`build/os/qemu-TARGET.monitor`, for `screendump`. `--pcap FILE` records
the frames on its network (QEMU's NAT, whose DHCP gives the bridged Mac OS
an address of its own, 10.0.2.16, the Linux below it having 10.0.2.15),
for `tcpdump -r FILE`.

The PC has one GPU, QEMU's virtio one (`-vga none`, as SDL takes the first
it finds), and new UEFI variables each time (boot entries kept for another
layout of its devices send the firmware to its shell). On a Mac, QEMU's
CoreAudio sound has 2 buffers, not 4: with 4 it waits for more than SDL's
2 periods of 1024 frames, and virtio sound never starts. The PC is emulated
on an Apple silicon Mac, so Mac OS runs slowly there (40 MHz or so); the Pi
image runs on the Mac's own cores.
