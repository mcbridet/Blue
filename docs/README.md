# Blue's documentation

**A blazing-fast, feature-rich Mac OS 7.1 - 9 & Pippin runtime.**

## Using Blue

- [Quick start](../README.md#quick-start) for Mac OS 8.5 to 9.2.2 and
  [Old World Mode](guide.md#old-world-mode) for System 7.1 to Mac OS 8.1.
- [User guide](guide.md): the launcher, settings, devices, games and [Pippin titles](guide.md#pippin-titles).
- [Command-line reference](guide.md#command-line-reference) and [troubleshooting](guide.md#troubleshooting-and-faq).
- [Compatibility by Mac OS version](../README.md#compatibility-matrix) and
  [how Blue compares with other ways to run Mac OS](comparison.md).

## How Blue works

- [architecture.md](architecture.md): the design: the NanoKernel interface,
  the loader, the kernel, time, and the machine Mac OS sees.
- [devices.md](devices.md): the iMac's devices and Blue's drivers: interrupts,
  DMA, the serial controller and the modem, the display, sound, networking
  and USB (the controller, the test disk, the host's devices passed through).
- [drives.md](drives.md): disks, CD-ROM and floppy drives, cue sheets and CD
  audio.
- [printing.md](printing.md): ImageWriter and LaserWriter 8 printing to PDF.
- [shared-folder.md](shared-folder.md): a host folder shown to Mac OS as a
  disk, and how its changes go back.
- [window.md](window.md): the window, its scale, the menu, the prompts and the
  status bar.
- [guest-tools.md](guest-tools.md): the guest tools and their installer: Blue
  Enhancements, the clipboard, the scroll wheel, the 3D engine, OpenGL, the
  Pippin library and the InputSprocket driver.
- [input.md](input.md): game controllers: as the keyboard and mouse (by
  mappings of one's own, kept in Blue's settings file), as a Pippin
  title's AppleJacks, and through InputSprocket.
- [3d.md](3d.md): 3D: the RAVE engine and QuickDraw 3D, Blue's OpenGL, the
  software rasterizer and the GPU backend.
- [jit.md](jit.md): the PowerPC JIT for AArch64 and x86-64, and its
  measurements.
- [optimisations.md](optimisations.md): five performance ideas, existing
  measurements and how to test each proposal.
- [bring-up.md](bring-up.md): how Mac OS 8.5 through 9.2.2 started on Blue,
  and the [compatibility fixes for System 7 and Mac OS 8.1](bring-up.md#old-world-mode).
- [findings.md](findings.md): what was found along the way, in detail:
  Apple's ROMs and NanoKernels, Mac OS, programs, hosts, and measurements of
  Blue; with references.
- [software.md](software.md): notes on particular programs and games:
  Bugdom, Unreal Tournament, MacBench, Pippin titles.

## Working on Blue

- [building.md](building.md): building, the tests, CI, packaging and
  releases.
- [bootable.md](bootable.md): the bootable images, for a PC's USB stick and
  a Raspberry Pi 5, that start straight into Blue: using, building and
  trying them.
- [debugging.md](debugging.md): instruction time, input scripts, tracing,
  the `BLUE_*` environment variables, and the tools.
- [layout.md](layout.md): what's where in the source.
- [qemu-reference.md](qemu-reference.md): QEMU as the reference for Apple's
  Trampoline and NanoKernel.
- [nk2-reference.md](nk2-reference.md): what Apple's NanoKernel 2 does,
  found under QEMU.

## Acknowledgements

Blue stands on other people's careful work:

- **Wack0's [Universal TBXI Patchset](https://github.com/Wack0/universal-tbxi-patchset)**
  makes earlier systems possible on New World Macs. We tested Old World
  Mode with its patched ROM and System Enablers.
- **Elliot Nunn's reverse engineering** of the Power Mac ROM:
  [NanoKernel](https://github.com/elliotnunn/NanoKernel) (NanoKernel 1),
  [powermac-rom](https://github.com/elliotnunn/powermac-rom) (NanoKernel 2:
  its tasks and the blue task, scheduler, Multiprocessing Services calls and
  objects) and [tbxi](https://github.com/elliotnunn/tbxi) (the ROM file's
  parcels). Blue's kernel is its own code, written to the interfaces and
  behaviour these document.
- **[QEMU](https://www.qemu.org) and [OpenBIOS](https://github.com/openbios/openbios),**
  whose `mac99` machine runs Apple's real NanoKernel 2: Blue's was checked
  against it ([docs/nk2-reference.md](nk2-reference.md)). Blue's
  networking uses QEMU's [libslirp](https://gitlab.freedesktop.org/slirp/libslirp).
- **[SheepShaver and Basilisk II](https://github.com/cebix/macemu),** which
  showed long ago that classic Mac OS can run on a host kernel.
- **[Mesa](https://mesa3d.org),** the reference Blue's OpenGL is tested
  against, and SGI's OpenGL Utility library, which Blue's follows.
- **[SDL](https://www.libsdl.org)** and **[Dear ImGui](https://github.com/ocornut/imgui)**
  (Omar Cornut) for the window. **Blue Platinum** has original lettering
  inspired by Mac OS 8 and 9's Charcoal, with other characters from
  **Robin Casady's ChicagoFLF**, after Susan Kare's Chicago.
- **Apple's own documentation:** Inside Macintosh, the technotes and
  developer notes, and the headers published with Darwin.

Blue was called syshm until November 2026. Its settings in the environment
are `BLUE_*` now: if one of the old names is set, Blue says what it's
called now, and doesn't read it.
