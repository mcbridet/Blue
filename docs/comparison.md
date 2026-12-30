# How Blue compares

SheepShaver and QEMU are the long-standing ways to run classic Mac OS on
today's computers, and Apple's own Classic environment once ran Mac OS 9
inside Mac OS X. Blue owes a lot to the first two (see
[Acknowledgements](README.md#acknowledgements)). Here's how it stands beside all three:

| | Blue | SheepShaver | QEMU | Classic, in Mac OS X |
|---|---|---|---|---|
| **Mac OS** | [7.1 to 8.1](guide.md#old-world-mode) (experimental), 8.5 to 9.2.2 | 7.5.3 to 9.0.4 | 9.0 to 9.2.2, and Mac OS X 10.0 to 10.5 | 9.1 to 9.2.2 |
| **Runs on** | macOS 11 and later, and Linux: Apple silicon, ARM64 and x86-64 | macOS, Linux and Windows | macOS, Linux and Windows | PowerPC Macs, with Mac OS X 10.0 to 10.4 |
| **How** | A native kernel in place of the NanoKernel, with a PowerPC JIT | Apple's code on a patched ROM, with a kernel of its own | A whole Power Mac emulated, firmware and all | Mac OS 9 as a program in Mac OS X, on a real PowerPC |
| **Speed** | A JIT on every host: about 18 times a Power Mac G3/300 in MacBench 5's processor test, on an Apple M5 | A JIT on Intel and AMD; none on Apple silicon | A JIT, with every device and the memory management unit emulated | The PowerPC's own, up to a Power Mac G5 |
| **What you need** | A CD or disk image. Old World Mode also needs a compatible ROM and, for System 7, an enabler. | A Mac OS CD or disk image, and a ROM file found elsewhere | A Mac OS CD or disk image | Mac OS 9 installed beside Mac OS X |
| **3D** | QuickDraw 3D, RAVE (as an ATI Rage 128) and OpenGL, drawn on your GPU | Software only | Software only | Programs that draw straight to the screen or the hardware often fail |
| **Restart and Startup Disk** | Both work | Restarting can freeze or crash it; Startup Disk doesn't work | Neither works | Mac OS X's own |
| **Screen** | Follows the window's size, scaled to suit your display, or seamless mode (Mac OS's windows over your desktop) | A fixed size, set in its settings | Set in Mac OS's Monitors control panel | Mac OS 9's windows among Mac OS X's |
| **Audio** | Yes, with CD audio from most kinds of CD image, and your microphone as input | Output, with CD audio from `.cue`/`.bin` images; no input | Only in separate experimental builds | Yes, input included |
| **Disk images** | Dropped on the window or inserted from the menu: CD images in most formats, compressed `.dmg` and Disk Copy images, floppies | Uncompressed images, and one at a time dropped in as a CD | Raw and QEMU's own formats, changed from a menu | Mac OS X's |
| **Shared folders** | A folder of yours as a disk, its changes written back when Mac OS shuts down or puts it away, and offered again with yours | A folder as a live disk, though programs can't run from it | Separate experimental drivers | Mac OS X's disks, directly |
| **Networking** | TCP/IP through its NAT, with port forwarding, so Mac OS can serve | TCP/IP through its NAT, with port forwarding; AppleTalk with extra setup, on some hosts | TCP/IP through its NAT, with port forwarding; AppleTalk through bridged networking, run as root | Mac OS X's, AppleTalk included |
| **Modem** | The iMac's internal modem, its calls going over the internet; and a serial port, on a serial device of your computer's | The modem and printer ports passed to the host's serial ports; no modem of its own | A host serial port, through an emulated USB serial adapter and FTDI's driver; no modem of its own | Mac OS X's dial-up connection, for internet programs; terminal and fax programs can't use the modem |
| **Game controllers** | Gamepads, as keys or through InputSprocket | No | A USB gamepad, passed through | Unreliable |
| **USB devices** | Passed through from the host, at USB 1.1 speeds, for Mac OS's drivers or their makers' | No | Passed through from the host | Through Mac OS X |
| **Pippin titles** | Yes | No | No | No |

SheepShaver also runs System 7.5 to Mac OS 8.1, given an Old World ROM.
Blue's other gaps, such as FireWire devices, are listed under
[What isn't there](guide.md#what-isnt-there).
