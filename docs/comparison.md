# How Blue compares

Blue and SheepShaver both run classic Mac OS on today’s computers. QEMU
can emulate a whole Power Mac, including one that runs Mac OS X. Apple’s
Classic environment let you open a Mac OS 9 app right on your Mac OS X
desktop. Blue’s [seamless mode](guide.md#seamless-mode) gives you a similar
way to work on macOS and Linux.

| Feature | Blue | SheepShaver | QEMU (Power Mac) | Apple’s Classic |
|---|---|---|---|---|
| Mac OS | 8.5 to 9.2.2 (stable), 7.1 to 8.1 (experimental Old World Mode) | 7.5.3 to 9.0.4, depending on the ROM | Mac OS 9 and PowerPC versions of Mac OS X | Mac OS 9 inside Mac OS X |
| Runs on | macOS 11 or later, Linux, Haiku (experimental) | macOS, Linux, Windows | macOS, Linux, Windows | PowerPC Macs running Mac OS X 10.0 to 10.4 |
| How it works | Native kernel and PowerPC JIT | Patches a Mac ROM at startup | Emulates a whole Power Mac with OpenBIOS firmware | Runs PowerPC code on the Mac’s own processor |
| What you need | CD or disk image, plus a ROM for Old World Mode and an enabler for System 7 | CD or disk image and a compatible ROM file | Compatible CD or disk image | A Mac OS 9 System Folder |
| Desktop | Window, full screen or seamless mode | Window or full screen | Window or full screen | Mac OS 9 windows alongside Mac OS X apps |
| Processor | G3 or G4 with AltiVec, JIT on ARM64 and x86-64 | PowerPC emulation, JIT on x86 | Selectable PowerPC CPU with memory management unit | Mac’s own PowerPC CPU |
| 3D | GPU or software rendering for RAVE and OpenGL | Software rendering | Software rendering in classic Mac OS | Depends on the OS X driver and application |
| Startup | Restart and Startup Disk preferences | Select volumes in preferences | OpenBIOS and boot options | Select a System Folder in OS X |
| Audio | Playback, CD audio and microphone | Playback and CD audio | Depends on machine and build | Mac OS X audio |
| Disks | Eight slots for disks and CDs, separate floppy drive | Disk and CD images | Raw and QEMU disk formats | Mac OS X volumes |
| Shared folders | HFS disk, writes back on eject or shutdown | Live Unix disk | Additional guest software or network sharing | Direct access to OS X volumes |
| Networking | NAT and port forwarding, bridging on Linux | NAT or host-specific networking | User networking or bridging | Mac OS X networking |
| Modem and serial | Simulated dial-up over TCP and host serial port | Host serial ports | Emulated devices and serial backends | Mac OS X dial-up networking |
| Controllers | Key mappings, InputSprocket and AppleJack | Host key mapping tools | USB passthrough | Depends on device and driver |
| USB | Host passthrough at USB 1.1 speeds from Mac OS 8.1 | No native passthrough | Host passthrough | Through Mac OS X |
| Pippin | Blue Pippin Library and AppleJack emulation | No built-in support | No built-in support | No built-in support |

## Starting from a CD or disk image

- **Blue** reads the Mac OS ROM file from the System Folder on your
  Mac OS 8.5 to 9.2.2 startup disk. [Old World Mode](guide.md#old-world-mode)
  needs a patched Mac OS ROM 1.7.1 and, for System 7, a matching System
  Enabler 356. We’ve tested 7.1.2, 7.5.3 and 8.1.
- **SheepShaver** needs a separate ROM file. The [macOS setup guide](https://www.emaculation.com/doku.php/sheepshaver_mac_os_x_setup)
  describes which ROMs work with each system. For example, you can use
  an Old World ROM for System 7.5.3.
- **QEMU** includes [OpenBIOS firmware](https://www.qemu.org/docs/master/system/ppc/powermac.html).
  Which systems start depends on the machine, processor and installation
  disc. See [E-Maculation’s QEMU guide](https://www.emaculation.com/doku.php/qemu)
  for PowerPC and 68k examples. The table covers the PowerPC machines.
- **Classic** used an installed Mac OS 9 System Folder. You could select
  it in the Classic pane of System Preferences.

## Running apps and games in Blue

In one [MacBench 5 processor test](software.md#macbench) on an Apple M5,
Blue scored 18,324 against the Power Mac G3/300 baseline of 1,000. This
measures the CPU workload in that test. Actual game and application speeds vary.

Blue’s [native kernel](architecture.md) replaces the NanoKernel. Apple’s
68k emulator in the ROM runs older apps. Blue defaults to a **G3 (750)**.
For software that uses AltiVec (VMX), select [**G4 (7400, AltiVec)**](guide.md#powerpc-g4-and-altivec)
in **Mac & Startup**. Both [JITs](jit.md#altivec) translate all 162 classic
AltiVec instructions, using NEON on ARM64 and AVX2 on x86-64.

The [guest tools](guide.md#the-guest-tools) add features such as GPU
acceleration for [3D games](guide.md#3d-graphics), [controller support](guide.md#game-controllers)
and a library for [Pippin titles](guide.md#pippin-titles). Check the
[compatibility matrix](../README.md#compatibility-matrix) for your version
of Mac OS and the [guide](guide.md#what-isnt-there) for limitations.

If you’re coming from SheepShaver, its “Unix” disk gives you live access
to a folder on your computer. Blue copies your [shared folder](guide.md#the-shared-folder)
to a Mac disk and writes changes back when you put the disk away or shut
down Mac OS. Use **F12 → Refresh Folder** to exchange files while you work.
