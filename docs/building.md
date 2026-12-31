# Building, testing and packaging

How to build Blue from source, run its tests, and make the packages that
releases carry. To install a release instead, see the
[README](../README.md#download-and-install).

## Building

Ready-made builds are at https://github.com/mcbridet/Blue/releases:
`Blue-arm64.dmg` and `Blue-x86_64.dmg` (macOS 11 or later, on Apple
silicon and Intel), `Blue-x86_64.AppImage` and `Blue-aarch64.AppImage` (Linux with glibc 2.35
or later: Ubuntu 22.04, Debian 12, Fedora 36 and since), and an experimental
`blue-<version>-1-x86_64.hpkg` for Haiku, with `SHA256SUMS`
(see [Installing](#installing), below). To build it yourself:

```
git clone https://github.com/mcbridet/Blue
cd Blue
make            # build/blue (C11, and C++17 for the menu: Dear ImGui is in third_party/imgui)
```

On macOS `make` also builds `build/blue-usb-helper`, Blue's USB helper
(see [devices.md](devices.md#usb)), which Blue finds beside itself, as
Blue.app has it in `Contents/MacOS`.

Building needs only a C11 and C++17 compiler (Clang or GCC) and `make`:
Dear ImGui and the window's font are in the tree, and SDL2, libslirp and
libusb aren't build dependencies, since Blue loads them when it runs
(`src/hostlib.c`). To run your build with a window, sound, the network
and USB devices passed through, install them:

| Host | Packages |
|---|---|
| macOS (Homebrew) | `brew install sdl2 libslirp libusb` |
| Debian, Ubuntu | `sudo apt install libsdl2-2.0-0 libslirp0 libusb-1.0-0` |
| Fedora | `sudo dnf install SDL2 libslirp libusb1` |

The menu (F12) needs SDL 2.0.18 or later. The 3D engine and OpenGL draw
on the GPU with OpenGL 3.3, and in software without it. `build/blue
--version` says which SDL2, libslirp and libusb Blue finds, and where.

### Haiku x86-64 (experimental)

On Haiku R1/beta6, build with GCC, G++ and GNU Make. Install SDL2 for the
window and audio, and libslirp for networking:

```sh
pkgman install libsdl2 libslirp
make -j2 build/blue
build/blue launch
```

Blue uses Haiku's file panels and keeps settings in
`~/config/settings/Blue/settings.ini`. Set `BLUE_CHOOSER=blue` to use
Blue's built-in browser. On BFS, the shared folder's HFS volume has about
256 MB of additional space for guest writes: BFS allocates the gap on a
write near the end of a file. The software display uses ordinary mouse
motion, so games that need continuous movement can hit the window edge.
Seamless mode isn't available.

For a local package, run `make hpkg` on Haiku. The resulting
`build/blue-<version>-1-x86_64.hpkg` includes a Deskbar entry, the `blue`
command and licence files. It contains no Mac OS images or ROMs.

The [Haiku workflow](../.github/workflows/haiku.yml) runs as part of CI on
`main`, pull requests and release tags. It can also run independently on
`feat/haiku` or by manual dispatch.
The Ubuntu runner starts a disposable Haiku R1/beta6 x86-64 VM with
[Cross Platform Actions](https://github.com/cross-platform-actions/action).
Building natively lets `make hpkg` use Haiku's icon, version, MIME and
package tools and lets `make test` run against the same build.

`tools/ci-haiku.sh` checks the package metadata (including `mcbridet` as
both vendor and packager), extracts the package, checks links and notices,
and runs the packaged command with `--version`. The workflow uploads the
`.hpkg` as the `Blue-haiku-x86_64` run artifact. The release job in the
parent workflow includes it in the release and `SHA256SUMS`.
The actions are pinned, but the build relies on the VM image download and
live Haiku package repositories. CI doesn't exercise the desktop UI or boot
Mac OS.

The headless test below uses a read-only Mac OS 9.2.2 startup CD image.
Substitute its path and run from the source directory:

```sh
make -j2 build/blue
iso=/path/to/boot922.iso
set -- boot --headless --settings none --cdrom "$iso" --ram 64 \
  --no-net --no-mic --no-sound --no-gpu --no-printer \
  --fixed-time 1234567890 --max 1500000000
build/blue "$@" --interp --screenshot build/interp.png
build/blue "$@" --screenshot build/jit.png
cmp build/interp.png build/jit.png
```

Look for the Mac desktop in both screenshots and a `jit:` line reporting
translated blocks in the second run. Matching images alone won't detect a
fallback to the interpreter. The instruction limit needed to reach Finder
depends on the CD. The x86-64 JIT needs an x86-64-v3 CPU and OS support
for AVX. On Haiku it checks memory accesses directly, without the second
mapping used for fast memory on macOS and Linux.

## Tests

```
make test       # unit tests; the ROM test uses ./MOS.rom or $BLUE_TEST_ROM if present,
                # the GPU test any OpenGL 3.3 there is (else it's skipped)
BLUE_JIT_PROGRAMS=200000 build/blue-tests jit    # longer JIT-vs-interpreter fuzzing
tools/jit-timing.sh     # times the JIT here (its benchmark, the CD boots there are) into a log
BLUE_GL_BENCH=1 build/blue-tests glfront   # glDrawElements' cost a vertex (see 3d.md)
BLUE_GL_BENCH=1 build/blue-tests gpu       # what the swap costs the emulation thread with the GPU (see 3d.md)
```

`build/blue-tests NAME` runs one suite of the tests (`jit`, `opengl`,
`share` and the rest: `tests/main.c` lists them).

### Testing the guest's OpenGL

The guest's OpenGL is checked in the guest too, by a test application of
Blue's own, "Blue GL Test" (`src/gltest.c`: its logic is C in Blue
calling the guest's OpenGLLibrary and OpenGLUtility through the Code
Fragment Manager's linking, as a game would). `BLUE_TOOLS_GL_TEST=1
build/blue tools create FILE` puts it on the tools volume; with the OpenGL
libraries in a disk image's Extensions folder and it in Startup Items
(hfsutils' `hcopy -m` copies them), a run in instruction time shows its
window with the scene `BLUE_GL_TEST_SCENE` names (`clear`: a clear, and a
scissored one; `triangle`: in perspective, a floor cut by the near plane, a
triangle and a quad crossing in depth, a flat-shaded fan; `lit`: a bump
drawn from vertex and normal arrays, lit, fogged, and a quad drawn through
the stencil; `lists`: quadrics made into display lists through
OpenGLUtility, called lit and as lines; `pixels`: an image zoomed, glyphs
by `glBitmap`, a copy by `glCopyPixels`; `fullscreen`: `triangle` drawn
on the whole screen, switched to 640 x 480 by `aglSetFullScreen`; `font`:
lines of text in two fonts by `aglUseFont`'s lists; `lines`: the polygon
stipple, a logic op, stippled, wide, antialiased and textured lines and
points; `accum`: a context of the generic renderer, its accumulation buffer
blurring a turning bar) at the depth
`BLUE_GL_TEST_DEPTH` sets (16 or 32), the same on every host (with the
same time zone: the guest's clock is the host's local time). On Linux,
`make test` draws scenes through the libraries and compares them with Mesa's
own OpenGL (its compatibility profile, which still has `glBegin`):
`BLUE_TEST_VERBOSE=1` says how far apart they are, and
`BLUE_TEST_SAVE=DIR` saves them as PNGs; `BLUE_TEST_GLU=PATH` names
Mesa's libGLU (`libGLU.so.1`), to compare OpenGLUtility's scene too.
`tools/gltable.py` made `src/opengl_table.h`, the libraries' functions,
from Apple's (Mac OS 9.2.2's) and the macOS SDK's OpenGL headers.

## CI and releases

CI (`.github/workflows/ci.yml`) builds and tests on Linux and macOS, each on
x86_64 and AArch64, with warnings as errors; it also fuzzes the JIT with
100,000 programs (`BLUE_TEST_JIT=1` makes a missing JIT a failure) and
prints its synthetic benchmark (`BLUE_JIT_BENCH=1 build/blue-tests jit`:
guest instructions a second for a few kernels, interpreted and
translated), and on Linux the GPU backend
is tested on Mesa's
software OpenGL (llvmpipe; `BLUE_TEST_GPU=1` makes the test fail rather than
skip without a context). Each run also packages Blue (see [Packaging](#packaging)): on
each Mac a Blue.app in its disk image (`Blue-arm64.dmg`, `Blue-x86_64.dmg`;
its libraries built by `tools/macos-deps.sh`, and its Ghostscript by
`tools/build-ghostscript.sh`, each cached until its script changes), and on
each Linux runner an AppImage, built in an Ubuntu 22.04 container (its
Ghostscript built by the same script, in `--setup`); each is run
(`--version`, which must find its own libraries and its Ghostscript, and
`blue ps2pdf`, which must make a PDF of a page of PostScript with it), and
the app must need no newer macOS than 11. Each build job also keeps
the exact sources of the libraries its package carries (an artifact,
`sources-<target>`), and a `sources` job puts them together into
`Blue-third-party-sources.tar.gz` on every run (see
[Their exact sources](#their-exact-sources)). Pushing a `v*` tag
publishes the two disk images, `Blue-x86_64.AppImage`,
`Blue-aarch64.AppImage`, `blue-<version>-1-x86_64.hpkg`, `Blue-third-party-sources.tar.gz` and
`SHA256SUMS` (the sums of them all) as a GitHub release, once the tag
is `src/version.h`'s version (`v2026.11.1` for `2026.11.1`: year, month,
then the release within the month). Except for the Haiku package, the names have no
version in them, so `releases/latest/download/Blue-arm64.dmg` and the like
are always the newest.

## Icons and desktop files

Blue's icons come from `art/`: `art/blue.svg`, the master (the stack on its
tile), and `art/finder-icons.txt`, the Finder icons in Mac OS as pixel art
in Mac OS's palettes. `tools/icons.py` makes the rest from them (with
Python and headless Chrome, which building doesn't need: what it makes is
committed): the app icon as PNGs (`art/png/blue-16.png` to
`blue-1024.png`), the window's (`src/icon_data.inc`, 256 x 256, which SDL
on macOS shows in the Dock too) and the Finder's (`src/finder_icons.inc`,
previewed in `art/finder-icons.png`). On macOS the executable carries an
Info.plist (`art/Info.plist`, with the version from `src/version.h` and the
oldest macOS filled in by the Makefile: `build/Info.plist`, Blue.app's
too), so the menu bar and the Dock say Blue; its bundle identifier is
`io.github.mcbridet.Blue`, and Blue.app's icon is made from the PNGs by
`iconutil`. On Linux the window's class and app ID are `blue`, which
`art/blue.desktop` and the icons go with: the AppImages carry them, for
AppImage integration tools; for a build of your own, copy the desktop
entry to `~/.local/share/applications` and `art/png/blue-N.png` to
`~/.local/share/icons/hicolor/NxN/apps/blue.png`.

## Installing

**macOS** (11 or later): open `Blue-arm64.dmg` (Apple silicon) or
`Blue-x86_64.dmg` (Intel) and drag Blue to Applications. Blue.app is
signed ad hoc, not by a registered developer, and isn't notarised, so the
first time macOS won't open it: right-click it and choose Open (macOS 14
and earlier), or, once macOS has refused it, click Open Anyway in System
Settings > Privacy & Security (macOS 15 and later). After that it opens
from the Finder or Terminal. (`xattr -dr com.apple.quarantine
/Applications/Blue.app` does the same from Terminal.) Opened from the
Finder, Blue opens its launcher, a window for choosing the Mac's disks and
CDs (see the [user guide](guide.md#opening-blue-from-the-desktop)). In
Terminal, Blue is
`/Applications/Blue.app/Contents/MacOS/blue`, with the commands and
options in the [command-line reference](guide.md#command-line-reference); a link to it in your PATH works too (`ln -s
/Applications/Blue.app/Contents/MacOS/blue /usr/local/bin/blue`).

**Linux** (x86_64 or AArch64, glibc 2.35 or later): `chmod +x Blue-x86_64.AppImage` (or
`Blue-aarch64.AppImage`), then run it as Blue itself:
`./Blue-x86_64.AppImage boot --cdrom 85.iso`. It mounts itself with
FUSE, for which it needs `fusermount` (the `fuse` or `fuse3` package, which
most desktops have; not libfuse2); without FUSE, in a container say,
`./Blue-x86_64.AppImage --appimage-extract-and-run boot ...` unpacks it into
a temporary directory each time instead (or `--appimage-extract` once, then
`squashfs-root/AppRun boot ...`). Opened from a file manager it opens the
same launcher as the app on macOS. It holds Blue's desktop entry and icons,
for AppImage integration tools (AppImageLauncher, Gear Lever).

## What's in the packages

Blue, and the libraries it loads at run time
(`src/hostlib.c`): SDL2 (window, sound, input), libslirp (networking) and
libusb (USB devices passed through), with GLib, which libslirp needs, and what GLib needs (on macOS its libintl,
proxy-libintl, and PCRE2 built into it; on Linux PCRE), in Blue.app's
`Contents/Frameworks` and the AppImage's `usr/lib`. Blue looks for each
there first (`../Frameworks` or `../lib` from the executable's real
directory), then where the system finds it, so `build/blue` takes the
system's or Homebrew's; `blue --version` says which SDL2, libslirp and libusb it
found, and where, and `BLUE_LOG_LIBS=1` logs it as they're loaded. One
program is bundled besides: **Ghostscript**, which Blue runs (as a program
of its own, not as a library) to make the PDFs of what Mac OS prints
(`src/printer.c`): Blue.app's `Contents/Resources/ghostscript/gs` and the
AppImage's `usr/libexec/blue/ghostscript/gs`, one executable with its
initialization files, fonts and profiles compiled in, built by
`tools/build-ghostscript.sh` (PDF and PNG output only, no X11, CUPS,
fontconfig or Tesseract; it loads only the system's libraries). Blue looks
for it at `BLUE_GHOSTSCRIPT` first, then beside its own executable, then
as the host has it (the `PATH`, Homebrew's and MacPorts' places), and
`blue --version` says which. Another Ghostscript can take its place under
the same name, as with the libraries below. It's under the AGPL, as Blue
is, and its licences, which say which of its files are whose, are in
`Licenses/Ghostscript` with the libraries'. Nothing else is bundled: SDL2 loads X11 or Wayland, ALSA, PulseAudio or PipeWire
and OpenGL from the system, as Blue does OpenGL and EGL, libusb loads
libudev on Linux, and glibc is the system's. The libraries' licences are in Blue.app's
`Contents/Resources/Licenses` and the AppImage's `usr/share/doc/blue/Licenses`
(beside Blue's `LICENSE` and `THIRD-PARTY-NOTICES.md`; also `LICENSE` in the
disk image), with a `README.txt` giving each one's version and source. They
stay separate, replaceable libraries, as the LGPL asks of GLib and
libintl: put another build of one in its place, under the same name (in
Blue.app, then sign it again: `codesign --force --deep -s - Blue.app`; an
AppImage, `--appimage-extract` it, replace the file in
`squashfs-root/usr/lib` and run `squashfs-root/AppRun`). Their sources, as
released: on macOS, built from source by `tools/macos-deps.sh`, SDL2
2.32.10 (https://github.com/libsdl-org/SDL/releases/tag/release-2.32.10),
GLib 2.90.1 (https://download.gnome.org/sources/glib/2.90/), with PCRE2
10.46 and proxy-libintl 0.5 from GLib's own `subprojects` wraps
(https://github.com/PCRE2Project/pcre2/releases/tag/pcre2-10.46,
https://github.com/frida/proxy-libintl/releases/tag/0.5), libslirp
4.9.7 (https://gitlab.freedesktop.org/slirp/libslirp/-/tags/v4.9.7) and
libusb 1.0.30 (https://github.com/libusb/libusb/releases/tag/v1.0.30); on
Linux, SDL2 2.32.10 built by `tools/package-linux.sh`, and Ubuntu 22.04's
packages of the rest (libslirp0, libglib2.0-0, libpcre3, libusb-1.0-0: their sources by
`apt-get source`, or at https://launchpad.net/ubuntu/+source/, as
`README.txt` gives them). Blue's own source is this repository, at the
release's tag.

### Their exact sources

Each release also carries
`Blue-third-party-sources.tar.gz` (in its `SHA256SUMS` too), with the exact
source of every library in its packages, as the release's builds used it:
for Blue.app, the upstream tarballs its libraries are built from, Blue's
patch to GLib and `tools/macos-deps.sh`, which builds them; for the
AppImages, Ubuntu's source packages (`.dsc`, `.orig.tar.*`,
`.debian.tar.*`) of the versions they carry, and SDL2's tarball; for both,
Ghostscript's tarball and `tools/build-ghostscript.sh`. Its
`README.txt` gives each library's version, licence and packages (see
[THIRD-PARTY-NOTICES.md](../THIRD-PARTY-NOTICES.md#their-exact-sources-blue-third-party-sourcestargz)).

## Packaging

The version is `src/version.h`'s (`BLUE_VERSION`), which `blue --version`
and the usage show, and the Makefile puts in the Info.plist
(`CFBundleShortVersionString`, `CFBundleVersion`); a release's tag must be
it, with a `v`.

```
make app                         # build/Blue.app (macOS), with Homebrew's SDL2 and libslirp
make dmg                         # build/Blue-arm64.dmg (or x86_64): Blue.app, a link to Applications, LICENSE
tools/macos-deps.sh ~/blue-deps  # SDL2, GLib, libslirp and libusb from their sources, for macOS 11 (a few minutes)
make ghostscript                 # Ghostscript for build/blue: build/ghostscript/gs, found beside it (under a minute)
tools/build-ghostscript.sh ~/blue-gs   # ... or anywhere: the executable in ~/blue-gs/ghostscript/gs
make app DEPS=~/blue-deps GS=~/blue-gs  # ... Blue.app with those and Ghostscript, as released
podman run --rm -v "$PWD:/src" -e BUILD=/tmp/appimage -e OUT=/src/build ubuntu:22.04 \
        /src/tools/package-linux.sh --setup          # build/Blue-<arch>.AppImage, built in Ubuntu 22.04
```

The exact sources of the libraries a package carries, for
`Blue-third-party-sources.tar.gz`:

```
tools/package-macos.sh sources build/Blue.app ~/blue-deps Blue-arm64.dmg OUT ~/blue-gs   # Blue.app's, as macos-deps.sh and build-ghostscript.sh kept them
podman run ... -e SOURCES=/src/build/sources ubuntu:22.04 /src/tools/package-linux.sh --setup   # the AppImage's too
tools/third-party-sources.sh Blue-third-party-sources.tar.gz DIR...               # those directories in one archive
```

`tools/build-ghostscript.sh` keeps Ghostscript's tarball (checked by its
SHA-256) and itself in `PREFIX/share/sources` the same way, and
`tools/macos-deps.sh` keeps the sources it builds from in
`PREFIX/share/sources` (each tarball checked by its SHA-256, and fetched
only if it isn't there; PCRE2 and proxy-libintl as Meson fetched them for
GLib's wraps; Blue's change to GLib as a patch; and the script itself),
and `tools/package-macos.sh sources` takes those of the libraries an app
carries. `tools/package-linux.sh`, with `SOURCES` set to a directory,
keeps SDL2's tarball and Ubuntu's source packages of the versions it
bundles (by `apt-get source`, which needs `deb-src`: `--setup` adds it).
Each writes a `SOURCES` file listing them, and
`tools/third-party-sources.sh` puts the directories together, each file
once, with a `README.txt` and a `SHA256SUMS`.

On macOS the Makefile builds for `MACOSX_DEPLOYMENT_TARGET` (11.0 unless
set; a build directory from before needs `make clean` once, or the linker
warns of objects built for a newer macOS), and links the executable with
an `LC_RPATH` of `@executable_path/../Frameworks`. `make app` (`DEPS`:
`brew --prefix` unless given; `brew install sdl2 libslirp`) copies SDL2,
libslirp and every library they load but the system's into
`Contents/Frameworks`, as `@rpath/NAME` with an `LC_RPATH` of
`@loader_path`, and their licences (from `DEPS/share/licenses`, which
`tools/macos-deps.sh` writes, or the Homebrew kegs), sets
`LSMinimumSystemVersion` to the newest minimum of the executable and the
libraries (`otool -l`'s `LC_BUILD_VERSION`), and signs it ad hoc, the
libraries first (`codesign --force -s -`), checking it with `codesign
--verify --deep --strict`. Homebrew's libraries need the macOS they were
built for (26 or 27 on a Mac with macOS 27, so the app does too; `make app`
says), and Homebrew's SDL2 is sdl2-compat, over SDL3, which then goes in
too; `tools/macos-deps.sh` builds them for macOS 11 (`ARCH=x86_64` builds
Intel's on Apple silicon, its checks run in Rosetta), as CI does.
Without the hardened runtime, the JIT needs no entitlement. The disk image
is named for the executable's architecture (`lipo -archs`): `make dmg
BUILD=build/x86 CC='cc -arch x86_64' CXX='c++ -arch x86_64'
DEPS=~/blue-deps-x86_64` makes Intel's on Apple silicon. `tools/package-linux.sh` builds Blue with GCC 12
(Ubuntu 22.04's `gcc-12`), libstdc++ and libgcc linked in, so that glibc
is all it needs of the system; with `--setup` it first installs what it
needs and builds SDL2 2.32.10 into `/opt/sdl2`, its backends (X11, Wayland,
ALSA, PulseAudio, PipeWire, KMS/DRM) all loaded at run time. It bundles
SDL2, libslirp and what they load but glibc, and nothing outside a short
list (to keep the system's graphics and sound stacks out), each with a run
path of `$ORIGIN`, and puts them in a squashfs behind the AppImage
project's static type2-runtime (release 20251108, checked by SHA-256).
