<p align="center">
  <img src="art/png/blue-256.png" width="96" height="96" alt="">
</p>

<h1 align="center">Blue</h1>

<p align="center">
  <strong>A blazing-fast, feature-rich Mac OS 7.1 - 9 &amp; Pippin runtime.</strong>
</p>

<p align="center">
  <a href="https://blue.tx.au/">Website</a> ·
  <a href="#download-and-install">Download</a> ·
  <a href="#quick-start">Quick start</a> ·
  <a href="#compatibility-matrix">Compatibility matrix</a> ·
  <a href="docs/guide.md">User guide</a> ·
  <a href="docs/guide.md#troubleshooting-and-faq">FAQ</a>
</p>

**Blue runs classic Mac apps and games on macOS and Linux.** If you have
a disk image of your old Mac, you can start it up in Blue and find your
apps, documents and desktop pattern where you left them.

You can keep the whole Mac in one window, go full screen, or use
[seamless mode](docs/guide.md#seamless-mode) to put classic Mac windows
alongside your other apps.

<p align="center">
  <img src="site/mac-os-81.png" width="600" alt="Mac OS 8.1 running in Blue with Macintosh HD open in the Finder">
  <br><em>Mac OS 8.1 running in Blue’s experimental Old World Mode.</em>
</p>

## Using Blue

- **Open an old document in the app that made it.** Share a folder with
  the Mac, copy text between apps, or [print a PDF](docs/guide.md#printing)
  you can read on any computer.
- **Play Mac games.** Blue uses your graphics card for 3D games like *Bugdom*
  and *Unreal Tournament*. In [our tests](docs/software.md#bugdom-and-unreal-tournament)
  on an M5 Mac, *Unreal Tournament* ran at 60 frames per second in Mac OS 8.6.
- **Play Bandai Pippin games.** Start Mac OS with Blue's guest tools
  installed, then open a [Pippin title](docs/guide.md#pippin-titles)
  like *Super Marathon* from its disc image. You can use an Xbox, PlayStation
  or Switch controller in place of the Pippin's AppleJack.
- **Keep several Macs.** Give each one its own disk and settings. You can
  switch from a System 7 installation to a Mac OS 9 games machine in the
  [launcher](docs/guide.md#several-macs).

## Download and install

| Computer | Download |
|---|---|
| macOS 11 or later | [Apple silicon](https://github.com/mcbridet/Blue/releases/latest/download/Blue-arm64.dmg) · [Intel](https://github.com/mcbridet/Blue/releases/latest/download/Blue-x86_64.dmg) |
| Linux (glibc 2.35 or later) | [x86-64](https://github.com/mcbridet/Blue/releases/latest/download/Blue-x86_64.AppImage) · [ARM64](https://github.com/mcbridet/Blue/releases/latest/download/Blue-aarch64.AppImage) |

On a **Mac**, open the disk image and drag Blue to Applications. Blue isn't
notarised, so you may need to [approve it the first time](docs/guide.md#macos).
On **Linux**, [make the AppImage executable](docs/guide.md#linux) and open it.

## Quick start

Bring your own copy of Mac OS. **Mac OS 8.5 to 9.2.2** gives you the full
set of guest tools, including 3D graphics and Pippin support. You won't need
a separate ROM file. For earlier versions, see [Old World Mode](#old-world-mode).

**Already have Mac OS installed on a disk image?** Make a backup, choose
**Drives → Add Disk…** in Blue, select the image and click **Start**.

**Starting with an installation CD image?**

1. In **Drives**, choose **New Disk…** to make a blank hard disk. 2 GB is
   plenty for a first installation.
2. Choose **Add CD…**, select the CD image and click **Start**.
3. Open **Mac OS Install** on the CD and choose the blank disk. If your CD
   uses **Apple Software Restore**, follow the [restore instructions](docs/guide.md#2-install-mac-os).
4. When installation finishes, choose **Special → Shut Down**. Reopen Blue,
   remove the CD from the drive list and click **Start**.

Once the Finder appears, choose **Install and Restart** when Blue offers
its [guest tools](docs/guide.md#the-guest-tools). These let you resize the
Mac desktop by dragging the window, scroll with your mouse and share the
clipboard. Press **F12** to open Blue's menu at any time.

### Old World Mode

Support for **System 7.1 to Mac OS 8.1** is experimental. We've tested
7.1.2, 7.5.3 and 8.1. In **Mac & Startup**, turn on **Old World Mode**
and choose the patched **Mac OS ROM 1.7.1**. System 7 also needs a matching
**System Enabler 356**. Leave the enabler blank for retail Mac OS 8.1.

Follow the [setup guide](docs/guide.md#old-world-mode) for the files and
installer options for your version. If Blue creates an `.old-world.img`
copy, **back up that copy**. That's where your changes go.

## Compatibility matrix

The table assumes you've installed the guest tools and any required drivers.
See the numbered notes for **Quirks**. **N/A** means the feature doesn't
apply to that setup. The 8.0-8.1 column reflects testing on 8.1 only.

<table>
  <colgroup span="1"></colgroup>
  <colgroup span="3"></colgroup>
  <colgroup span="3"></colgroup>
  <thead>
    <tr><th scope="col">Feature</th><th scope="col">7.1.2</th><th scope="col">7.5.3</th><th scope="col">8.0-8.1</th><th scope="col">8.5</th><th scope="col">8.6</th><th scope="col">9.0–9.2.2</th></tr>
    <tr><th scope="row" align="left">Support</th><th scope="colgroup" colspan="3">Experimental</th><th scope="colgroup" colspan="3">Stable</th></tr>
  </thead>
  <tbody>
    <tr><th scope="row" align="left">CD installation and hard disk startup</th><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left">Floppy startup</th><td align="center">Yes</td><td align="center">Yes</td><td align="center">N/A</td><td align="center">N/A</td><td align="center">N/A</td><td align="center">N/A</td></tr>
    <tr><th scope="row" align="left">Shared folders</th><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left">Text clipboard and scroll wheel</th><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left">Seamless mode</th><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left">Automatic resizing</th><td align="center">Yes</td><td align="center">Quirks<sup><a href="#note-resize">1</a></sup></td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left">Hardware cursor</th><td align="center">Quirks<sup><a href="#note-cursor">2</a></sup></td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left">Audio playback</th><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left">Microphone input</th><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left"><a href="docs/guide.md#networking">Ethernet</a></th><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left">Modem</th><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left"><a href="docs/guide.md#the-serial-port">Serial port</a></th><td align="center">Yes</td><td align="center">Quirks<sup><a href="#note-serial">3</a></sup></td><td align="center">Quirks<sup><a href="#note-serial">3</a></sup></td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left"><a href="docs/guide.md#printing">Blue Printer (PDF)</a></th><td align="center">Quirks<sup><a href="#note-printer">4</a></sup></td><td align="center">Quirks<sup><a href="#note-printer">4</a></sup></td><td align="center">LaserWriter 8 + spooler<sup><a href="#note-printer">4</a></sup></td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left"><a href="docs/guide.md#usb-devices">USB passthrough</a></th><td align="center">N/A</td><td align="center">N/A</td><td align="center">Quirks<sup><a href="#note-usb">5</a></sup></td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left">USB storage</th><td align="center">N/A</td><td align="center">N/A</td><td align="center">N/A</td><td align="center">N/A</td><td align="center">Quirks<sup><a href="#note-usb">5</a></sup></td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left"><a href="docs/guide.md#3d-graphics">QuickDraw 3D and RAVE</a></th><td align="center">Quirks<sup><a href="#note-rave">6</a></sup></td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left">OpenGL</th><td align="center">N/A</td><td align="center">N/A</td><td align="center">N/A</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left"><a href="docs/guide.md#game-controllers">Game Controllers</a></th><td align="center">N/A</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
    <tr><th scope="row" align="left"><a href="docs/guide.md#pippin-titles">Pippin titles</a></th><td align="center">N/A</td><td align="center">Yes<sup><a href="#note-pippin">7</a></sup></td><td align="center">Yes<sup><a href="#note-pippin">7</a></sup></td><td align="center">Yes</td><td align="center">Yes</td><td align="center">Yes</td></tr>
  </tbody>
</table>

<a name="note-resize"></a><sub>1. System 7.5.3 [crashes on the fourth resolution change](docs/guide.md#system-753-crashes-after-the-screen-changes-size-a-few-times). Keep the window at one size or restart before the fourth change.</sub><br>
<a name="note-cursor"></a><sub>2. On System 7.1.2, Blue uses a software cursor when the modem is off.</sub><br>
<a name="note-serial"></a><sub>3. On System 7.5.3 and Mac OS 8.1, set AppleTalk to Inactive in Chooser and restart to free the [serial printer port](docs/guide.md#the-serial-port).</sub><br>
<a name="note-printer"></a><sub>4. On System 7, choose [ImageWriter to PDF](docs/guide.md#system-7-printing) and print in Faster or Best mode. The original 7.1.2 SimpleText crashes; use the copy from 7.5.3. On 8.1, [set up TCP/IP](docs/guide.md#networking) and enable LaserWriter 8 and Desktop Printer Spooler.</sub><br>
<a name="note-usb"></a><sub>5. In Old World Mode, [USB passthrough](docs/guide.md#usb-devices) requires Mac OS 8.1 and USB extensions. For USB disks on 8.6, install Apple's USB Mass Storage Support 1.3.5.</sub><br>
<a name="note-rave"></a><sub>6. On System 7.1.2, [QuickDraw 3D RAVE](docs/guide.md#3d-graphics) worked on its own. The full QuickDraw 3D 1.5.3 installation could crash Finder.</sub><br>
<a name="note-pippin"></a><sub>7. On System 7.5.3 and Mac OS 8.1, install the [guest tools](docs/guide.md#pippin-titles) for experimental Pippin support. Games on these systems are untested.</sub>

## Documentation

The [user guide](docs/guide.md) covers [keeping your settings](docs/guide.md#keeping-your-settings),
[sharing files](docs/guide.md#the-shared-folder), [connecting devices](docs/guide.md#devices)
and the [command line](docs/guide.md#command-line-reference).

See [how Blue works](docs/architecture.md), [build it from source](docs/building.md),
or browse the [full documentation](docs/README.md) and [acknowledgements](docs/README.md#acknowledgements).

## License

Blue is free software: you can redistribute it and/or modify it under the
terms of the GNU Affero General Public License, version 3 only (AGPL-3.0-only),
as published by the Free Software Foundation. It comes with no warranty: see
[LICENSE](LICENSE). The code it includes or bundles from others, and their
licences, are listed in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
Blue includes no Apple software, and isn't affiliated with Apple.

The AGPL asks that anyone who gives others a copy of Blue, or lets them use a
modified Blue over a network, also gives them its source. Blue's own is at
<https://github.com/mcbridet/Blue>, at the tag of each release. Versions of
Blue up to v2026.11.4 were released under the GPL, version 2 only, and stay so
for whoever has them.
