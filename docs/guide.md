# Blue user guide

If you're new to Blue, follow the [quick start](../README.md#quick-start)
to install Mac OS using the launcher. This guide covers the launcher in
detail, running Blue from a terminal and using the Mac once it starts.

- **Set up a Mac:** [Downloads](#download-and-install) · [Launcher](#opening-blue-from-the-desktop) · [Mac OS 8.5 to 9.2.2 from the command line](#quick-start) · [Old World Mode](#old-world-mode) · [Saved settings](#keeping-your-settings)
- **Use Blue:** [F12 menu](#blues-menu-f12) · [Guest tools](#the-guest-tools) · [Display](#screen-size-and-scale) · [Seamless mode](#seamless-mode) · [Keyboard and mouse](#keyboard-and-mouse) · [Sound](#sound)
- **Move files:** [Disks, CDs and floppies](#disks-cds-and-floppies) · [Shared folder](#the-shared-folder) · [Copy and paste](#copy-and-paste) · [Printing](#printing)
- **Play games:** [Controllers](#game-controllers) · [3D graphics](#3d-graphics) · [Pippin titles](#pippin-titles)
- **Connect:** [Networking](#networking) · [Modem](#the-modem) · [Serial port](#the-serial-port) · [USB devices](#usb-devices)
- **Reference:** [Commands](#command-line-reference) · [Compatibility and limits](#compatibility-and-limits) · [Troubleshooting and FAQ](#troubleshooting-and-faq) · [Building from source](#building-from-source)

## Download and install

| Platform | Download |
|---|---|
| macOS, Apple silicon | [Blue-arm64.dmg](https://github.com/mcbridet/Blue/releases/latest/download/Blue-arm64.dmg) |
| macOS, Intel | [Blue-x86_64.dmg](https://github.com/mcbridet/Blue/releases/latest/download/Blue-x86_64.dmg) |
| Linux x86-64 | [Blue-x86_64.AppImage](https://github.com/mcbridet/Blue/releases/latest/download/Blue-x86_64.AppImage) |
| Linux AArch64 | [Blue-aarch64.AppImage](https://github.com/mcbridet/Blue/releases/latest/download/Blue-aarch64.AppImage) |
| Haiku x86-64 (experimental) | [Latest `.hpkg`](https://github.com/mcbridet/Blue/releases/latest) |

Each [release](https://github.com/mcbridet/Blue/releases) also has a
`SHA256SUMS` file with the downloads' checksums, the source code it was
built from, and `Blue-third-party-sources.tar.gz`: the exact sources of
the libraries the packages carry (SDL2, libslirp, GLib and libusb, with
what they need), as [THIRD-PARTY-NOTICES.md](../THIRD-PARTY-NOTICES.md) describes.

### macOS

Blue needs macOS 11 (Big Sur) or later. Open the disk image for your Mac
(`Blue-arm64.dmg` for Apple silicon, `Blue-x86_64.dmg` for Intel) and drag
Blue to Applications.

The first time, macOS won't open Blue by double-clicking it. Blue is
signed ad hoc rather than by a registered Apple developer, and isn't
notarised, so macOS asks you to confirm it once:

- On macOS 14 and earlier, right-click (or Control-click) Blue in
  Applications and choose Open, then Open again.
- On macOS 15 and later, try to open it once, then go to System Settings >
  Privacy & Security, scroll down, and click Open Anyway next to the note
  about Blue.

After that it opens normally. If you prefer Terminal,
`xattr -dr com.apple.quarantine /Applications/Blue.app` does the same.

You can also run Blue from Terminal as `/Applications/Blue.app/Contents/MacOS/blue`.
To type just `blue`, make a link to it in a folder on your `PATH`, for
example: `ln -s /Applications/Blue.app/Contents/MacOS/blue /usr/local/bin/blue`.

### Linux

The AppImages run on Linux with glibc 2.35 or later (Ubuntu 22.04, Debian
12, Fedora 36 and later): `Blue-x86_64.AppImage` for x86-64 PCs,
`Blue-aarch64.AppImage` for ARM64. Make yours executable, then run it as
Blue itself:

```sh
chmod +x Blue-x86_64.AppImage
./Blue-x86_64.AppImage --version
```

An AppImage mounts itself with FUSE, so it needs `fusermount` (the `fuse`
or `fuse3` package, which most desktops already have). Without FUSE, in a
container for example, add `--appimage-extract-and-run` before Blue's own
arguments: the AppImage then unpacks itself into a temporary folder each
time. Or unpack it once with `--appimage-extract` and run
`squashfs-root/AppRun` instead. AppImage integration tools, such as
AppImageLauncher and Gear Lever, can add Blue to your desktop's
applications.

### Haiku

On Haiku R1/beta6 x86-64, download the `.hpkg` from the release assets.
In Terminal, change to the download folder and run `pkgman install ./blue-2026.12.11-1-x86_64.hpkg`,
using the version you downloaded. Open Blue from Deskbar → Applications
or run `blue launch`. The package uses Haiku's SDL2 and libslirp packages.

Haiku uses a software display. Seamless mode, Fast Memory and ARM64 Loop
Optimisation are unavailable. Audio input depends on SDL2 capture support.
On BFS, allow about 256 MB of extra space for shared-folder writes.
See the [Haiku build notes](building.md#haiku-x86-64-experimental) for details.

### From source

You can also build Blue yourself: see
[Building from source](#building-from-source).

### Opening Blue from the desktop

When you open Blue.app, an AppImage or Blue from Deskbar, Blue opens its launcher: a
window for choosing the Mac to start. (`blue launch` opens it from a
terminal.) Choose a Mac at the top right, then select a category on the
left. You can also use the arrow keys to change categories and Tab to
reach the controls.

<p align="center">
  <img src="images/launcher.png" width="680" alt="Blue's launcher: the Mac's drives (a disk, a CD and an empty CD-ROM drive), its floppy disks and shared folder, the Mac's name with its menu, and what the Mac starts up from, with Quit, About Blue and Start buttons">
</p>

- **Drives** lists the Mac's disks and CDs. Use the **up and down arrows**
  beside a drive to change the startup order. Blue checks the drive chosen
  in Mac OS's Startup Disk control panel first, then tries the list from
  the top. The line above Start shows which drive Blue will use. In a
  running Mac the order changes after restart.
  Add Disk... and Add CD... choose an image (or drop
  images, floppies and folders on the window, and Blue tells which is
  which), Empty CD-ROM Drive adds a drive to put a disc in later, and New
  Disk... makes an empty disk image, from 500 MB to 128 GB, to install Mac
  OS on, and adds it (see [Making a disk bigger](#making-a-disk-bigger) for
  its two formats). A disk's Resize... makes its image bigger. Below are
  the floppy disks, and a folder to share with Mac OS as a disk (see
  [The shared folder](#the-shared-folder)).
- **Mac & Startup** sets the processor, memory, automatic startup and whether Mac OS
  remembers its settings. **G3 (750)** is the default. Choose
  [**G4 (7400, AltiVec)**](#powerpc-g4-and-altivec) for apps that use vector
  instructions. Open **Advanced** to choose a startup ROM or
  change where the Mac keeps its settings (NVRAM). For earlier systems,
  see [Old World Mode](#old-world-mode).
  **CPU Throttle** sets the speed of 68k and PowerPC apps after Finder
  starts. Five more options default to on where supported.
  Changes take effect at the next start:
  - **Fast Start** shortens startup waits until the Finder is ready.
  - **Idle Sleep** saves host CPU time and battery power while Mac OS is idle.
    Turning it off keeps Blue running even when the guest has nothing to do.
  - **JIT Compilation** translates PowerPC code into native instructions.
    Turn it off to troubleshoot with the slower interpreter. Fast Memory and
    Loop Optimisation are then greyed out. Blue remembers both choices.
  - **Fast Memory** uses host memory protection to speed up PowerPC memory
    access. Turn it off to check each access individually.
  - **Loop Optimisation** speeds up table scans and byte copies in apps like
    StuffIt Expander. It requires an ARM64 host, including Apple silicon.

  In `[machine]`, set `fast-start`, `idle-sleep`, `jit`, `fast-memory` or
  `loop-optimisation` to `on` or `off`.
- **Display** sets the scale, status bar and [3D acceleration](#3d-graphics).
  Choose **Mac
  desktop** to see the whole Mac in Blue's window or [Seamless](#seamless-mode)
  to float Mac OS windows over your desktop.
- **Sound** controls playback and microphone input.
- **Input** sets what a right click does. While the Mac runs you can also
  capture the mouse and change [controller mappings](#game-controllers).
- **Network** shows connection details and lets you forward ports.
- **USB & Serial** sets where the Mac's serial port connects. On Mac OS
  8.1 and later it also chooses which USB devices connect at startup.
- **Modem** holds the internal modem switch, phone book and incoming call
  settings. See [Devices](#devices) for details on the last three pages.

The launcher says what the Mac would start up from, or why it can't (no
drive has a Mac OS ROM file in its System Folder, or an image isn't where
it was, shown in red), and Start starts it. What you choose is kept in
[Blue's settings file](#keeping-your-settings) as you choose it, so Blue
opens with the same Mac next time, and `blue boot` with no options starts it
too (see [Starting the same machine each time](#starting-the-same-machine-each-time)).
With **Start this Mac as Blue opens** ticked in **Mac & Startup**, Blue
starts that Mac straight away next time, without the launcher (unless it
can't start, when the launcher opens and says why); untick it in Settings
while the Mac runs.

**About Blue...**, between Quit and Start, says which version this is.

#### Devices

<p align="center">
  <img src="images/launcher-devices.png" width="680" alt="USB & Serial: two devices checked for startup and a serial adapter selected">
</p>

- **Ports forwarded to the Mac:** **Add...** asks for TCP or UDP, a port of your
  computer and the Mac's port it goes to (8080 to 80, say, to see a web server
  running in Mac OS from your browser), and whether other computers may connect,
  or only this one (it's only this one, unless you say). Each is kept with the Mac,
  and in a Mac that's running takes effect at once (see [Networking](#networking)).
- **Modem > Incoming calls on:** a port, or `ADDRESS:PORT`, for the modem to ring on
  when something connects to it (see [The modem](#the-modem)); kept with the Mac,
  it takes effect when the Mac starts.
- **Serial port on:** choose a [serial device or pseudo-terminal](#the-serial-port)
  or, in Old World Mode, [ImageWriter to PDF](#system-7-printing). Blue remembers
  the choice for this Mac. It takes effect at the next startup.
- **USB devices:** your computer's devices, with a tick beside each for the Mac
  to connect when it starts (it has two ports), by the device's IDs, so
  the same device is found again wherever it's plugged in. A device that was
  ticked and isn't plugged in now stays in the list, by its name. Refresh lists
  them again. In a Mac that's running, ticking one connects it, and unticking it
  lets it go, at once (see [USB devices](#usb-devices)).
- **Network** shows the Mac's address, gateway, DNS and, during a run, how
  much traffic has passed through.

#### Several Macs

The button at the top right of the launcher is the Mac that will start. Its
menu lists the others you've made, to go to, and **New Machine...** makes
another with no drives (Mac OS installs on a disk of its own, with its own
file for Mac OS's settings), **Duplicate...** makes a copy of this one,
**Rename...** gives it another name, and **Delete...** takes it away (not
its disk images, nor any file: only Blue's list of them). Each is kept, as the
rest of the launcher is, in the settings file, and the one you chose last is
the one Blue starts: `blue boot --machine "Mac OS 8.6"` starts the one of that
name (see [Starting the same machine each time](#starting-the-same-machine-each-time)).

#### Choosing files

Add Disk..., Add CD..., Choose... (a folder to share, or a settings file),
New Disk... and a drive's Insert... in Blue's menu open Blue's own file
browser, in the window, so that choosing a file is the same on a Mac and on
Linux, with no other program to install.

<p align="center">
  <img src="images/browser.png" width="560" alt="Blue's file browser: places at the left (Recent, Home, Desktop, Documents, Disks, Computer), a folder's files with their sizes, and Cancel, Show hidden files and Choose">
</p>

Click a place to go there, a folder or file to select it, and double-click to
open a folder or choose a file (Return does what the button says). The path
at the top can be typed over: Return goes there (`~` is your home folder), or
to the file named, with it selected. Typing the start of a name finds it, the
arrow keys, Page Up and Page Down move about, Backspace goes up a folder,
and Esc cancels. **Recent** lists the images you used lately for that
(disks, CDs, floppies, folders), those that are still there; the browser opens
where you last chose one. **Show hidden files** shows the names that start with
a dot, and **New Folder...**, for a place to put a new disk or a folder to share,
makes one. Dropping files on the window still works.

## Quick start

**System 7.1 to Mac OS 8.1?** Start with [Old World Mode](#old-world-mode)
for the ROM, enabler and installation steps.

Here's how to install Mac OS 8.5 to 9.2.2 on a disk image and start it up. (You can do
the same in [the launcher](#opening-blue-from-the-desktop): New Disk... for
the disk, Add CD... for the CD image, then Start.) In the commands below,
`blue` stands for Blue's command:

| You have | Type this for `blue` |
|---|---|
| Blue.app on macOS | `/Applications/Blue.app/Contents/MacOS/blue` |
| An AppImage on Linux | `./Blue-x86_64.AppImage` (or `./Blue-aarch64.AppImage`) |
| Your own build | `build/blue` |

### What you need

- **A Mac OS CD image,** of version 8.5 to 9.2.2 (see
  [Compatibility](#mac-os-versions)): an `.iso`, `.toast`, `.cdr`, `.img`
  or `.dmg` file, or a `.cue` sheet with its `.bin` files (or another kind
  of CD image: see [Images Blue takes](#disks-cds-and-floppies)). Blue
  includes no Apple software, and needs no separate ROM file: it uses the
  "Mac OS ROM" file on the CD. To make an image of a CD you own, use Disk
  Utility on a Mac (File > New Image > Image from the disc, in the "DVD/CD
  master" format, which makes a `.cdr`), or `dd` on Linux.
- **About 2 GB of free space** for the Mac's disk.

### 1. Make a disk

```sh
blue disk create hd.img 2G "Macintosh HD"
```

This makes `hd.img`, a 2 GB disk image holding an empty Mac OS Standard
(HFS) volume called Macintosh HD. On most file systems the file only takes
up the space Mac OS fills. Blue won't overwrite a file that's already
there. With `--hfs+` (`blue disk create --hfs+ hd.img 20G`), the volume is
Mac OS Extended (HFS+) instead, which suits a big disk better and can be
made bigger later (see [Making a disk bigger](#making-a-disk-bigger)).

### 2. Install Mac OS

```sh
blue boot --disk hd.img --cdrom macos.iso --nvram blue.nvram
```

This starts the Mac in a window, running in real time, with the new disk
and the CD attached:

- `--disk hd.img` attaches the disk image, which Mac OS can write to.
- `--cdrom macos.iso` puts the CD image in a CD-ROM drive.
- `--nvram blue.nvram` keeps the Mac's settings in a file (see
  [below](#keeping-your-settings)).

Blue starts up from the first drive that has a System Folder with a "Mac
OS ROM" file in it, in the order you gave them. The new disk is empty, so
the Mac starts up from the CD.

**Most Mac OS CDs:** open "Mac OS Install" on the CD and follow it,
with Macintosh HD as the destination. The installation takes a few
minutes at most.

**Restore CDs,** which install with Apple Software Restore instead:
open Apple Software Restore from the CD's window. Click Switch Disk until
the destination is Macintosh HD, then Restore, and OK. This erases the
disk and copies Mac OS onto it (the disk then takes the restored
system's name). When it's done, click **Quit**, so that the Finder can
set the new disk up.
Drive Setup may open too, and list no drives: that's expected, and you
don't need it.

When the installation is over, choose **Shut Down** from Mac OS's Special
menu. Blue quits when the Mac turns itself off.

### 3. Start up from the disk

```sh
blue boot --disk hd.img --nvram blue.nvram
```

The disk now has a System Folder, so the Mac starts up from it. The first
time, Mac OS Setup Assistant asks a few questions. It can keep one of
your processor's cores busy until setup is complete.

<p align="center">
  <img src="images/blue-window.png" width="600" alt="Mac OS 8.5 Setup Assistant in Blue with the status bar at the bottom">
</p>

You can leave the CD attached if you like: the disk comes first on the
command line, so it stays the startup disk. To start up from the CD instead,
hold **C** as the Mac starts (see [Disks, CDs and floppies](#disks-cds-and-floppies)).

### 4. Install the guest tools

Once the Finder is up, Blue offers to install its guest tools on the
startup disk. Click **Install and Restart**: Mac OS writes the tools into
its Extensions folder and restarts, and from then on the screen follows
the window's size, the clipboard is shared, the scroll wheel scrolls, and
3D games are accelerated. A desktop printer, **Blue Printer**, appears on the
Desktop too (see [Printing](#printing)). See [The guest tools](#the-guest-tools).

### Keeping your settings

`--nvram FILE` keeps the Mac's NVRAM in a file: the settings Mac OS keeps
in parameter RAM, and the startup disk chosen in the Startup Disk control
panel. Without it, the Mac starts each time with blank settings. Use the
same file every time you start a particular Mac, and give each
installation its own. Mac OS 9.1 and later write their settings when they
shut down or restart, so shut down from Mac OS to keep changes.

Blue keeps its own settings in a settings file: your [game controllers'
mappings](#game-controllers), whether sound input is on and whether the right
mouse button is a Control-click (what you choose in its menu), and the machine you start (see [Starting the same machine
each time](#starting-the-same-machine-each-time), below). It's in
`~/Library/Application Support/Blue/settings.ini` on macOS,
`~/.config/blue/settings.ini` on Linux (or in `$XDG_CONFIG_HOME/blue/`),
and `~/config/settings/Blue/settings.ini` on Haiku.
It's plain text, `name = value` lines under a `[section]`, which you can
read and edit (with Blue closed): `[controller]` has the mapping for all
controllers, a line for each button, stick and trigger (`a = Return`,
`lefttrigger = Control-Click`, `rightstickmode = Mouse`), and
`[controller ID]` sections a kind of controller's own, by its SDL GUID;
`[sound]` has `microphone = on` or `off`, `[mouse]` has `right-click = on` or
`off` (the right mouse button as a Control-click, on unless you turn it off),
and `[recent]` the disk, CD and floppy
images and folders you used lately (the newest first: what the file browser's
Recent lists). Blue writes it whole each time something changes, to a new file it then
puts in the old one's place. Runs without a window, in instruction time
or with an input script leave it alone; `--settings FILE` uses another
file (in any run), and `--settings none` none.

### Starting the same machine each time

`--save` keeps the machine an invocation describes, so that later `blue
boot` with no options starts it (the [launcher](#opening-blue-from-the-desktop)
keeps the same machine as you choose it, and starts it with its Start button):

```
build/blue boot --disk hd.img --cdrom macos.iso --ram 256 --nvram blue.nvram --save
build/blue boot                    # the same again: no options
```

What it keeps is what the options say about the Mac and its window: the
drives in order (`--disk`, `--cdrom`, `--cdrom-drive`), the floppies, the
shared folder, `--ram`, `--rom`, `--old-world`, `--enabler`, `--nvram`, `--scale`, `--integer-scale`,
`--no-status-bar`, `--seamless`, `--no-net`, `--no-modem`, `--modem-phonebook`,
`--no-sound` and `--no-gpu`, the `--forward` ports, `--modem-listen`'s port,
`--serial`'s device and the `--usb` devices, with the saved machine's for
whatever the options leave out. Paths are kept whole, from where you were. Options
you give when you start it come first, one by one: `blue boot --ram 64` starts
the saved machine with 64 MB, and `--disk`, `--cdrom` or `--cdrom-drive`
replace all its drives (so does `--floppy` its floppies). An option that
turns something off (`--no-net`) can't turn it back on: `--settings none`
leaves the saved machine out, and so does anything that isn't a window in
real time (a script, `--headless`), as for the rest of the file.

The machine is in the file, which you can edit; the `[machine]`,
`[drives]`, `[display]` and `[network]` sections hold it, and `[sound]`
`output = on` or `off`:

```
[machine]
cpu = g3
ram = 256
nvram = /Users/me/Mac/blue.nvram

[drives]
disk = /Users/me/Mac/hd.img
cdrom = /Users/me/Mac/macos.iso
# (no image: an empty CD-ROM drive)
cdrom =
floppy = /Users/me/Mac/disk1.img
share = /Users/me/Shared

[display]
# auto, or 1 to 4
scale = auto
integer-scale = off
status-bar = on
seamless = off

[network]
net = on
modem = on
# a port the modem answers calls on, [ADDRESS:]PORT
modem-listen = 127.0.0.1:2323
# ports of your computer forwarded to the Mac: tcp or udp, your computer's port, the
# Mac's (this computer only, unless it says an address: 0.0.0.0:8080 is all of them)
forward = tcp 8080 80
forward = udp 0.0.0.0:5000 5000

[serial]
# the serial device, "pty" or "imagewriter"
port = /dev/cu.usbserial-1410

[usb]
# devices of your computer the Mac connects when it starts: VID:PID, or where it's
# plugged in, then, if you like, its name (two at most)
device = 046d:c077 Logitech USB Receiver
```

(Comments go on lines of their own: a `#` after a value is part of it.)
If a drive or folder the file names has gone, Blue says so and stops,
rather than start from another disk; put it back, change the file, or
start with `--settings none`.

**More than one Mac.** The machine above is the one chosen: the one `blue boot`
starts and the launcher and Settings change. The others are each a section
of their own, `[machine NAME]`, with all the lines of the sections above in it
(`sound` for `[sound]`'s `output`), and `name = ...` in `[machine]` names the one
chosen (a Mac without a name is called Mac):

```
[machine]
name = Mac OS 9.2.2
ram = 256
nvram = /Users/me/Mac/9.nvram
# ... [drives] and the rest, as above

[machine Mac OS 8.6]
ram = 64
nvram = /Users/me/Mac/86.nvram
disk = /Users/me/Mac/86.img
cdrom = /Users/me/Mac/8.6.iso
```

`blue boot --machine "Mac OS 8.6"` starts the one of that name (not
case-sensitively), and makes it the one chosen, so that `blue boot` with no
options starts it next. The launcher makes, copies, renames and deletes them (a
machine is only Blue's list of what's in it: its disk images and NVRAM file
are as they were), and gives each new one a Mac OS settings file of its own,
named for it, beside the settings file. A name can't have a `]` or start or end
with a space, and there's room for 16.

## Using Blue

### The window

The window shows the Mac's screen, with Blue's status bar below it. The
Mac runs in real time while the window is open, and rests when Mac OS is
idle.

To finish, shut down from Mac OS (Special > Shut Down): applications get
to save their work, the shared folder's changes are written back, and
Blue quits when the Mac turns itself off.

Closing the window, or quitting Blue (Quit Blue in the menu bar, Quit in
the Dock, or logging out of macOS), asks first while Mac OS is running:

- **Shut Down** (the default, Return) presses the Mac's power key, as
  [Shut down…](#blues-menu-f12) in Blue's menu does: Mac OS asks whether to
  shut down, applications may ask to save their work, and Blue quits when
  the Mac turns itself off.
- **Turn Off** quits at once, like pulling the plug: anything unsaved in
  Mac OS is lost, and a shared folder's changes aren't written back. NVRAM
  is kept.
- **Cancel** (Esc) goes back to the Mac.

Asking again while Blue is asking changes nothing: choose Turn Off to
quit at once. Before Mac OS has started up (until the Finder is up),
there's nothing to lose, and Blue quits straight away. Interrupting Blue
in its terminal (Control-C) still stops it at once.

### Blue's menu (F12)

<p align="center">
  <img src="images/menu.png" width="480" alt="Blue's pause menu, with Resume, Screenshot and Settings at the top, display and device controls in the middle and power controls below">
</p>

Press **F12** to open Blue's menu. The Mac pauses while the menu is open;
F12 resumes the Mac. Esc backs out of a dialog or submenu, then resumes
the Mac from the main menu.

In a window too short for the whole menu, it scrolls: a scroll bar, as Mac OS
8's, appears down its right edge (its arrows scroll a line, the trough a page,
and you can drag the thumb), and the mouse wheel and the keyboard's arrows
scroll it too. A menu that fits has no scroll bar, and the same goes for
every other box of Blue's that is taller than the window, such as Settings.

- **Resume** closes the menu.
- **CPU Throttle** defaults to **Unlimited**. Choose a 68k preset (8–40 MHz)
  or a PowerPC preset (60 MHz–1 GHz) for games that run too fast. Each preset
  limits both 68k and native PowerPC apps. Startup and Finder stay uncapped.
  Speeds are approximate; the selected G3 or G4 processor stays the same.
  For MacNinja 3.0, try 8 MHz with **Karate Options → Speed → Mac II**.
  F12 changes the speed until restart. **Mac & Startup** saves it per Mac
  (`cpu-throttle` in MHz under `[machine]`, or `0` for Unlimited).
  Blue imports previously enabled 68k limits as the corresponding CPU preset.
- **Settings…** opens the [launcher's pages](#opening-blue-from-the-desktop)
  for the Mac that's running, to change its drives, memory, files and the rest
  (see [Changing the Mac's settings](#changing-the-macs-settings)).
- **About Blue…** shows the version, website, source, licence and credits.
- **Install Guest Tools…** offers the [guest tools](#the-guest-tools)
  again, whenever there's something to install.
- **The drives:** each floppy and CD-ROM drive shows what's in it, with
  **Eject** and **Insert…** buttons (see
  [Disks, CDs and floppies](#disks-cds-and-floppies)).
- **Refresh Folder** brings changes across with the
  [shared folder](#the-shared-folder) now: Mac OS puts its disk away, what
  Mac OS changed goes to your folder, and the disk comes back with what's
  in your folder. The menu says when the folder has changed on your
  computer.
- **Screenshot** saves the Mac's screen as a PNG on your Desktop.
- **Fullscreen** fills your display with the Mac.
- **Seamless mode** floats Mac OS's windows over your desktop, with the
  Finder's backdrop cut out and clicks passing through to your other
  applications (once the Finder and Blue Enhancements are running; see
  [Seamless mode](#seamless-mode)). While it's active, **Show Mac Desktop**
  shows the Mac's desktop and icons in place.
- **Scale** sets how big the Mac's pixels are (see
  [Screen size and scale](#screen-size-and-scale)).
- **Capture the mouse** sets whether the mouse is captured while Mac OS
  hides its pointer, as games do (see [Keyboard and mouse](#keyboard-and-mouse)).
- **USB Devices…** shows how many devices are connected. Open it to
  connect or disconnect a device for this run. For automatic connections
  use **Settings > USB & Serial**.
- **Controllers…** lists connected controllers and lets you switch them
  on or off and edit their [mappings](#game-controllers).
- **Hang Up** appears during a [modem](#the-modem) call.
- **Microphone** shows whether Mac OS is using your microphone. Turn it
  off to record silence. Blue remembers the choice for all Macs.
- **Shut Down…** asks Mac OS to shut down, letting applications offer to
  save your work. **Restart…** and **Turn Off…** are for an unresponsive
  Mac. Both ask for confirmation because unsaved work will be lost.
  Return or Esc cancels the confirmation.

While the menu is open, the Mac's clock stops, so it's behind by that
much afterwards.

### Changing the Mac's settings

**Settings…** in [Blue's menu](#blues-menu-f12) shows the same pages as
[the launcher](#opening-blue-from-the-desktop) (the Mac's drives, its settings,
its files and its devices), for the Mac that's running.

<p align="center">
  <img src="images/settings.png" width="680" alt="Mac & Startup: selecting a G4 with 256 MB enables Restart Now and Shut Down and Apply">
</p>

The window's **Scale**, **Whole-number scaling only**, **Seamless mode** and
**Status bar** change as you choose them, and so do **Right button as a Control-click**,
**Sound input from the microphone** (they're Blue's, the same for every Mac, and
kept as you choose them), the **ports forwarded** to the Mac and the
**USB devices** it connects (USB & Serial). The rest are the Mac's own, and
take effect when it starts again: its processor, memory, disks, CDs, floppies and shared
folder, its ROM and NVRAM files (Mac & Startup), serial port,
the network and modem (and the port the modem answers on), sound, 3D, and
whether Mac OS's own settings are kept.
Choosing one of them turns on two buttons, with what the Mac would start up
from above them:

- **Shut Down and Apply** (recommended) presses the Mac's power key, as Shut Down… does,
  and Mac OS asks whether to. When it has shut down, the Mac starts again with
  what you chose. (If you cancel Mac OS's question, the Mac goes on, and the
  box says that it will still start again when Mac OS next shuts down, unless
  you take back what you chose.)
- **Restart Now…** asks for confirmation, then resets the Mac with your
  changes. Unsaved work is lost.

Both are off while there's nothing to apply, or when what you chose can't
start, as in the launcher: an image that isn't there, or no Mac OS ROM file on
the drives. Done goes back to the menu, with the choices still made, and
they're applied by either button later, or not at all (the Mac goes on as it
was).

With more than one Mac [in the settings file](#starting-the-same-machine-each-time),
Settings says at its top right which this one is; the Mac to start is chosen before
it starts, in the launcher (or with `--machine`), not here.

Where the choices are kept depends on how the Mac was started. If it's the
machine in [Blue's settings file](#keeping-your-settings) (started from the
launcher, or by `blue boot` with no options that say what the Mac is, or
with `--save`), they're kept there as you choose them, as the launcher keeps
them. If it was started with options (`--disk`, `--ram`, `--scale` and the
like: [every one that says what the Mac or its window is](#starting-the-same-machine-each-time)),
the box says "This run only": what you choose changes this run, which Apply
restarts, and the saved machine stays as it was.

A run without a window, in instruction time, or with an input script has no
Settings.

### PowerPC G4 and AltiVec

In **Mac & Startup → Processor**, choose **G4 (7400, AltiVec)** to run
software that uses the G4's vector instructions. Blue remembers this choice
for each Mac. If the Mac is running, use **F12 → Settings → Mac & Startup**
and choose **Shut Down and Apply** after saving your work.

Some apps detect AltiVec automatically. Others have a switch, such as the
File menu in [AltiVec Fractal Carbon](software.md#altivec-fractal-carbon).
On retail Mac OS 8.5, AltiVec code runs but apps that check processor
features may miss it. Try Mac OS 8.6 or later if the option stays greyed out.

From the command line, use `blue boot --cpu g4` or set `cpu = g4` under
`[machine]` in the settings file. Choose **G3 (750)** or `--cpu g3` to
return to the default.

### The status bar

The status bar has a light for each of the Mac's parts, and what each is
doing:

- **CPU** glows green as the Mac works and soft blue while it rests, and
  shows the Mac's speed, as the clock rate of a G3 that would keep up.
- **Disk**, **CD-ROM** and **Floppy** light up as they read (green) and
  write (amber), with how many bytes a second they move.
- **Network** lights up as the Mac sends and receives, in bits a second.
- **Microphone** appears, lit amber, only while Blue has your microphone
  open for Mac OS.

A dimmed light means there's no such device, and "F12: menu" on the
right is a reminder of where the menu is. `--no-status-bar` starts
without the status bar; **Settings > Display > Status bar** brings it back.

### The guest tools

Blue offers the full set on Mac OS 8.5 to 9.2.2. In [Old World Mode](#old-world-mode),
Blue offers **Blue Enhancements** and **Blue Game Controllers**. It adds
**Blue 3D Engine** from System 7.1.2 and **Blue Pippin Library** from
System 7.5.3. On retail Mac OS 8.1 it can also set up
[Blue Printer](#printing). We've tested clipboard text in both
directions, Finder scrolling and seamless mode on System 7.1.2, System 7.5.3
and retail Mac OS 8.1, and automatic resolution changes on System 7.1.2,
7.5.3 and 8.1.

| Guest tool | What it does |
|---|---|
| Blue Enhancements | The screen follows the window's size, the clipboard is shared with your computer, the scroll wheel scrolls the window under the pointer, and seamless mode gets a **Go** menu in the Finder. |
| Blue 3D Engine | Accelerates QuickDraw 3D and RAVE games, which see an ATI Rage 128. |
| Blue OpenGL Library, Memory and Utility | OpenGL for Mac OS 9 games, drawn on your GPU. |
| Blue Pippin Library | Lets Bandai Pippin titles run, and game controllers play them as the Pippin's AppleJack (see [Pippin titles](#pippin-titles)). |
| Blue Game Controllers | Game controllers in games that use InputSprocket, as themselves, set up in each game's own controls dialog (see [Game controllers](#game-controllers)). |
| Blue Printer | Not a tool but a desktop printer, put on the Desktop with them: printing from Mac OS to Blue's printer (see [Printing](#printing)). |

When the Finder is up and a tool is missing, or comes from another
version of Blue, Blue offers to install them, over the Mac's screen:

<p align="center">
  <img src="images/guest-tools-offer.png" width="540" alt="Blue's offer: Blue's guest tools aren't installed on Macintosh HD. They make the screen follow the window, share the clipboard and accelerate 3D. Buttons: Don't Ask Again, Not Now, Install and Restart">
</p>

- **Install and Restart** (or **Update and Restart**) writes the tools
  into the System Folder's Extensions folder and restarts Mac OS, as
  **Special > Restart** does. On 8.1 with LaserWriter 8 and Desktop Printer
  Spooler, and on 8.5 and later, it also puts **Blue Printer** on
  the Desktop unless something of that name is there. Applications may ask to
  save their work first. CDs and floppies stay in their drives.
- **Not Now** leaves them for now: Blue asks again the next time Mac OS
  starts up.
- **Don't Ask Again** stops the offer for that disk. Blue remembers it in
  a "Blue Preferences" file in the disk's Preferences folder; Install
  Guest Tools… in Blue's menu still offers them.

Mac OS 9 comes with OpenGL libraries of Apple's under the same names, so
when Blue's are installed, Apple's move to Extensions (Disabled). If you
delete Blue's later, Blue offers to put Apple's back.

Blue doesn't offer the tools when the startup disk is a CD, or can't be
written. To install them by hand instead, make a disk of them with
`blue tools create tools.img`, attach it with `--cdrom tools.img`, drag
its files onto the System Folder, and restart. In Old World Mode, copy only
the tools listed above for your version. Leave out Blue's OpenGL libraries.

### Screen size and scale

With Blue Enhancements installed on System 7.1.2, System 7.5.3 or Mac OS
8.1 and later, the Mac's screen follows the window: resize the window, or
make it full screen, and Mac OS changes its resolution to fill it once you
let go. On other releases or without Blue Enhancements, the screen keeps
the resolution chosen in Mac OS and the window scales it to fit.

The **scale** is how many of your display's pixels make one of the Mac's,
from 1 to 4. **Auto**, the default, makes Mac OS about as big on your
display as on a 1999 Mac's screen (about 80 pixels to the inch), from
your display's size and resolution: 1× on a typical 27-inch 1440p
display, 2× on a 4K one, 3× on a 5K iMac or a 14-inch MacBook Pro. If
Mac OS looks too small or too big, choose another scale in the menu, or
start with `--scale 2` (or `auto`, `1`, `3`, `4`). `--integer-scale` keeps
the picture crisp, with a border if need be, where the window would
otherwise scale the screen by a fraction.

### Seamless mode

With Blue Enhancements installed, **Seamless mode** (in Blue's menu, the
launcher's Display page, `[display] seamless = on`, or `blue boot --seamless`)
sizes the Mac's screen to your display's usable work area and cuts out the
Finder's desktop backdrop so Classic Mac OS windows float alongside your host
windows, with clicks outside them passing straight through to your desktop.
On systems with a fixed resolution, the Mac's windows share a scaled work
area with the proportions of the Mac's screen.

- **The Mac's menu bar** shows at the top of the work area while Blue is the
  active application, and hides when you click a host window so only the Mac's
  windows remain on screen; clicking any Mac window (or Blue in the Dock or
  taskbar) brings the menu bar back.
- **Reaching disks and the Trash:** because the desktop icons are hidden with
  the backdrop, Blue Enhancements adds a **Go** menu to the Finder's menu bar
  listing every mounted disk, CD-ROM and shared folder, plus the Trash, and
  opens the startup disk automatically when you switch to the Finder with no
  windows open. Choosing **Show Mac Desktop** in Blue's menu (F12) reveals the
  Mac's full desktop and icons in place whenever you want them.
- **Full-screen games:** if a game hides the menu bar, captures the mouse or
  opens a full-screen 3D context, Seamless mode steps aside into a normal
  window until you quit the game.

### Keyboard and mouse

| Mac key | On a Mac keyboard | On a PC keyboard |
|---|---|---|
| Command (⌘) | Command | Windows or Super |
| Option (⌥) | Option | Alt |
| Control | Control | Ctrl |

For a PC keyboard, turn on **Swap Option and Command** under **Input**
in the launcher or in **F12 → Settings**. Left Alt becomes left Command
and left Windows (Super) becomes left Option. The right pair swaps the
same way. For example, Alt-Q sends Command-Q to the Mac. Both Command
keys act as one until you release both; each Option releases separately.
The setting starts off and is saved per Mac. If any of these four keys
are down when you change it, release them all to use the new mapping.

**Keyboard**, also under **Input**, is the Apple keyboard Mac OS finds as
it starts up. It's saved per Mac, and a change takes effect after a restart:

| Keyboard | Choose it for |
|---|---|
| US (ANSI) - Apple Extended Keyboard | US keyboards (the default) |
| US (ANSI) - Apple Standard Keyboard | the same, without the extended keyboard's identity |
| International (ISO) - Extended | keyboards with an extra key next to the left Shift, as most European ones have |
| International (ISO) - Standard | the same, without the extended keyboard's identity |

If that extra key and the one left of 1 type each other's characters (`<`
and `^` on a German keyboard), choose an International one. The keyboard
layout itself is still chosen in Mac OS's Keyboard control panel. All of
your keyboard's keys work with every choice.

Blue's shortcuts still use the physical keys: Ctrl+Alt releases the mouse,
and text fields and the macOS launcher keep their usual shortcuts. The
host can still intercept combinations such as Alt-Tab or Command-Tab.

Command-key shortcuts go to Mac OS, as on a Mac: Command-Q quits the Mac
OS application in front, Command-W closes its window, and so on. Blue
takes none of them, on macOS too: its menu bar has just About Blue, Hide
Blue and Quit Blue, without shortcuts. (macOS keeps a few for itself,
such as Command-Tab, Command-Space and its screenshot keys.) F12 is
Blue's: it opens the menu, and Mac OS never sees it. (On a Mac laptop,
you may need to hold fn as you press F12.)

The Mac has a one-button mouse: the left button is its button, and the
right button Control-clicks, for contextual menus. If you'd rather it did
nothing (a mouse that's hard to hold without pressing it, say, or a program
that does its own thing with Control-click), turn off **Right button as a
Control-click** under **Input** in Settings (F12) or the launcher: Blue
remembers that, or start with `--no-right-click`. Mac OS 8 and 9 didn't
know scroll wheels, so with Blue Enhancements (one of the
[guest tools](#the-guest-tools)) the wheel, and a trackpad's two-finger
scrolling, scroll as the tools of the time made them: the window under
the pointer, in the application in front, scrolls by its scroll bar, as
clicks on the scroll bar's arrows would scroll it, a line for each step
of the wheel (sideways too). Where there's no scroll bar under the
pointer (the desktop, a game), and without Blue Enhancements, the wheel
presses the arrow keys instead, a press for each line. In a game that has
the mouse (below), the right button is the Mac's second button and the wheel
turns the USB mouse's wheel.

The Mac's pointer follows yours. When Mac OS hides its pointer for a
moment, as games do, Blue captures the mouse, so that its movements go to
the game; the window's title says so. Press **Control-Option**
(Ctrl+Alt) to get your pointer back, and click in the window to capture
it again. Capture the mouse in the menu turns this off.

### Game controllers

Game controllers (Xbox, PlayStation, Switch and other pads SDL knows,
several at once, plugged in and out as you like) work in the window, as
the Mac's keyboard and mouse. Their buttons are known by where they sit:
A is the bottom face button, B the right one, X the left and Y the top,
whatever the pad's labels say.

| On the pad | In Mac OS |
|---|---|
| D-pad, left stick | The arrow keys |
| A | Return |
| B | Command-period (Cancel) |
| X | Space |
| Y | Tab |
| Start | Esc |
| Back (Select, View, Minus) | Command, held |
| Left and right shoulder | Shift and Option, held |
| Right stick | Moves the mouse (pressed: clicks) |
| Right trigger | Clicks |
| Left trigger | Control-clicks (a contextual menu) |

That's Blue's mapping, and you can change it: **Controllers…**
in Blue's menu (F12) shows what each button, stick and
trigger does, for all controllers, or for a kind of controller plugged
in, which can have a mapping of its own. Click one to choose a key
(**Press a Key…**, then the key, with Command, Shift, Option or Control
held for a key with modifiers; a modifier alone is held as long as the
button is), a click (with modifiers too), a double-click, **Click Lock**
(the mouse button stays down until pressed again) or nothing; each stick
is either the mouse or four keys of its own. **Restore Defaults** puts
Blue's mapping back. Blue keeps your mappings between runs, in its
[settings file](#keeping-your-settings).

While a [Pippin title](#pippin-titles) runs in front, the pad is the
Pippin's AppleJack controller instead, and the title's own mapping of its
buttons applies, as on a Pippin: the D-pad and left stick are its D-pad;
A, B, X and Y its red, green, yellow and blue buttons; the shoulders and
triggers its left and right fire buttons; Back, Guide (Home, PS) and
Start its three buttons below; and the right stick its trackball. With
two pads plugged in, the title has two AppleJacks, as a Pippin with two
controllers had: the second pad is the second, for titles that play two
on one Pippin. Your own mappings are for Mac OS, not for Pippin titles,
which have theirs.

**Blue Game Controllers** comes with the [guest tools](#the-guest-tools)
on every supported system. From System 7.5.3, install a compatible version
of Apple's InputSprocket, often supplied with the game. Without it the
driver stays idle. Keyboard and mouse mappings also work on System 7.1.2.

With InputSprocket, games see each pad as a separate controller. The game sets it
up as it would a joystick: shooters move and slide with the left stick,
turn and look with the right (as with the mouse), fire with the right
trigger and jump with A, and the game's own controls dialog (often under
Options) shows the pad, its buttons, sticks
and triggers by name, to change what each does; the game keeps your
choices. While the game is in front, the controls it uses do only that;
the rest keep the mapping above, so Start is still Esc, for its menus.
InputSprocket itself is Apple's, not Blue's: games that use it come with
it, to install with them.

**Controllers** in Blue's menu (F12) lists the pads connected and which
mapping they follow, and lets you turn them off or change Blue's mapping
(not a Pippin title's, nor a game's own InputSprocket controls). A pad's
input reaches Blue only
while its window is in front. How it all works is in
[docs/input.md](input.md).

### Copy and paste

With Blue Enhancements, the clipboard is shared both ways: text you copy
in Mac OS can be pasted on your computer, and text you copy on your
computer is what Command-V pastes in Mac OS. Only text is shared, not
styles or pictures, up to 4 MB. Characters that Mac OS's own character set
lacks reach Mac OS 9's Unicode-aware applications as they are, and
others as the closest match (½ as "1/2", for example) or "?".

### Disks, CDs and floppies

The Mac has eight slots for any mix of disks and CD-ROM drives, plus a
separate floppy drive. A shared folder and a temporary startup floppy each
take one of the eight slots.

| Option | Gives the Mac |
|---|---|
| `--disk FILE` | A disk. Mac OS can write to it if you can write to the file (and it isn't a compressed image). |
| `--cdrom FILE` | A CD-ROM drive, with that disc in it (read-only). |
| `--floppy FILE` | The floppy drive, with that disk in it. |
| `--boot-floppy` | In Old World Mode, start from a temporary copy of the first System 7 floppy. |

Normally a window gets a floppy drive and, if a slot is available, a CD-ROM
drive. In [Old World Mode](#old-world-mode), add the drives you need before
startup. Use `--floppy-drive` or `--cdrom-drive` for an empty drive. Blue
tries disks and CDs in the order you give them unless you select floppy startup.

**Starting from a floppy:** In Old World Mode, choose the patched ROM and
matching enabler, add the boot image first under **Drives > Floppy disks**,
then select **Start from a temporary copy of the first floppy**. Leave one
of the eight disk slots free. **Save your work on a different disk:** the
startup copy can't be ejected and disappears on restart or quit. The source
image stays unchanged. Additional floppies use the ordinary removable drive.
Turn the option off to start from a hard disk or CD again.

**Putting a disc in:** drop its image on the window, or click Insert… for
a drive in Blue's menu and choose it. A floppy-sized image (2880K or
smaller) goes in the floppy drive, and anything else in a CD-ROM drive.
Mac OS sees it go in as on a real Mac, so an installer waiting for its
next disc carries on.

**Several floppies:** give `--floppy` once for each disk of a set. The
first is in the drive at startup, and each time Mac OS ejects one, the
next goes in a moment later, so a multi-disk installer just carries on.
The menu shows what's still to come.

**Ejecting:** eject discs from Mac OS, as on any Mac: drag a disc to the
Trash, or select it and choose Put Away from the File menu or Eject from
the Special menu. Blue's menu can only eject a disc that Mac OS isn't
using. Discs and floppies stay in their drives when Mac OS restarts, as
in a real iMac.

**The startup disk:** Mac OS 9.1 and later choose it in the Startup Disk
control panel, as on a real Mac; keep NVRAM with `--nvram` so the choice
lasts. Mac OS 8.5 and 8.6 start up from the first drive with a System
Folder, and their Startup Disk lists only the current one. A CD you put
in while the Mac is running is never the startup disk.

**Holding C:** to start up from a CD whatever the startup disk is, as on a
real Mac, hold **C** as the Mac starts: restart it (Special > Restart, or
Restart from the power key's box) and keep C down, or hold C as Blue's window
opens. Blue looks for C for the first few seconds after the window opens or
the Mac restarts (pressing it later does nothing), and starts up from the first
CD with a System Folder that has a Mac OS ROM file; a disc you put in from
Blue's menu counts, at a restart. If C can't be honoured, because no CD can
start the Mac, or because the Mac starts from a ROM file you chose (`--rom`, or
Mac & Startup > Advanced in the launcher) and not from a disk, Blue says so in an alert on its
window (and in the terminal) and starts up as usual. C isn't remembered: the
next restart without it goes back to the usual startup disk. (In an input
script, `key 8 down` holds C for the next restart.)

**Images Blue takes:**

- **CDs:** `.iso`, `.toast`, `.cdr` and `.img` files (raw images of HFS or
  ISO 9660 discs); compressed Mac images (below); and images with tracks,
  for audio CDs and games' soundtracks:
  - cue sheets: a `.cue` file with its `.bin`, WAVE, AIFF, FLAC, MP3 or Ogg
    Vorbis tracks (audio at 44.1 kHz, the compressed kinds decoded as they
    play);
  - Nero's `.nrg`, Alcohol 120%'s `.mds` (with its `.mdf`), CloneCD's `.ccd`
    (with its `.img` and `.sub`), and MAME's `.chd`.

  Give Blue the `.cue`, `.mds` or `.ccd` file; if you give it the `.bin`,
  `.mdf` or `.img` instead, it finds the other beside it. `blue disk toc
  FILE` lists a disc's tracks.
- **Compressed Mac images:** `.dmg` files (UDIF: zlib, bzip2, ADC, LZFSE
  or LZMA, and the early ones Disk Copy 6.3 made, which macOS calls
  corrupt) and Disk Copy 6's `.img` (NDIF), whose resource fork must have
  come with it: in MacBinary (`.bin`), an AppleDouble `._` file beside
  it, or on a Mac's own disk. They're read-only, and unpacked a piece at a
  time as Mac OS reads them. They go in a CD-ROM drive, or in the floppy
  drive if they're of a floppy's size, or attach as a locked `--disk`.
- **Floppies:** raw images of 400K, 720K, 800K, 1440K and 2880K disks
  (`.img`, `.dsk`, `.ima`, `.flp`), Disk Copy 4.2 images (`.image`), and
  compressed images of those sizes (read-only). Convert other kinds first,
  with Disk Copy in Mac OS or a tool on your computer. `blue disk create
  blank.img 1440K "Untitled"` makes a blank, formatted floppy.
- **Disks:** raw disk images, with an Apple partition map or a bare
  volume, as `blue disk create` makes (or a GUID partition table, whose
  HFS+ partitions Mac OS sees), and compressed ones, read-only.

Blue tells these apart by what's in them, not by their names, and says
what an image is when it can't use it (encrypted, a ZIP or 7-Zip archive,
an audio file at another rate, a DVD's image, and so on).

Mac OS writes to a disk as soon as it mounts it. To keep a floppy or disk
image as it is, lock it in the Finder, or make the file read-only: Mac OS
then shows the disk as locked.

#### Making a disk bigger

A disk can be up to 128 GB, as big as an ATA drive of Mac OS 9's day could
be (28-bit block addresses). New Disk... in the launcher offers two formats:
**Mac OS Extended** (HFS+, the default) and **Mac OS Standard** (HFS). HFS
has at most 65,535 allocation blocks, so on a big disk every file takes a
lot of room (32 KB each on a 2 GB disk, 2 MB on a 128 GB one), and an HFS
volume can't be made bigger.

To make a disk bigger, click its Resize... in the launcher (or in Settings,
for a disk the running Mac doesn't have), or type `blue disk resize hd.img
40G`. Blue makes the image bigger and its HFS+ volume with it, and Mac OS
sees the room the next time it starts. The volume fills the image, or the
last partition of an Apple partition map (Apple_Free partitions after it
go). Disks can't be made smaller. Blue says why it can't resize these: an
HFS volume, an HFS+ volume inside an HFS wrapper Mac OS made (with its
Erase Disk and Drive Setup), a journaled one (Mac OS X's), one that wasn't
put away cleanly, a compressed image, and one with a GUID partition table.

#### Starting up from a Mac OS Extended disk

Mac OS 9 needs a small HFS volume around the HFS+ volume to start up.
Blue creates this **HFS wrapper** automatically. When you start from the
install CD, Blue uses resources from the CD's System file to prepare the
new disk for the installer's disk check. After installation, Blue updates
the wrapper from the disk's own System Folder the next time the Mac starts.

Mac OS 9 can use a bare HFS+ volume for files, but can't start up from it.

### The shared folder

```sh
blue boot --disk hd.img --share ~/Mac --nvram blue.nvram
```

`--share FOLDER` shows a folder on your computer to Mac OS as a disk of
its own, named after the folder. It's the easiest way to move files
between your computer and the Mac: put a downloaded program in the
folder, and install it from the disk in Mac OS.

Changes cross over each time Mac OS puts the disk away:

- **Put the disk away in Mac OS** (drag it to the Trash, or select it and
  choose Put Away or Special > Eject): what Mac OS changed on it is
  written back to the folder there and then, and a moment later the disk
  comes back, with what's in the folder now, files you added on your
  computer included.
- **Refresh Folder** in [Blue's menu](#blues-menu-f12) (F12) does the same
  without your putting the disk away: Mac OS puts it away, and it comes
  back. It's disabled while Mac OS has files open on the disk (quit the
  programs using them first), and the menu says when the folder has
  changed on your computer.
- **Shut down** from Mac OS, and what Mac OS changed is written back as
  Blue quits. If Blue stops without that, because you chose Turn Off (in
  Blue's menu, or when it asked as you quit), nothing is written back, and
  anything that had changed is kept as a disk image in the folder's
  `.blue-recovery` folder instead.

Blue never destroys your files: a file that Mac OS deleted or replaced is
moved to `.blue-recovery` inside the folder, under the date and time, and
if a file changed on both sides, Mac OS's version is kept beside yours as
`name (Mac OS).ext`. Blue lists what it wrote back.

Resource forks and Finder information (type and creator) are kept: on
macOS in the files themselves, and on Linux in AppleDouble `._name`
files. Files without them get a type from their extension. Files whose
names start with a dot, links to folders and files larger than 2 GB are
left out, and long names are shortened, as Mac OS 9 shortens them. More
in [docs/shared-folder.md](shared-folder.md).

### Networking

**System 7.1.2:** Blue supplies the classic Ethernet driver. Install your
own **MacTCP** in `System Folder:Control Panels` and restart. Select
**Ethernet Built-In** and **More… > Manually**. For Blue's NAT, use
`10.0.2.15`, subnet mask `255.255.255.0`, gateway `10.0.2.2` and DNS
`10.0.2.3`. MacTCP's server option predates DHCP. For AppleTalk over
Ethernet, install **EtherTalk Phase 2** separately and choose **EtherTalk
Alternative** in Network. Other port selections can prevent startup. See
[Old World Mode Ethernet](devices.md#old-world-mode-ethernet) for
tested versions, where to find them and setup details.

**System 7.5.3 and Mac OS 8.1:** In Old World Mode, open **TCP/IP**,
make it active, select **Alternate Ethernet** and choose **Using DHCP Server**.
To get an address immediately, choose **Edit > User Mode > Advanced**, open
**Options**, clear **Load only when needed**, then close and save. Reopen
TCP/IP to check the address.

In a window, the Mac's built-in Ethernet reaches the internet through
your computer's connection. With Open Transport, Mac OS gets its address by DHCP, so TCP/IP
works as soon as it's turned on. On Mac OS 8.5, it starts out inactive:
open the TCP/IP control panel, click Yes to make it active, then close the
panel and save.

The Mac can connect out, and only IP gets through: AppleTalk and file sharing
between Macs don't. Browsers of the time can't open most of today's secure
(HTTPS) sites, though plain HTTP sites work. `--no-net` leaves the Ethernet
unplugged.

Mac OS sees your computer as 10.0.2.2, and the Mac as 10.0.2.15; DNS is
10.0.2.3, and answers with your computer's.

**Letting something connect to the Mac,** so that Mac OS can serve (a web
server, FTP, file sharing over IP, a game's host), is done by forwarding a port
of your computer to one of the Mac's: a connection to it goes on to the Mac. Add
them on the launcher's or Settings' [Network](#devices) page, or give `--forward`
for each:

```
build/blue boot --forward tcp:8080:80            # http://localhost:8080 reaches the Mac's web server
build/blue boot --forward udp:0.0.0.0:5000:5000  # every computer on your network may send to it
```

A forward is `tcp` or `udp`, then your computer's port, then the Mac's (and an
address before the host's port, if it isn't this computer only: `0.0.0.0` is all of
them, so that other computers on your network can connect, as your firewall
allows). A port of your computer below 1024 needs an administrator to listen on it
(on macOS only for this computer alone: for `0.0.0.0` anyone may; on Linux for
both, as a rule), so forward from 1024 up (8080 to the Mac's 80); Blue says so
when you add one. A port something is using already isn't forwarded either, and
what Settings chose stays chosen. There are 16 at most. They're kept with the machine (`[network]`'s
`forward` lines, below) and are there in real time only, as the network is.
In Settings, adding or removing one takes effect at once, without a restart.

Blue's network uses libslirp, which Blue.app and the AppImages carry. A
build of your own needs it installed (see
[Building from source](#building-from-source)).

### Printing

Blue saves print jobs from System 7 and Mac OS 8.1 to 9.2.2 as PDFs. On
macOS your computer's own print dialog opens, where you choose a
printer, or **PDF ▸ Save as PDF**. Each job is kept, as PostScript and as a PDF,
in the `Prints` folder beside Blue's settings file (`~/Library/Application
Support/Blue/Prints` on macOS, `~/.config/blue/Prints` on Linux), named by
date, time and the document's name: `2026-11-30 18.56.55 Letter.pdf`.

#### System 7 printing

**Experimental.** Blue can act as an ImageWriter connected to the Mac's
printer port. It works offline and uses the serial port in place of any
other device you might have connected there.

1. In Blue, open **USB & Serial → Serial port on → Choose…** and select
   **ImageWriter to PDF (System 7)**. Start or restart the Mac. From the
   command line, use `--serial imagewriter`.
2. In **Chooser**, select **ImageWriter** and the **printer port**. If the
   driver is missing, install it from your System 7 media. On 7.5.3, set
   **AppleTalk** to **Inactive**, close Chooser and restart to free the port.
3. Save your document. Choose **File → Print**, **Faster** or **Best**
   quality and **Automatic** paper feed. Best gives sharper text. The PDF
   contains an image of the printed dots, so the text isn't searchable.

We tested black-and-white US Letter output. Draft, colour and hand feed
are unsupported. **The original SimpleText on 7.1.2 crashes during printing.**
SimpleText from 7.5.3 worked with the original ImageWriter driver on both systems.

#### Mac OS 8.1 to 9.2.2 printing

Blue provides an LPR printer on the Mac's network at `10.0.2.5`, queue
`blue`. The [guest tools](#the-guest-tools) put a
desktop printer, **Blue Printer**, on the Desktop with them: select its icon and
choose **Set Default Printer** from the Finder's Printing menu (⌘L). Then **Print**
from any program, or drop a document on the icon. It's LaserWriter 8's, for
Mac OS 8.1 to 9.2.2. On 8.1, first [set up TCP/IP](#networking) and make
sure LaserWriter 8 and Desktop Printer Spooler are in Extensions. Blue puts
the printer there whenever it installs or updates the tools
(one of the same name that's there already is left as it is); if you delete it
meanwhile, make one yourself, as below.

To make one yourself instead (nothing needs installing in the Mac; tried with
Mac OS 8.5, 8.6 and 9.2.2, where Desktop Printer Utility is in Apple Extras,
Apple LaserWriter Software on 8 and in Applications (Mac OS 9), Utilities on 9):

1. Open **Desktop Printer Utility**, choose **LaserWriter 8** and
   **Printer (LPR)**, and click OK.
2. Under **LPR Printer Selection** (**Internet Printer** on 8.5), click
   **Change...**, give the address `10.0.2.5` and the queue `blue`, and click OK.
3. Leave the PostScript Printer Description at Generic, or **Change...** it to
   a LaserWriter's. Click **Create...** (or save it, ⌘S), name it, and quit.
4. Select its icon on the desktop and choose **Set Default Printer** from the
   Finder's Printing menu. Then **Print** from any program, or drop a document
   on the icon.

#### PDF conversion

LaserWriter 8 sends PostScript directly. For ImageWriter, Blue converts the
printed dots to PostScript first. **Ghostscript** makes the PDF: Blue.app and the AppImages carry one, which
Blue runs as a program of its own. (A Blue built from source has none: `make
ghostscript` builds the same one beside it, in `build/ghostscript/gs`, or it uses
the `gs` that's installed, `brew install ghostscript` or your Linux's package, or
the program `BLUE_GHOSTSCRIPT` names, which takes the place of Blue's own too.
A Ghostscript installed after Blue started is found by the next job.) On macOS the
PDF goes to your print dialog, a sheet on Blue's window, and the dialog's
printers, copies, Preview and Save as PDF are yours; elsewhere it's opened in
your PDF viewer, where you print it as you would any PDF. With no Ghostscript,
or one that fails, the `.ps` file stays in `Prints` and Blue says so in an alert on
its window (macOS) and in the terminal. `blue ps2pdf
IN.ps OUT.pdf` makes a PDF as the printer does, to see what it makes of a file.

A job counts as printed once all of it has come. An LPR connection that goes quiet
for 30 seconds in the middle of one is dropped, and its pieces are removed. More
in [docs/printing.md](printing.md).

### The modem

The iMac's built-in 56K modem is there too, as Mac OS's Internal Modem,
with its modem script already chosen in the Modem control panel. Rather
than a phone line, its calls go over the internet: dial a host and port
and it connects there, answering `CONNECT 56000`, as the modems of DOSBox
and 86Box do. Programs that use a modem (terminal programs, Remote Access,
games with a modem link) use it as they would on the iMac.

- **BBSes:** many still run, reached by telnet. In a terminal program such
  as ZTerm, type `ATDT bbs.example.com` (port 23, telnet's) or `ATDT
  bbs.example.com:2323`. The modem speaks telnet to port 23 and to any far
  end that opens with telnet's negotiation, as BBSes do, so the BBS sees a
  telnet client. `+++` with a second's pause either side returns to the
  modem's commands; `ATH` hangs up.
- **Calling another Blue:** start one with `--modem-listen 2323`. A call to
  it (`ATDT 127.0.0.1:2323` from another Blue on the same computer, or
  `ATDT` the first computer's address from another) rings there (`RING`):
  answer with `ATA`, or type `ATS0=1` beforehand to answer at the first
  ring. Over the internet, the computer listening needs that port open in
  its router; `--modem-listen 127.0.0.1:2323` takes calls from your own
  computer only. The port can be kept with the Mac, in its
  [Modem](#devices) page (**Incoming calls on**), and takes effect when the Mac starts.
- **The phonebook,** for programs that only dial digits: `--modem-phonebook
  FILE` names a text file of numbers, one a line, such as `5551234
  bbs.example.com:2323` (add `telnet` or `raw` after it if Blue shouldn't
  guess). Dialling 555-1234 then calls that host.
- **Remote Access** dials the same way, to a PPP server of your own: type
  the host and port as its number.

The modem works in real time only (the window, or `--headless --realtime`),
as the Ethernet does. Characters go at the speed Mac OS sets the serial
port to, rather than a 56K line's. Blue's menu shows the call and can hang
it up; `--no-modem` leaves the modem out. The commands are the usual Hayes
ones: see [docs/devices.md](devices.md#the-modem).

### The serial port

The iMac has no serial port, but its serial controller has a second channel,
where its infrared port was, and Blue gives that to the Mac as one, on a
serial device of your computer's: for what used to plug into a Mac's serial
port, such as a terminal, a MIDI interface or lab equipment. The Mac has it
when you choose a device, with `--serial` or in [USB & Serial](#devices), and
it takes effect when the Mac starts.

- **A serial device:** `--serial /dev/cu.usbserial-1410` on a Mac, `--serial
  /dev/ttyUSB0` on Linux (**Choose...** lists the ones your computer has).
  Mac OS sets the port's speed, data bits, parity and stop bits as a program asks,
  and Blue sets the device to the same. The Mac's DTR and RTS go to the device's
  lines, and the device's DCD and CTS to the Mac's.
- **A pseudo-terminal:** `--serial pty` makes one, and says its name
  (`/dev/ttys004`). Another program opens it to talk to the Mac as to a serial
  device (`screen /dev/ttys004`, or `socat` to join it to anything else). It keeps
  its name while Blue runs, through restarts and Restart Now.
- **What Mac OS makes of it:** programs that open the Mac's second serial driver
  (`.BOut` and `.BIn`) are talking to the device. On 7.5.3 and 8.1, if the
  port is busy, set **AppleTalk** to **Inactive** in Chooser, close Chooser
  and restart with NVRAM enabled. On later systems the panels can take it
  for the infrared port: AppleTalk's Connect via lists it as Infrared Port (IrDA),
  and the Chooser's serial printers say they have no printer port.

The serial port works in real time only (the window, or `--headless
--realtime`), as the modem and the network do, and the Mac has one. Linux
takes the usual speeds up to 230,400 bits a second; macOS takes any its driver
does. A device that leaves CTS low, as some adapters do with nothing plugged into
them, holds up a program that waits for it. If the device goes away, the Mac keeps
its port with nothing behind it, and says so in Settings: restart the Mac to
connect it again. On Linux your user has to be allowed to open the device (the
`dialout` group, usually). More in [docs/devices.md](devices.md#the-serial-port).

### USB devices

**Mac OS 8.1 requires USB extensions.** Install compatible USB extensions
and any driver your device needs, then restart Mac OS. Choose devices in
**USB & Serial** at startup or **F12 → USB Devices…** while the Mac runs.
The retail 8.1 installation lacks the original iMac's USB software.

On System 7 and Mac OS 8.0, Blue keeps saved USB choices without connecting
the devices. The serial port, including host USB serial adapters, remains
available under **USB & Serial**.

Your computer's own USB devices can be passed through to Mac OS, as UTM
and QEMU do: plugged into one of the iMac's two USB ports, a device is
Mac OS's, and Mac OS's drivers drive it as on a real iMac. Blue supplies
no drivers; it only passes the device through.

- **Which devices work:** most, at USB 1.1's speed. The iMac's USB is 1.1,
  so a device your computer connects at high speed (USB 2.0) or faster
  reaches Mac OS at full speed (USB 1.1's), as through a USB 1.1 hub; a
  device that only works at high speed may not. Mac OS also needs a
  driver for the device: Mac OS 9 has USB mass storage built in (USB
  disks and flash drives, and USB floppy drives as far as its driver
  knows them; Mac OS 8.6 needs Apple's USB Mass Storage Support 1.3.5, and
  8.5 has none), and a device of its maker's own design needs the maker's
  Mac OS drivers, installed in Mac OS as on a real Mac.
- **Connecting one:** **F12 > USB Devices…** lists your computer's USB devices
  under the Mac's two ports, with Connect beside each (and why not, if it
  can't be), and Disconnect beside each port; Refresh lists them again.
  `--usb VID:PID` connects a device at startup, by the IDs `lsusb` shows
  (in hex: `--usb 0644:0000`), or `--usb BUS-PORT` by where it's plugged
  in (`--usb 1-2.3`); `blue usb` lists them both ways. Put away a device's
  disks in Mac OS before you disconnect it, as on a Mac.
- **Connecting one each time:** tick it in the launcher's or Settings'
  [USB & Serial](#devices) page, and the Mac connects it when it starts, if it's
  plugged in then (two at most; kept with the Mac, by its IDs, as `--usb VID:PID`
  gives them). In a Mac that's running, ticking connects it at once and
  unticking lets it go. The menu's Connect is for this run only.
- **Unplugging:** a device unplugged from your computer goes from Mac OS
  too; plugged in again while Blue runs, it goes back into the same port.
- **Real time only,** as the network is: in the window, or with
  `--headless --realtime`.

**On macOS,** a device that no macOS driver has taken (the bespoke kind,
with its own vendor-specific interface) works as it is, for any user.
A device macOS drives itself (USB disks and floppy drives, audio devices,
keyboards, mice and game controllers) has to be taken from macOS's
driver first, which macOS lets only a program running as root do (or an
app holding Apple's `com.apple.vm.device-access` entitlement, which Apple
grants to virtual machines' publishers and which a self-signed app like
Blue can't have). So for those, Connect says **Connect (needs your
password)**: macOS asks for an administrator's name and password in its
own dialog ("Blue wants to make changes"), and then Blue's small USB
helper (`blue-usb-helper`, inside Blue.app) takes the device from macOS
as root and passes its transfers to Blue, which goes on as an ordinary
program. `--usb`, and a device ticked in [USB & Serial](#devices),
ask the same way, but **before the Mac starts**: Blue waits for the
dialog, so that the device is on its port as Mac OS starts up (a startup
disk, say, that Mac OS would otherwise have looked for too early). The
password is asked for once while Blue runs, including across Restart Now:
the helper takes any other device macOS drives without asking again, and
stops when Blue quits. Cancel the dialog and the Mac starts without that
device (Blue says so in the terminal), and doesn't ask again for the next.
Connect in the menu asks as the Mac runs, since the Mac is up already. The helper doesn't take keyboards, so that nothing you type goes
through it, and so Blue doesn't ask for a password for one (USB & Serial
says why it can't be ticked). (Starting all of Blue with `sudo` still works, and takes
keyboards too, but runs Mac OS's old software as root, and leaves files
of root's behind.)

Eject a disk in the Finder before you connect its drive. When Blue lets
the device go (Disconnect, or quitting), macOS's driver has it back.
macOS may refuse even then for keyboards, mice and other HID devices,
which Mac OS gets from your own anyway.

**On Linux,** Blue needs to be allowed to write the device's node in
`/dev/bus/usb`, which only root can by default. A udev rule gives a device
to whoever is logged in; for example, in
`/etc/udev/rules.d/70-blue-usb.rules` (with the device's IDs from `lsusb`):

```
SUBSYSTEM=="usb", ATTR{idVendor}=="0644", ATTR{idProduct}=="0000", TAG+="uaccess"
```

Then `sudo udevadm control --reload && sudo udevadm trigger`, and plug the
device in again. Linux's own driver for it (`usb-storage`, `usbhid` and
the like) is detached as Blue takes it, and attached again when Blue lets
it go; unmount a disk first.

Blue uses libusb, which Blue.app and the AppImages carry (the AppImage's
loads your system's libudev). A build of your own needs it installed (see
[Building from source](#building-from-source)).

### Sound

Sound plays while the Mac runs in a window. Mac OS 8.5 and later use the
iMac's Burgundy sound chip. For Blue Audio on System 7 and AWACS on 8.1,
see [Old World Mode](#old-world-mode). Playback follows Mac OS's volume
and mute (in the Monitors & Sound or Sound control panel, or the Control
Strip). CD audio, from an audio CD's or a game's cue sheet, plays through
the same chip and follows the same volume, as on the iMac; AppleCD Audio
Player, in the Apple menu, plays audio CDs. `--no-sound` turns sound off.

Mac OS records from your computer's microphone: choose Built-in Mic,
External Mic or Sound In as the sound input (Monitors & Sound's Sound
Monitoring Source on Mac OS 8.5 and 8.6, the Sound control panel's Input
on Mac OS 9), then record a new alert sound. On Mac OS 9.0 and 9.0.4,
**Input Source** can default to **None**. Choose **Built-in Mic**, then
**Alert Sounds → Add…**. On 8.5, use **Add…** in SimpleSound. With CD, Mac OS
records the CD's audio. Blue opens your microphone when Mac OS requests
input and closes it a moment after input stops. On 8.1 the recording
dialog's level meter can request input before you press Record. The status bar's
**Microphone** light shows when it's open. The first time, macOS asks
whether Blue may use the microphone; if you say no, Mac OS records
silence (System Settings, Privacy & Security, Microphone changes it).
Blue's menu turns sound input off, and so does `--no-mic`. Sound input
works in real time, in the window or with `--headless --realtime`;
`--mic-file FILE.wav` has Mac OS hear a WAV file instead, in any run.

### 3D graphics

From System 7.1.2, choose **F12 → Install Guest Tools…** to add **Blue 3D
Engine**. Games also need Apple's **QuickDraw 3D RAVE** extension. We
tested version 1.5.3, included with retail Mac OS 8.1. On System 7.1.2,
use the RAVE extension alone for games that call RAVE directly. Installing
the full QuickDraw 3D 1.5.3 package could crash Finder on that system.

Blue's guest OpenGL libraries are available on Mac OS 8.5 and later.
Both RAVE and OpenGL draw on your computer's GPU, through OpenGL 3.3 (over
Metal on Apple silicon), or in software if there's no GPU to use, or with
`--no-gpu`. Install what a game needs from Mac OS as on a real Mac, such
as QuickDraw 3D, Game Sprockets or URL Access. Frames come at most 60 a
second, as on the iMac's display, which keeps games of the time at their
proper speed.

### Pippin titles

From **System 7.5.3** onward, choose **F12 → Install Guest Tools…** to
install or update **Blue Pippin Library**. Restart, then open the game
from its disc in the Finder. In Old World Mode, add the disc image under
**Drives → Add CD…** alongside your installed system before starting Blue.

**Old World Mode is experimental.** We've checked that Mac OS can load
the library on System 7.5.3 and Mac OS 8.1. Individual games on those
systems are untested. Without Apple's Appearance Manager, the library
can't show a confirmation dialog to delete a saved game. Delete the file
in the Finder instead.

Titles that use Blue Pippin Library save games and preferences in
`System Folder:Preferences:Pippin:`, under the title's name. A game
controller plays them as the Pippin's AppleJack controller, by the
title's own mapping of its buttons, and a second one as its second
AppleJack (see [Game controllers](#game-controllers)); the keyboard and
mouse work too.
More in [docs/software.md](software.md#pippin-titles).

A Pippin disc can't start Blue by itself. Start with your installed Mac OS
disk and the disc in a CD-ROM drive. For example, on Mac OS 8.5 to 9.2.2:

```sh
blue boot --disk hd.img --cdrom "Super Marathon (USA).cue" --nvram blue.nvram
```

Then open the title from the disc in the Finder. Given only a Pippin
disc, Blue says so over a black screen (and in the terminal), with the
command for your Mac OS disk and the disc, ready to copy:

<p align="center">
  <img src="images/pippin-disc.png" width="480" alt="Blue identifies Super Marathon as a Pippin disc and offers a command to start with a Mac OS disk attached.">
</p>

## Command-line reference

Blue's commands:

| Command | What it does |
|---|---|
| `blue boot [OPTIONS]` | Starts the Mac in a window (see the options below). |
| `blue disk create [--hfs+] FILE SIZE [NAME]` | Makes a disk image holding an empty HFS volume, or HFS+ (Mac OS Extended) with `--hfs+`. `SIZE` is in bytes, or with `K`, `M` or `G`: 1M to 128G (20M or more for HFS+), or a floppy's size (400K, 720K, 800K or 1440K). The name is Macintosh HD, or Untitled for a floppy, unless you give one. |
| `blue disk resize FILE SIZE` | Makes a disk image bigger, up to 128G, and its HFS+ volume with it (see [Making a disk bigger](#making-a-disk-bigger)). |
| `blue disk toc FILE` | Lists a CD image's tracks, as its CD-ROM drive gives them to Mac OS. |
| `blue tools create FILE` | Makes a disk of the guest tools, to install them by hand (attach it with `--cdrom`). |
| `blue ps2pdf IN.ps OUT.pdf` | Makes a PDF of a PostScript file with Ghostscript, as Blue's printer does for a job (see [Printing](#printing)). |
| `blue rom info FILE` | Describes a Mac OS ROM file, or the one in a disk or CD image's System Folder. |
| `blue rom config FILE` | Shows the ROM's NanoKernel configuration and memory map. |
| `blue rom parcels FILE` | Lists the parcels in a Mac OS ROM file that uses them. |
| `blue rom extract FILE OUT` | Writes the ROM's 4 MB Toolbox image. |
| `blue rom trampoline FILE OUT` | Writes the ROM file's Trampoline (an ELF file). |
| `blue run-raw FILE ADDR [N]` | For developers: loads raw PowerPC code at hex address `ADDR` in 64 MB of memory, runs it for at most `N` instructions (100 million unless you say), and shows the registers. |
| `blue usb` | Lists your computer's USB devices, as `--usb` names them (see [USB devices](#usb-devices)). |
| `blue --version` | Shows Blue's version, and which SDL2, libslirp and libusb it found. |
| `blue` | Lists the commands and options. |

The options of `blue boot`:

**Drives, processor and memory**

| Option | What it does |
|---|---|
| `--disk FILE` | Attaches a disk image, writable if the file is (a compressed one is read-only). |
| `--cdrom FILE` | Attaches a CD image, read-only, in a CD-ROM drive. |
| `--cdrom-drive` | Adds an empty CD-ROM drive. In normal mode, a window or real-time run adds one automatically if a slot is free. |
| `--floppy FILE` | Puts a floppy image in the floppy drive; give it again for each disk of a set, up to 16. |
| `--boot-floppy` | [Start from a temporary copy of the first floppy](drives.md#starting-from-a-system-7-floppy). Requires `--old-world`. |
| `--floppy-drive` | Adds an empty floppy drive. In normal mode, a window or real-time run adds one automatically. |
| `--share FOLDER` | Shows a folder on your computer as a disk (one folder). |
| `--nvram FILE` | Keeps the Mac's NVRAM (settings, the startup disk) in this file. |
| `--settings FILE` | Keeps Blue's own settings (the game controllers' mappings, sound input, the machine `--save` keeps) in this file, in any run; `--settings none` keeps none (see [Keeping your settings](#keeping-your-settings)). |
| `--machine NAME` | Starts the saved machine of that name (see [Starting the same machine each time](#starting-the-same-machine-each-time)), and keeps it as the one `blue boot` starts. Needs the settings file, so a window in real time (or `--settings FILE`). |
| `--save` | Keeps the machine these options describe in the settings file, then starts it; `blue boot` with no options then starts it (see [Starting the same machine each time](#starting-the-same-machine-each-time)). |
| `--ram MB` | The Mac's memory, from 8 to 1024 MB (128 unless you say). |
| `--cpu g3` or `--cpu g4` | PowerPC 750 (default) or [PowerPC 7400 with AltiVec](#powerpc-g4-and-altivec). Use `--save` to keep the choice. |
| `--rom FILE` | Starts this ROM file, or 4 MB ROM image, instead of the startup disk's. |
| `--old-world` | [Experimental support for earlier systems](#old-world-mode). Requires a compatible `--rom` or a ROM selected for the machine. |
| `--enabler FILE` | MacBinary System Enabler for Old World Mode, if the startup System Folder needs one. |

Disks, CD-ROM drives, the shared folder and the temporary startup floppy
share eight slots.

**The window**

The Mac runs in a window, in real time, until Mac OS shuts down or you
quit Blue. With no display to open a window on (over SSH, in a container
or CI), `blue boot` says so and stops: run it with `--headless`.

| Option | What it does |
|---|---|
| `--headless` | Runs without a window, counting time in instructions (see below), until `--max`. |
| `--scale auto\|1\|2\|3\|4` | How many of the display's pixels make one of the Mac's (Auto unless you say). |
| `--integer-scale` | Scales the screen by whole numbers only: crisp, with a border if need be. |
| `--no-status-bar` | Starts without the status bar. |
| `--seamless` | Floats Mac OS's windows over your desktop once the Finder and Blue Enhancements are running (see [Seamless mode](#seamless-mode)). |
| `--no-sound` | Doesn't play the Mac's sound. |
| `--no-mic` | Mac OS records silence: Blue never opens your microphone (see [Sound](#sound)). |
| `--no-right-click` | The right mouse button is the Mac's second button (a USB mouse's), instead of a Control-click (see [Keyboard and mouse](#keyboard-and-mouse)). |
| `--mic-file FILE.wav` | Mac OS's microphone hears this WAV file, over and over, instead of yours, in any run (for tests). |
| `--no-net` | Leaves the Mac's Ethernet unplugged. |
| `--no-printer` | Disables both the LPR printer and the virtual ImageWriter (see [Printing](#printing)). |
| `--forward PROTO:[ADDRESS:]PORT:GUESTPORT` | Sends connections to this port of your computer to the Mac's, so that Mac OS can serve: `tcp:8080:80`, `udp:0.0.0.0:5000:5000`; give it again for each, up to 16 (see [Networking](#networking)). |
| `--no-gpu` | Draws 3D in software rather than on the GPU. |

**The modem**

| Option | What it does |
|---|---|
| `--no-modem` | Leaves the internal modem out. |
| `--modem-listen [ADDRESS:]PORT` | A connection to this port is a call to the modem: it rings. |
| `--modem-phonebook FILE` | Numbers the modem dials: lines of `NUMBER HOST:PORT`. |

**The serial port**

| Option | What it does |
|---|---|
| `--serial DEVICE` | Connects the Mac's [serial port](#the-serial-port) to a device (`/dev/cu.usbserial-1410`, `/dev/ttyUSB0`), a pseudo-terminal (`pty`) or [ImageWriter to PDF](#system-7-printing) (`imagewriter`). Use real time. |

**USB**

| Option | What it does |
|---|---|
| `--usb VID:PID`, `--usb BUS-PORT` | Connects a host USB device at startup in real time. Repeat for the second port. Requires Mac OS 8.1 with USB extensions or Mac OS 8.5 and later. macOS may ask for an administrator's password. |
| `--usb-test-disk FILE` | Plugs Blue's USB test disk into a port: a USB mass storage device whose disk is this image, for testing and debugging (in any run: see [docs/debugging.md](debugging.md#the-usb-test-disk)). |

**Time and speed**

| Option | What it does |
|---|---|
| `--realtime` | With `--headless`, runs in real time. |
| `--instruction-time` | Counts time in instructions in the window too. |
| `--no-idle` | Keeps running flat out while Mac OS is idle, rather than resting. |
| `--no-fast-start` | Doesn't hurry through the timeouts of startup. |
| `--interp` | Interprets the PowerPC code, without the JIT. |
| `--seconds S` | Stops after `S` seconds of your computer's time. |
| `--max N` | Stops after `N` instructions (with `--headless`, 500 million unless you say). |
| `--fixed-time T` | Starts the Mac's clock at Unix time `T` rather than now. |

**Testing and debugging**

| Option | What it does |
|---|---|
| `--input FILE` | Plays scripted input: clicks, keys, discs and more at given instruction counts. |
| `--screenshot FILE.png` | Saves the screen when the run ends. |
| `--dump-ram FILE` | Saves the Mac's memory when the run ends. |
| `--trace`, `--trace-from N`, `--trace-reg R`, `--trace-range LO:HI`, `--trace-insn WORD` | Logs the instructions run. |
| `--watch ADDR` | Logs every write to the page holding `ADDR`. |
| `--traps N`, `--traps-after N` | Logs the first `N` 68k traps. |
| `--log-hostcalls` | Logs the requests Blue's drivers handle. |
| `--io-ram` | Treats unknown device addresses as plain memory. |

With `--headless` (and without `--realtime`), a run counts time in
instructions, so it's the same every time (`blue boot --headless --cdrom
macos.iso --max 4000000000 --screenshot finder.png` boots a CD to its Finder
and saves the screen): see [docs/debugging.md](debugging.md), which also
lists the `BLUE_*` environment variables.

## Compatibility and limits

[Compare features by Mac OS version](../README.md#compatibility-matrix).

### Mac OS versions

| Mac OS | Works | Notes |
|---|---|---|
| System 7.1.2 | Experimental | Power Macintosh 6100/7100/8100 CD. Use the 7.1.x enabler. |
| System 7.5.3 | Experimental | Retail CD. Use the 7.5.x/7.6.x enabler. |
| Mac OS 8.1 | Experimental | Retail CD. Leave System Enabler blank and deselect OpenDoc. |
| 8.5 | Yes | TCP/IP starts out inactive. |
| 8.6 | Yes | Includes URL Access, which some programs need. |
| 9.0 to 9.0.4 | Yes | |
| 9.1 | Yes | |
| 9.2 to 9.2.2 | Yes | |

Blue's machine is an original iMac. Mac OS X, which has no NanoKernel,
can't run on Blue.

#### Old World Mode

**Experimental.** We've installed System 7.1.2 from the Power Macintosh
6100/7100/8100 CD, System 7.5.3 and Mac OS 8.1 from retail CDs, then started
all three from HFS disks without the CDs. Other releases through 8.1 are
unverified. Blue requires Old World Mode to start these early systems,
including their installation CDs, even if you select a ROM yourself.
You can still mount an older disc as a data disc alongside a newer system.
Blue still presents an iMac and needs a compatible **New World Mac OS ROM**.
An Old World hardware ROM dump won't work here.

1. For System 7 and retail Mac OS 8.1 on Blue's iMac G3, use **patched
   Mac OS ROM 1.7.1**. System 7 also needs a matching System Enabler. We
   tested the MacBinary files from Wack0's [Universal TBXI Patchset, v20251203](https://github.com/Wack0/universal-tbxi-patchset/releases/tag/v20251203).
   Keep the `.bin` files intact. Blue doesn't include or download them.

   | File | Used for |
   |---|---|
   | `Mac.OS.ROM_1.7.1_patched.bin` | Startup ROM for all three tested CDs |
   | `System.Enabler.356_patched_71x.bin` | System 7.1.x |
   | `System.Enabler.356_patched_75x76x.bin` | System 7.5.x and 7.6.x |

2. In **Mac & Startup**, tick **Old World Mode (System 7.1 - 8.1)**.
   Click **Choose** beside **Startup ROM**. Blue reads the system version
   from the startup disk, CD or floppy and shows the matching filename
   below **System Enabler**. Choose that file unless the System Folder
   already has the enabler.
   **Leave System Enabler blank for retail Mac OS 8.1.** Mac OS 8.0 may
   need the original iMac enabler in MacBinary format. The files can have
   any names and live in different folders. Blue remembers both paths per machine
   (`old-world = on`, `rom` and `enabler` under `[machine]`).
3. In **Drives**, make a **500 MB Mac OS Standard (HFS)** disk, add the
   installation CD and start. Allow free space for a temporary read-only
   copy when Blue needs to patch the CD. For System 7 use **Switch Disk**
   to select the new disk, then **Easy Install**. For retail Mac OS 8.1,
   use **256 MB of RAM**, dismiss the AppleTalk alert with **OK** and
   open **Install Mac OS 8.1**. Choose the new disk, then deselect
   **OpenDoc** before clicking **Start**. The installer can crash with
   the default optional packages.
4. Shut down, remove the CD and start with the installed disk. Blue uses
   the first bootable System Folder in drive order. If the installation
   needs changes, Blue creates a writable copy beside it, for example
   `Macintosh HD.img.old-world.img`. **Back up that copy**: Blue reopens
   it on later starts and that's where your changes go. You can also
   attach the copy directly in place of the original.
5. Once Finder is ready, choose **Install and Restart** for the guest tools.
   To install them later, choose **Install Guest Tools…** in Blue's F12 menu.
   [The guest tools](#the-guest-tools) lists the features available here.

From the command line, for example, with a System 7.1.2 CD:

```sh
blue disk create system7.img 500M "Macintosh HD"
blue boot --old-world --rom Mac.OS.ROM_1.7.1_patched.bin \
  --enabler System.Enabler.356_patched_71x.bin --disk system7.img --cdrom 712.iso
```

After installation, repeat the boot command without `--cdrom 712.iso`.
For retail 8.1, use `--ram 256` in place of `--enabler` and its filename.

For [System 7 floppy startup](drives.md#starting-from-a-system-7-floppy),
we tested 7.1.2 **Disk Tools** and 7.5.3 **Disk Tools 2** through Finder.
7.5.3 **Install Disk 1** reached the Installer welcome screen. A complete
multi-floppy installation is unverified. For example:

```sh
blue boot --old-world --rom Mac.OS.ROM_1.7.1_patched.bin \
  --enabler System.Enabler.356_patched_75x76x.bin \
  --boot-floppy --floppy "Disk Tools 2.image"
```

On 7.1.2, Blue adjusts Finder 7.1.4 to skip Drag Manager setup. You can
still drag files in Finder. On the tested 7.5.3 CD, Blue selects the
NuBus Power Mac installation. On the prepared disk, the incompatible
Mouse and Date & Time control panels and AppleScript extension move to
**System Folder:Disabled by Blue**. On the tested 8.1 installation, Blue
moves Date & Time there to prevent a Finder startup error. Blue uses an
ADB mouse. To avoid a 7.1.2 restart crash when there's only one drive
and no modem, Blue supplies an empty floppy drive in that configuration.

For TCP/IP on 7.1.2, install MacTCP and choose **Ethernet Built-In**.
On 7.5.3 and 8.1, select **Alternate Ethernet** in the TCP/IP control
panel. See [Networking](#networking) for manual and DHCP setup.

[USB passthrough](#usb-devices) requires 8.1 with USB extensions.
[QuickDraw 3D RAVE](#3d-graphics) is available from System 7.1.2.
We verified [shared folders](#the-shared-folder)
on 7.1.2, 7.5.3 and 8.1 by renaming a file in Finder and checking the
name and contents on the host after shutting down Mac OS.

**Sound in Old World Mode:** Blue prepares [playback and recording](devices.md#sound)
on Mac OS Standard (HFS) installations. If you're using an older
`.old-world.img` without sound, back it up and select that copy directly
as your startup disk. Blue creates a new prepared copy beside it, keeping
your existing files.

- **System 7.1.2 and 7.5.3:** Blue adds **Blue Audio** to Extensions when
  preparing the disk. On 7.1.2, install **Blue Enhancements** and restart
  before opening the Sound control panel. **Sound Out** should list Blue
  Audio at 44.100 kHz, 16-bit stereo. On older copies without Blue Audio,
  selecting Sound Out can crash Finder. For 8-bit mono recording, select
  **Sound In > Built-in**, then **Alert Sounds > Add…** to try it. With
  Blue Audio already installed, there's no extension update to install.
- **Retail Mac OS 8.1:** With patched ROM 1.7.1 and no enabler, **Monitors
  & Sound > Sound** should show **Built-in** at 44.100 kHz. Change **Sound
  Monitoring Source** from **CD** to **Sound In** to use the microphone.
  Try recording an alert in **Alerts > Add…**.

### Your computer

| Computer | Blue runs on | Speed |
|---|---|---|
| Mac with Apple silicon | macOS 11 or later | JIT |
| Mac with an Intel processor | macOS 11 or later | JIT on most Macs from 2013 on |
| PC with an x86-64 processor | Linux with glibc 2.35 or later (the AppImage) | JIT on most processors from 2013 (Intel) or 2015 (AMD) on |
| ARM64 computer | Linux with glibc 2.35 or later (the AppImage) | JIT |

The JIT translates PowerPC code into your processor's, which makes Blue
many times faster than a real G3. On x86-64 it needs the x86-64-v3
features (AVX2, FMA3, BMI1 and 2, LZCNT and MOVBE), which Intel's Core
processors have from Haswell (2013) and AMD's from Excavator (2015), but
some Pentium, Celeron and Atom processors lack. Without them, Blue says
what's missing and interprets the code instead: slower, but it still
works. On a Mac with Apple silicon, use `Blue-arm64.dmg`: the Intel
version runs in Rosetta 2 without the JIT.

### What isn't there

Blue doesn't do everything a Mac of the time could:

- **FireWire devices** of any kind.
- **USB 2.0 speed:** USB devices go through at USB 1.1's, as on the iMac
  (about 1 MB/s): a USB 2.0 device reaches Mac OS as a USB 1.1 one, and one
  that only works at high speed, or streams (sound or video) more than
  USB 1.1 can carry, may not work. A USB hub can't be passed through,
  though devices behind one can. A device macOS drives needs an administrator's password (see
  [USB devices](#usb-devices)). Game controllers reach Mac OS as the
  keyboard and mouse, and through InputSprocket (see
  [Game controllers](#game-controllers)).
- **AppleTalk networking with other Macs.** For incoming TCP or UDP connections,
  set up [port forwarding](#networking).
- **AppleTalk printers.** See [Printing](#printing) for PDF output through
  ImageWriter on System 7 or LaserWriter 8 on Mac OS 8.1 and later.
- **Old World Macs:** Blue is an original iMac, and can't start the ROMs
  of earlier Power Macs or 68k Macs.

## Troubleshooting and FAQ

### macOS won't open Blue

Blue isn't notarised, so macOS asks you to confirm it the first time: see
[macOS](#macos) under Download and install. If macOS says the app is
damaged, `xattr -dr com.apple.quarantine /Applications/Blue.app` in
Terminal clears the download's quarantine.

### The AppImage won't run

Check that it's executable (`chmod +x`). If it says it can't mount itself,
your system lacks FUSE: install the `fuse` or `fuse3` package, or run it
with `--appimage-extract-and-run` before Blue's arguments. See
[Linux](#linux).

### Double-clicking Blue shows a window of choices, not the Mac

That's the launcher: choose the Mac's disks and CDs, then press Start. See
[Opening Blue from the desktop](#opening-blue-from-the-desktop). If Start is
dimmed, the launcher says why under the drives: none of them has a Mac OS
ROM file in its System Folder (add a Mac OS CD, or a disk Mac OS is
installed on), or an image isn't where it was.

### Mac OS won't start from my CD

- If Blue says the drive needs **Old World Mode**, turn it on in **Mac &
  Startup**, then [choose the ROM and any required enabler](#old-world-mode).
  Selecting a ROM alone leaves the mode off.
- Blue says "No Mac OS startup disk: none of the disks or CDs has a
  System Folder with a Mac OS ROM file" (over a black screen, and in the
  terminal): the image isn't a startup CD of Mac OS 8.5 to 9.2.2. Update
  CDs and other programs' CDs can't start the Mac.
- Blue says it's a Pippin disc: Pippin titles run inside Mac OS, so start
  Blue with your Mac OS disk as well (see [Pippin titles](#pippin-titles)).
- Blue refuses the image: it says what it is (an archive, an encrypted
  `.dmg`, a `.bin` without its `.cue`, ...). See [Images Blue takes](#disks-cds-and-floppies).
- Your disk starts instead: hold **C** as the Mac starts (restart it, and
  keep C down), or put the CD first (`--cdrom` before `--disk`, with no
  `--nvram` file naming the disk). See [Disks, CDs and floppies](#disks-cds-and-floppies).
- Attach CDs with `--cdrom`, not `--disk`: the Mac OS 8.5 CD won't start
  from a drive it can write to.
- For Mac OS 8.5 to 9.2.2, leave out `--rom` so Blue uses the CD's own
  ROM file. In Old World Mode, keep `--rom`.

### Mac OS Install says “Problems were found on the disk” on a new disk

If Mac OS 9.1 says “the disk cannot be fixed now” on a fresh Mac OS
Extended disk made by Blue 2026.12.5 or 2026.12.6, leave the disk attached
and writable. Start from the install CD with a build of Blue that includes
the fix, then run Mac OS Install again. Blue fills in the missing System
file in the [HFS wrapper](#starting-up-from-a-mac-os-extended-disk). You
can keep the same disk and size, even at 128 GB.

If the message persists or the disk already contains files you care about,
back up the image before attempting repairs. Use Disk First Aid on the CD
to verify the disk.

### There's no menu bar after restoring Mac OS 9.2.2

If Blue closed before Apple Software Restore finished (you didn't click
its last Quit), the new disk has no Desktop Folder yet, and quitting the
Setup Assistant leaves the desktop without a menu bar. Restart: the Finder
has made the folder by then, and the next startup is as it should be.

### Mac OS is tiny, or huge

Choose another Scale in Blue's menu (F12), or start with `--scale`. See
[Screen size and scale](#screen-size-and-scale).

### There's no sound

Sound plays only in the window, in real time (not with `--headless` or
`--no-sound`). Check Mac
OS's own volume and mute, in the Monitors & Sound or Sound control panel.
For a CD's music, attach an image with tracks (a `.cue`, `.nrg`, `.mds`,
`.ccd` or `.chd`): a plain `.iso` has no audio tracks.

If Mac OS records only silence: check the sound input it records from
(Built-in Mic, in the control panel), that sound input is on in Blue's
menu, and that macOS lets Blue use the microphone (System Settings,
Privacy & Security, Microphone). Blue says on its output why it can't
open one.

### The network doesn't work

- The network runs only in real time (not with `--headless` unless
  `--realtime` is given too), and not with `--no-net`.
- In your own build, Blue needs libslirp: `blue --version` says whether
  it found it.
- On Mac OS 8.5, make TCP/IP active (see [Networking](#networking)).
- Most of today's websites need HTTPS, which browsers of the time can't
  manage: plain HTTP sites work. AppleTalk doesn't work, and nothing can
  connect in to the Mac.

### Printing from Mac OS does nothing

- On System 7, check [ImageWriter setup](#system-7-printing) and make sure
  you chose Automatic paper feed and Faster or Best quality.
- On Mac OS 8.1 and later, Blue Printer is on Blue's network (at `10.0.2.5`), so it needs the network:
  real time (not `--headless` unless `--realtime` is given too), and neither
  `--no-net` nor `--no-printer`. The first job can wait a moment while Mac OS
  starts TCP/IP.
- Select **Blue Printer** on the Desktop and choose **Set Default Printer**
  from the Finder's Printing menu (⌘L). If it isn't on the Desktop (you deleted
  it, or the tools went in by hand), make one (see [Printing](#printing)).
- If Blue says it has no Ghostscript, a build from source needs one: `make
  ghostscript`, or `brew install ghostscript`. The `.ps` file of every job is
  kept in the `Prints` folder either way.

### My USB device can't be connected, or Mac OS does nothing with it

Blue's menu says why beside Connect (point at it), as does `blue boot
--usb` in the terminal. On macOS, a device macOS drives itself needs an
administrator's password, which macOS asks for when you connect it: if
that's cancelled, connect it again; if the dialog never comes (in a
session without a screen, over `ssh` say), start Blue with `sudo` instead. On Linux, a device needs a
udev rule (see [USB devices](#usb-devices)). If Mac OS gets the
device but nothing happens, it has no driver for it: install its maker's
Mac OS drivers in Mac OS (Mac OS 8.5 has no driver for USB disks at all).
A USB 2.0 device reaches Mac OS at USB 1.1's full speed: if one misbehaves
there, try it through a USB 1.1 hub, where it describes itself as a USB 1.1
device of its own accord (`blue usb` says "full speed" for it then).

### The modem says NO CARRIER

- The modem's calls go out only in real time (not with `--headless`
  unless `--realtime` is given too).
- Dial a host and port (`ATDT bbs.example.com:2323`); a number of digits
  only reaches somewhere listed in the phonebook (`--modem-phonebook`).
- `BUSY` means nothing listens on that port (the connection was
  refused); `NO CARRIER`, that the host didn't answer or its name didn't
  resolve (either, after `ATX0` to `ATX2`). A Blue already in a call
  answers another and hangs it up at once.

### The Mac's serial port has no device

Blue says why in the terminal, and in Settings (USB & Serial, with the pointer on
the serial port's field): the device isn't there (is the adapter plugged in?),
Blue isn't allowed to open it (on Linux, join the group that owns it, `dialout`
usually, and log in again), or another program has it. Then restart the Mac: it
tries again. The port is for real time only (not `--headless` unless
`--realtime` is given too). A program that waits for CTS waits if the device
leaves it low: see [The serial port](#the-serial-port).

### Blue says "no JIT"

Your processor lacks what the JIT needs (on x86-64, the x86-64-v3
features), and Blue says what's missing. Blue still runs, by interpreting
the code, but more slowly. See [Your computer](#your-computer).

### Blue keeps a processor core busy

Mac OS Setup Assistant never rests while it's open: finish or quit it.
Otherwise an idle Mac costs only a few percent of one core.

### Where do screenshots go?

On your Desktop, as `blue` followed by the date and time (in the folder
Blue was started from, if there's no Desktop). `--screenshot FILE.png`
saves one when a run ends.

### Blue says no window can be opened

`blue boot` shows the Mac in a window, which needs a display: over SSH,
in a container or in CI there's none. Run it with `--headless` to start
the Mac without a window (counting time in instructions, until `--max`;
add `--realtime` for real time).

### F12 doesn't open the menu

On a Mac laptop, hold fn as you press F12, or set the function keys to
work as standard function keys in System Settings > Keyboard. In your
own build, the menu needs SDL 2.0.18 or later: with an older SDL, F12
only pauses the Mac.

### Blue quit when I pressed Command-Q (or Command-W)

Not any more: Command-Q, Command-W and every other Command-key shortcut
now go to Mac OS only (see [Keyboard and mouse](#keyboard-and-mouse)).
Older versions of Blue had a menu bar on macOS that took them as well,
and quit or closed the window at once. Closing the window or quitting
Blue now asks first while Mac OS is running (see [The window](#the-window)).

### My mouse is stuck in the window

Press Control-Option (Ctrl+Alt), or switch to another application. Click
in the window to capture the mouse again.

### My game controller does nothing

Blue's window has to be in front. Check Controllers in Blue's menu (F12):
the pad should be listed, and the checkbox on. Blue takes the pads SDL
recognises as game controllers (most Xbox, PlayStation and Switch pads,
and many others); a build of your own needs a recent SDL2 (2.0.18 or
later, as for the menu).
A game that uses InputSprocket gets the pad as a controller of its own
once Blue Game Controllers is installed (Install Guest Tools… in Blue's
menu), and if InputSprocket is (it comes with the game); look for the pad
in the game's controls dialog. Other games get the pad as keys, which
their own key settings may not use: set the game's keys to the arrows,
Return, Space and Tab, change the pad's mapping to the game's keys
(F12 > Controllers…), or use the keyboard.

### The CD came out when Mac OS restarted

It shouldn't any more: discs and floppies now stay in their drives through
a restart, as in a real iMac. If one came out, Mac OS ejected it (with Put
Away, the Trash, Eject, or an installer).

### A disc I dropped didn't go in

Blue's menu opens to say why: there's no empty drive, the drive's disc is
in use by Mac OS (eject it from Mac OS first), or the image isn't one Blue
takes (see [Disks, CDs and floppies](#disks-cds-and-floppies)). If all
eight slots are taken, Blue can't add a spare CD-ROM drive.

### My changes in the shared folder didn't reach my computer

Changes are written back when Mac OS puts the disk away (drag it to the
Trash, or choose Refresh in Blue's menu) or shuts down: choose Shut Down
when Blue asks as you quit. If Blue stopped without a shutdown (Turn Off),
look in the folder's `.blue-recovery` folder. See
[The shared folder](#the-shared-folder).

### Mac OS forgot my settings, or my startup disk

Start with the same `--nvram` file each time, and shut down from Mac OS:
Mac OS 9.1 and later write their settings when they shut down or restart.

### Blue doesn't offer the guest tools, or I want it to stop

Blue offers them in a window on a startup disk Mac OS can write to. In
Old World Mode the [available tools](#the-guest-tools) depend on the system version.
If you chose Don't Ask Again, Install Guest Tools… in Blue's
menu still offers them. To stop the offer, choose Don't Ask Again.

### System 7.5.3 crashes after the screen changes size a few times

**Known bug.** On System 7.5.3, the fourth time the Mac's screen changes
to a new resolution in one session, Mac OS crashes (a system error, or a
freeze). Its own Display Manager does this after disposing an internal
record, whatever the sizes and however long you wait between changes. We
haven't found a way around it. The other systems we tested (System 7.1.2 and
Mac OS 8.1 and later) aren't affected. To be safe, change the resolution at
most three times between restarts, or keep the window one size on 7.5.3.
If the guest tools aren't installed, the window scales the screen instead.

### An application says there isn't enough memory

Give the Mac more memory with `--ram` (up to 1024 MB), and the application
more in its Get Info window. Mac OS's virtual memory stays off in Blue, so
the memory `--ram` gives is all Mac OS has.

### StuffIt archives won't open on Mac OS 8.5 or 8.6

Most archives from 1998 on need StuffIt Expander 5 or later, and 8.5 and
8.6 come with 4.5, which quits without a word. Install Expander 5.5, or
expand the archive on your computer with The Unarchiver's `unar`, which
keeps the files' resource forks on macOS for the shared folder.

### The Mac's clock is a little out

While Mac OS starts up, Blue runs its clock fast to hurry through the
timeouts of startup, so the clock is 15 to 25 seconds ahead at first, and
right again after a minute or two of the Mac resting. While Blue's menu is open, the clock stops.

## Building from source

Blue builds with a C11 and C++17 compiler (Clang or GCC) and `make`, on
macOS, Linux and [Haiku](building.md#haiku-x86-64-experimental):

```sh
git clone https://github.com/mcbridet/Blue
cd Blue
make            # builds build/blue
make test       # runs the unit tests
```

Blue loads SDL2 (the window, sound and input), libslirp (the network) and
libusb (USB devices passed through) when it runs, so they aren't needed to
build it, but you'll want them to use it: `brew install sdl2 libslirp
libusb` on macOS, or your distribution's SDL2, libslirp and libusb-1.0
packages on Linux.

`make app` and `make dmg` make Blue.app and its disk image on macOS (with
`GS=PREFIX`, carrying the Ghostscript that `tools/build-ghostscript.sh PREFIX`
builds), and `make appimage` an AppImage on Linux. [docs/building.md](building.md)
has the details: the tests, CI, packaging and releases. Ghostscript is only for
printing: Blue without one makes no PDFs (`make ghostscript`, `brew install
ghostscript` or your Linux's package gives it one).
