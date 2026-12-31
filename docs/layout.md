# Source layout

What's where in Blue's source tree.

```
src/      be.h, lzss.c, rom.c + parcels.c, mem.c (flat 4 GB guest space, its page
          flags, pages watched for writes),
          ppc.c + ppc_exec.inc + ppc_fp.c (interpreter), vmx_int.c + vmx_perm.c
          + vmx_fp.c (G4 AltiVec), jit.c (the JIT's
          runtime), jit_a64.c + a64.h and jit_x86.c + x86.h (its AArch64
          and x86-64 translators, including vmx_*_a64.inc and vmx_*_x86.inc
          for AltiVec operations), nk.c (native kernel),
          clock.c (the guest's wall clock), mp.c (its Multiprocessing
          Services, NanoKernel 2's), priv.c (supervisor mode: the skeleton key),
          physmap.c (pages the VM Manager calls point at other physical pages),
          bootinfo.c + devtree.c (Trampoline replacement, device tree),
          rtas.c (clock/NVRAM/power/PCI configuration), mmio.c, macio.c,
          dbdma.c, via.c, cuda.c, adb.c, scc.c (serial), serial.c (the Mac's serial port, on the host's),
          burgundy.c (Burgundy and AWACS codecs), sound7.c + sound7.inc + sound7input.inc
          (System 7 audio; 68k source in tools/sound7.s and tools/sound7input.s),
          ohci.c (USB), usbmouse.c (the built-in USB mouse), pci.c
          (configuration space), nvram.c (devices), pad.c (game
          controllers as the keyboard and mouse), settings.c (Blue's
          settings file: the pads' mappings, sound input, the right button), mouse.h
          (what the right button does when it's on and off), wheel.c (the scroll wheel's
          lines), ndrv.c (PEF fragment
          generator: drivers, the guest tools),
          video.c, disk.c (native drivers), floppy.c (floppy images),
          drives.c (removable drives: where images go, the menu),
          cdrom.c (the CD-ROM driver's calls), cdimage.c (CD images: what
          kind each is, cue sheets, the table of contents), cdformats.c
          (Nero, Alcohol, CloneCD and CHD images), audiodec.c (FLAC, MP3
          and Ogg Vorbis tracks), dmg.c (compressed Mac images: UDIF and
          NDIF), cdaudio.c (the drive's player),
          net.c (Ethernet's lanLib, MACE and classic Ethernet driver,
          libslirp), modem.c (the internal modem: AT commands, telnet),
          modemnet.c (its calls over TCP), lpr.c (the line printer daemon's
          protocol), imagewriter.c (System 7 serial graphics to PostScript),
          printer.c (the virtual printer: jobs, Ghostscript, the viewer),
          printdialog.c + printdialog_mac.m (the host's print dialog for a job's PDF),
          hfs.c (HFS volume writer), hfsplus.c (HFS+ volumes: made, and
          made bigger), hfsread.c (HFS and HFS+
          reader: the startup disk's ROM file), startup.c (which disk is
          the startup disk, and a Pippin disc's without one), oldworld.c
          (early System Folder detection and private HFS startup copies),
          ofnvram.c (Open Firmware's variables in
          NVRAM: boot-device), share.c (shared folder),
          rsrc.c (resource forks), tools.c (guest tools, and Blue Printer's files), pippin.c (their
          PippinPPC, for Pippin titles), isp.c (their InputSprocket driver,
          for game controllers in games), install.c
          (installing them from inside Mac OS), putaway.c (the shared
          folder's volume put away from inside Mac OS), clip.c (the clipboard they
          share with the host), rave.c (3D engine), opengl.c +
          opengl_table.h (the guest's OpenGL libraries), glfront.c + gltex.c + gllight.c +
          glarray.c + glattrib.c (their fixed-function front end: textures, lighting and the rest of each
          vertex's work, client arrays, the attribute stacks), gllist.c (display lists),
          glpixel.c (the pixel paths), glselect.c (selection and feedback),
          gleval.c (evaluators), glu.c + glutess.c + glunurbs.c (OpenGLUtility, as SGI's GLU), gltest.c (their test application),
          surface.c + region.c + raster.c + gpu.c + gl.c (the 3D backend:
          drawing, in software and with OpenGL, and presenting),
          seamless.c + seamless_host.h + seamless_mac.m + seamless_linux.c
          (seamless mode: guest window/menu mask and host cutouts),
          display.c (SDL2
          window, on the main thread, and what the Mac hands it), window_haiku.cpp
          (Haiku window resizing and clipboard), density.c (displays'
          pixels per inch, for its scale), ui.cpp (its menu and prompts, with Dear ImGui),
          browser.c (Blue's own file browser: its model; ui.cpp draws it), chooser.c, chooser_mac.m
          (the host's file chooser, kept for BLUE_CHOOSER=host),
          menubar_mac.m (Blue's menu bar on macOS, without SDL's shortcuts), audio.c (SDL2 sound, and the microphone), mic.c (sound input:
          the host's microphone or a WAV file, opened while Mac OS records), mic_mac.m (macOS's
          microphone permission), png.c,
          perf.c (host processor counters), env.c (settings' old names),
          icon.c (the window's icon), font.c (its font), hostlib.c (where
          SDL2 and libslirp are loaded from), welcome.c (the window shown
          without a command, or a startup disk), version.h, main.c
tests/    unit tests with a small instruction encoder (ppcasm.h); test_jit.c
          runs random programs on both engines and compares the results
tools/    qemu-ref/ reference-boot scripts, pef.py (PEF inspector),
          devtree.py (device-tree copy dumper), disasm.py (disassembler),
          heap.py (heap zones in a RAM dump, checked),
          gltable.py (the OpenGL libraries' functions, from Apple's),
          icons.py (the icons, from art/), fonts.py (the window's font,
          from third_party/fonts/), package-macos.sh (Blue.app and its
          disk image), macos-deps.sh (its libraries, from their sources),
          package-linux.sh (the AppImage), package-haiku.sh and haiku-icon.cpp
          (the Haiku package), ci-haiku.sh (native package tests), third-party-sources.sh
          (Blue-third-party-sources.tar.gz: the packages' libraries'
          sources, in one archive), jit-timing.sh (the JIT's speed
          here, into a log), check-links.py (the docs' links)
art/      blue.svg (the icon's master), finder-icons.txt (the Finder
          icons' pixel art), png/ (the icon at each size), Info.plist
          (macOS: the executable's and Blue.app's), blue.desktop (Linux)
docs/     the documentation (README.md lists it): guide.md (user guide), how Blue works,
          building, debugging, findings.md (what was found along the way),
          nk2-reference.md (Mac OS
          9.1 under QEMU: what Apple's NanoKernel 2 does), images/ (the
          user guide's screenshots)
site/     the website (index.html, style.css, main.js, its icons)
.github/  workflows/ci.yml (build, test, package, the sources archive,
          and release),
          workflows/pages.yml (publishes site/)
third_party/imgui/  Dear ImGui 1.93.0 (MIT; its core files only, as released)
third_party/fonts/  ChicagoFLF 2.1 (public domain; its notice in README there)
third_party/libtess/  SGI's polygon tessellator (OpenGLUtility's; SGI Free Software
                    License B, from Mesa's libGLU)
third_party/libchdr/, bzip2/, lzfse/, lzma/, dr_libs/, stb/  image formats'
          libraries (CHD, bzip2, LZFSE, LZMA2, MP3, Ogg Vorbis; README there)
tests/fixtures/  small images the tests read (README there: how each was made)
```

## Files you supply

ROMs and OS images are user-supplied and ignored by git: `MOS.rom` (a 1.x Mac OS ROM
file: see [architecture.md](architecture.md#what-blue-targets)) and `85.iso` (retail Mac OS 8.5 CD, a bare bootable HFS volume);
`MOS91.rom` and `91.iso` for Mac OS 9.1 (see
[bring-up.md](bring-up.md#mac-os-91-from-its-cd)); `922.iso` for 9.2.2.
For Mac OS 8.5 to 9.2.2, Blue uses the ROM in the startup disk's System
Folder unless you supply `--rom`. [Old World Mode](../README.md#old-world-mode)
requires a separate ROM and, for System 7, a matching enabler. Each can
be selected in Mac & Startup or supplied with `--rom` and `--enabler`.
