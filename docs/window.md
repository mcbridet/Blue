# The window

How Blue's window works: drawing the Mac's screen, its scale, the
keyboard and mouse, game controllers, the menu (F12), the prompts and the status bar. How to
use them is in the [user guide](guide.md#using-blue).

## Drawing the screen

Blue's window is an SDL2 window, loaded at run time (`src/display.c`; no build
dependency, headless without it; Blue.app's or the AppImage's own SDL2
first, then the system's, on macOS also in Homebrew's and MacPorts'
directories, which aren't searched for bare library names: `src/hostlib.c`;
redrawn only when the screen, the pointer or the status bar changes;
drawn at the display's full resolution, so high-density displays don't
blur it). The window has a thread of its own, the process's main thread
(where SDL wants windows, events and drawing on macOS), and the Mac runs
on another: up to 60 times a second (and when each of a 3D game's frames
is due) the Mac hands over a frame, the rows of the screen that changed
copied into the window's copy of the framebuffer, and goes on while the
window converts, uploads, draws and presents it (about a millisecond
later); the window's input reaches the Mac through a queue. The Mac
doesn't compare the whole framebuffer to find what changed: its pages
are watched for writes (in the JIT's view of guest memory they're
write-protected, and the first store to one, whichever way it comes, is
seen and lets the page go; see [fastmem](jit.md#memory-fastmem)), so only the pages written since
the last frame are compared with the copy, a host page at a time (16 KB
on Apple silicon). A page written in most frames (a game's, a movie's) is
compared rather than watched, until it has stayed the same for 8 frames:
being seen written costs several times what comparing it does.
`BLUE_WINDOW_COMPARE=1` compares the whole screen instead. The rows that
changed are converted into the 32-bit format renderers take as it is
(ARGB8888: a byte swap at 32 bits per pixel, the 5-bit channels widened
at 16, the CLUT expanded to 32-bit colours at 8 and fewer), uploaded,
and drawn again in the scaled copy below (all of it when the mode or
colours change, and once a second if nothing has). A screen the window's
own size at its scale is drawn at exactly that (see [the scale](#the-scale));
others are scaled to fill the window above the status bar, keeping their
shape: whole multiples exactly, other sizes by drawing at the multiple
above on the GPU and filtering that down, so every screen pixel comes
out the same size with edges blended over at most one window pixel.
`--integer-scale` uses whole multiples only (with a border if need be).

## The scale

In a window, each of the Mac's pixels is a whole number of the display's
pixels, 1 to 4: the window's scale. Auto, the default, picks the number
that brings Mac OS nearest, in proportion, to 80 pixels per inch, as on a
1999 Mac's screen, from the display's own density: its physical size from
CoreGraphics on macOS; on Linux SDL 2's figure (the X server's or the
compositor's) or, under sdl2-compat, whose displays have no physical size,
the kernel's EDID of the display (`/sys/class/drm`). So 1x up to 113 pixels
per inch (a 27-inch 1440p display: 109), 2x up to 196 (a 27-inch 4K one:
163), 3x up to 277 (a 5K iMac: 218; a 14-inch MacBook Pro: 254), and 4x
above (a 13-inch MacBook Air made to look like 1710 x 1112: 299). Where the
density isn't known, or isn't plausible (a television giving its shape for
its size), it's the display's own scale: 1x, or 2x on a Retina display. It's
worked out again when the window goes to another display, and Blue says
what it found:

```
display: 218 pixels per inch: Auto's scale is 3
```

`--scale auto|1|2|3|4` sets it at startup, and F12's menu has it (Scale:
Auto (3x), 1x, 2x, 3x, 4x; Auto says what it chose). The menu, prompts and
status bar are in the window's own units (points), whatever the scale.

- With Blue Enhancements (see [guest-tools.md](guest-tools.md#blue-enhancements)) on System 7.1.2, System 7.5.3 or Mac OS 8.1 and later the screen follows the window:
  resized, the window asks Mac OS for its size in the display's pixels over
  the scale, rounded to what the display driver takes (the width down to a
  multiple of 8, at least 512 x 384, up to 8184 wide — switching to 16-bit
  Thousands above 4088 wide where QuickDraw's 14-bit `rowBytes` stops — and
  smaller, keeping its shape, if 64 MB wouldn't hold it), and that screen is
  drawn at
  exactly the scale, crisp, with a border of what the rounding left. A
  full-screen window on a 5K iMac is 1704 x 944 at 3x, with the status bar.
  A new scale changes the screen, the window staying as it is (as Mac OS
  resumes, chosen in the menu).
- **Seamless mode** (`--seamless`, `[display] seamless = on`, or the checkbox
  in F12 and Settings) uses a single borderless, transparent, click-through
  window sized to the display's usable work area once the Finder and Blue
  Enhancements are running: `src/seamless.c` walks the Layer Manager tree
  (`CurLayer` at `0x0A90` up to the root layer, then `subWindows` at
  offset 148 in Old World Mode or 164 on Mac OS 8.5 and later) to decode every visible
  non-Desktop window's `strucRgn` (`src/region.c`), unions open menus from
  `MBSaveLoc` (`0x0B5C`), the menu bar (`MBarHeight` at `0x0BAA`, only while
  Blue's window has focus) and pixels written outside windows while the mouse
  button is down (`DragGrayRgn` outlines, `TrackDrag`), zeroes pixels outside
  the mask to premultiplied `0x00000000`, and hands the YX-banded opaque
  rectangles to the host backend (`src/seamless_mac.m` on macOS via `NSWindow`
  + `CAMetalLayer` and `NSEvent` mouse monitors; `src/seamless_linux.c` on
  Linux via X11 `XShape` and Wayland `wl_surface` input/opaque regions loaded
  with `dlopen`). While F12's menu or a prompt is open, `ui_bounds()` includes
  its box in the clickable region without dimming the desktop behind it. Full-screen
  3D contexts, hidden menu bars and mouse capture suspend seamless mode until
  they finish. On systems with a fixed resolution, the display and the clickable
  regions scale together to fit the work area at the guest's aspect ratio.

  On macOS, `SDL_GetWindowWMInfo` identifies the guest's `NSWindow` for
  transparency and mouse events. The closed launcher can
  still be first in `NSApp.windows`. Applying transparency to that window
  left an opaque black desktop behind the guest windows, even though the
  Metal renderer had drawn transparent pixels. `tests/test_seamless_mac.m`
  checks both windows in turn with two hidden SDL windows.
- In **Mac desktop** mode, the window shows the screen at the scale: it opens at the
  screen's size times the scale, within the display (smaller, keeping its
  shape, if that doesn't fit), and a new scale resizes it. Resized by hand,
  it scales the screen to fill it (see [Drawing the screen](#drawing-the-screen)).
- `--integer-scale` keeps to whole numbers wherever the window scales a
  screen that isn't its own size (without Enhancements; while the window is
  being resized; a resolution chosen in Mac OS that doesn't fit the
  display), leaving a border rather than filtering; a window that doesn't
  fit the display at the scale is the largest whole multiple that does.
  With the screen following the window it changes nothing: that screen is
  drawn at the scale anyway.

## Keyboard and mouse

By default, the GUI key (Command on a Mac keyboard, the Windows or
Super key on a PC's) is Mac OS's Command key, Alt is Option, and Control
is Control. **Input → Swap Option and Command** (`swap-option-command = on`
in `[machine]` or `[machine NAME]`, off by default) exchanges Alt and GUI
on each side for the guest keyboard and the controller mapping dialog's
**Press a Key…**. Existing controller bindings and input scripts keep their
ADB codes. Both Commands send a single ADB `0x37` press and a release
when the last one comes up. Left and right Option have independent raw
codes `0x3A` and `0x7C`. A change takes effect once all four keys are up.
Physical GUI still drives the macOS shortcut cleanup, and Blue's menu,
text fields and mouse release shortcut still use the host keys.

**Input → Keyboard** (`keyboard =` `extended`, `standard`, `extended-iso` or
`standard-iso` in `[machine]` or `[machine NAME]`; `extended` by default) is
the ADB keyboard's handler ID: 2, 1, 5 or 4. Mac OS reads it as it starts up
and chooses its key map by it, so a change needs a restart. With an ISO
keyboard the window's keys left of 1 and next to left Shift send `0x0A` and
`0x32`, with an ANSI one `0x32` and `0x0A`. The extended keyboards also take
handler 3, which a program can ask for to tell the right Shift, Option and
Control keys from the left ones. In Old World Mode those send the left keys'
codes until then, as Apple's keyboards do; later systems get their own codes
with any handler. Input scripts' `key` codes aren't changed.

The left mouse button is the Mac's; the right one is a
Control-click (Control pressed, a click, Control let go), for Mac OS 8's
contextual menus, while the Mac's cursor shows, unless that's turned off
(Blue's menu, or `--no-right-click`) or a game has the mouse (below): then
it's the second button of the Mac's USB mouse (below), which games that read
a USB mouse's buttons see. A press made before the option was turned off still
comes up as it began, so Control never stays down (`right_click_acts()` in
`src/mouse.h`). The scroll wheel's turns come in parts of
a line (SDL's precise amounts, SDL 2.0.18 and later: a mouse wheel's
notch a line, a trackpad's two-finger scrolling in tenths), up and down
(and left and right for a sideways wheel) as the host has them, natural
scrolling included. Mac OS 8 and 9 had no scroll wheels: with Blue
Enhancements the lines scroll the window under the pointer by its scroll
bar ([guest-tools.md](guest-tools.md#the-scroll-wheel)), and otherwise
they're the arrow keys, a press (down and up) a line, which scroll many
windows of the time (the Finder's move the selection). Again not while a
game has the mouse, where the arrows would move the player. F12 is Blue's
own (the menu), and isn't passed on.

A keyboard's volume keys (up, down and mute) are Mac OS's, as the Apple
Adjustable Keyboard's were: that keyboard had them on an ADB device of
their own (address 7, handler 2: 3 up, 2 down, 1 mute), which Mac OS has
handled itself since System 7.1, changing its volume with a click to hear
it by (`src/adb.c` has it, and `adb_key()` sends it ADB codes 0x48, 0x49 and
0x4A, which later keyboards use for them). The eject key does what it does
on a Mac: Mac OS puts the disc away and ejects it (the first CD-ROM drive's
with one in, else the floppy disk), unless it has files open on it
(`eject_key()` in `src/nk.c`, with the code that puts the shared folder's
volume away: [drives.md](drives.md)); one it hasn't mounted is taken out.
On macOS, macOS keeps these keys for itself.

Every Command-key combination is Mac OS's, on macOS too. SDL makes a menu
bar of its own when it starts (`CreateApplicationMenus()` in SDL 2.32.10's
`SDL_cocoaevents.m`, and SDL3's under sdl2-compat; whenever it makes the
application object, so not even an earlier menu bar stops it), whose key
equivalents acted on Blue as well as reaching Mac OS (SDL sees a key
before AppKit offers it to the menu bar): Command-Q (Quit, SDL_QUIT) and
Command-W (Close) ended the run at once, Command-H hid Blue, Command-M
minimised the window, Control-Command-F made it full screen, and AppKit
added Option-Command-W and -H. Once SDL is up, Blue puts its own in place
(`src/menubar_mac.m`): the application menu alone, About Blue, Hide Blue
and Quit Blue, without key equivalents, and no Window menu. Nothing else in
SDL acts on Command keys (its views' `keyDown:` do nothing, and no hint
changes that). The windows without a Mac OS, the launcher's and the one that says a
startup disk is missing, give Hide Blue and Quit Blue their Command-H and
Command-Q (`display_shortcuts()`), and the Mac's window takes them away again
as it opens, whichever of those it was opened from (the launcher's window is
the same window: that it didn't once left Command-Q quitting Blue, asking
first, instead of reaching Mac OS).
macOS keeps its own (Command-Tab, Command-Space, the screenshot keys).

The Mac's cursor goes where the host pointer is (the low-memory mouse
globals are set, as SheepShaver does), until Mac OS has had its cursor
hidden for 0.3 s, as games hide it: then the pointer is captured and its
motion goes to the USB mouse once Mac OS is reading it (below), else to the ADB mouse,
which is where InputSprocket and games read it (Unreal Tournament's mouse
didn't move otherwise), until the cursor shows again. Control-Option (Ctrl+Alt) lets the pointer go, as does
switching away from the window; a click in the window captures it again
(the guest doesn't get that click), and so does the cursor showing and
hiding again. The window's title says so while it's captured.

### The USB mouse

Outside Old World Mode, a run in a window (in real time, not scripted) plugs a mouse of Blue's own into
the USB controller (`src/usbmouse.c`, `BLUE_USB_MOUSE=1` does it for any
run): a HID boot-interface mouse with three buttons and a wheel, on a third
root hub port that's only for it (`OHCI_MOUSE_PORT`; the two external ports are
for devices of yours, see [devices.md](devices.md#usb)). Mac OS finds it as it would
a mouse of the time, and when it has begun reading it (a transfer on its
interrupt endpoint, `usbmouse_active()`), the buttons go there as well as
to the ADB mouse that the Mac has anyway: the left button (and the middle one,
which only a USB mouse has), the right one when it isn't a Control-click, and,
while a game has the mouse, its motion and the wheel's lines (the wheel
otherwise is the guest tools' or the arrow keys, above). Until Mac OS reads it, or
without Mac OS's USB support, everything is the ADB mouse's, as before.
Its reports are 4 bytes (buttons, x, y, wheel), motion beyond 127 in a report
going in the next; button changes are kept in order, so a quick press and release
are two reports. A script has `usbbutton N [down|up]` (0 left, 1 right, 2
middle; no word is a press and a release), `usbmotion DX DY` and `usbwheel N`
for it, which plug the mouse in for the run, as `BLUE_USB_MOUSE` does.
`tests/test_usbmouse.c` has its descriptors, polling and reports.

## Game controllers

The window takes game controllers through SDL2's GameController API
(loaded with the rest of SDL; `src/display.c`), with its subsystem
started after the video's: the pads SDL recognises (its database of
mappings covers Xbox, PlayStation, Switch and most others), up to four,
each plugged in at startup or later (`SDL_CONTROLLERDEVICEADDED`) opened
and numbered 0 to 3 (with its kind, SDL's GUID, for its mapping), and
closed again when it goes. The hint
`SDL_GAMECONTROLLER_USE_BUTTON_LABELS` is off, so that SDL's A is the
bottom face button on every pad, a Switch pad's included. Their buttons
and axes reach the Mac's thread through the window's input queue
(`DISPLAY_EVENT_PAD_*`, a stick's run of moves made one), and go to the
ADB keyboard and mouse there, by Blue's mapping or a Pippin title's, and
to games that use InputSprocket, as [input.md](input.md) describes, or
nowhere, as the checkbox in Controllers says; the dialog lists the pads
by SDL's names for them, and which mapping they follow. SDL only reports a pad's input while the window has the focus (and lets
go of what was held when it loses it); a script's virtual pads (below)
are taken in the background too. SDL's own look at the pads as it waits
for events is turned off (`SDL_AUTO_UPDATE_JOYSTICKS`): while there was a
pad, that wait polled every millisecond, a twentieth of a core. The window
looks at them itself, every 8 ms while there's one, and otherwise as it
looks round (at least every quarter of a second), for pads plugged in.

An input script's pads (`pad` commands, see
[debugging.md](debugging.md#input-scripts)) are SDL's virtual game
controllers in a window (SDL 2.0.14 and later), which come and go and send
their events as real ones would, the host's own pads being ignored in a
scripted run; without a window, or virtual controllers, they're put in
directly.

## The launcher

Opened from the desktop (Blue.app or an AppImage double-clicked: no terminal
to say anything in), or with `blue launch`, Blue has no Mac to show yet:
its window is the launcher, where the machine to start is chosen (see the
[user guide](guide.md#opening-blue-from-the-desktop)). It's drawn by
`src/ui.cpp` as the menu and prompts are (the Platinum look is described
below). The machine menu is at the top right. The sidebar selects Drives,
Mac & Startup, Display, Sound, Input, Network, USB & Serial or Modem. Up
and Down change the selection; Tab moves into the controls. `page_icon()`
draws the shaded icons at the display's density. In a narrow window only
the icons appear, with labels on hover. The options pane scrolls separately
so the list stays in place. Start and the reason a Mac can't start are
below the pages.

On Drives, the arrows send `UI_LAUNCH_MOVE_DRIVE` with the row index
and a step of -1 or +1. The launcher swaps adjacent drive entries, saves
the new order and checks the startup disk again. A saved `boot-device`
still names a drive slot and partition. Moving an image can change which
image occupies that slot. In Settings the change waits for a restart.

<p align="center">
  <img src="images/launcher-display.png" width="680" alt="Display settings: scale, status bar, desktop mode and 3D acceleration">
</p>

The window's thread draws it and takes its input; `src/launcher.c` runs on
the machine's thread, as the machine does, and keeps the machine chosen
(`struct settings_machine`, settings.h) in the settings file, the file read
and written whole as it's for the menu's settings, after each change.
What's done in the window comes back as a `DISPLAY_EVENT_MENU_ACTION` with
`UI_LAUNCH` (`ui_launch_event()` says what: a button, a radio, a switch),
and the launcher hands the window what to show (`display_launcher_state()`,
a `struct ui_launcher`) when it changes. A file, folder or place for a new
disk is chosen in [Blue's file browser](#the-file-browser) (on the window's thread),
and comes with the event; a path or a name typed (a ROM file's, a machine's)
comes with it as its `text`. A dropped file is a shared
folder if it's a folder, a floppy if `floppy_check()` takes it, a CD if its
name says so (`.iso`, `.toast`, `.cue`, `.dmg` and the like) or it has ISO
9660's mark in its sixteenth sector, else a disk.

The launcher checks whether the Mac can start with `machinecfg_check()` in
`src/machinecfg.c`. Normally `startup_rom()` looks for a Mac OS ROM file on
the drives, honouring the NVRAM file's boot-device if there is one. When
you choose a ROM, Blue checks that file directly. Changing the drives,
startup files, Old World Mode or NVRAM switch triggers a new check. An
image that isn't there says so, in red, and stops Start (the saved machine
isn't started from another disk). The shared folder and the temporary startup
floppy each take one of the Mac's eight disk slots.

<p align="center">
  <img src="images/launcher-settings.png" width="680" alt="Mac & Startup with G3 and G4 processor choices, memory and startup options">
</p>

**Mac & Startup** saves CPU Throttle, Fast Start, Idle Sleep, JIT Compilation,
Fast Memory and Loop Optimisation for the next start. Turning off JIT Compilation
disables the last two controls and keeps their saved values. The F12 menu's
CPU Throttle changes the current session.

**File paths** (`launch_file()`): Mac & Startup > Advanced holds the ROM
and NVRAM paths. Modem holds the phone book. Each has a text field,
Choose... and Clear. `UI_LAUNCH_SET_FILE` comes with the text typed and
`UI_LAUNCH_CHOOSE_FILE` with the path chosen, and both go through `set_file()`
in `src/launcher.c`: a ROM, System Enabler or phone book must be there and be a file, the NVRAM
file only needs its folder to be, and a path is made whole (`~` is the home
folder; one that doesn't start with a slash is from where Blue is). What's wrong
is said and the machine's left as it was. The window keeps what's typed apart
from what the machine has, and has the field follow the machine only when
that changes. A missing ROM, selected enabler or phone book stops Start, as an image does,
and the status line names the page where you can replace or clear it.

**[Old World Mode](../README.md#old-world-mode)** shows separate Startup
ROM and System Enabler pickers. Each path is saved per machine. Start
requires a compatible ROM. System 7 also needs the matching enabler if
it's missing from the System Folder. Retail 8.1 can use the ROM alone.
A change in a running Mac takes effect after a restart.

`oldworld_required()` in `src/oldworld.c` reads the System file's `vers`
resources from the blessed startup folder. When the mode is off, the
launcher disables Start for an early system and names the drive and the
setting to change. Direct boots and restarts check too, including with an
external ROM. An explicit startup selection takes priority; otherwise the
first bootable System Folder decides. Secondary data disks don't count.
The check is read-only.

When changes are needed, `oldworld_start()` builds a private HFS volume
with the original boot blocks, catalog IDs and file forks, adding the
matching user-supplied enabler and applying the version-specific fixes.
The selected ROM is loaded separately. Patched CDs use a temporary file; a writable installation
that needs changes gets a persistent `.old-world.img` sibling. The original
is left in place. Blue checks the marker and source volume header in the
last sector of a companion before reusing it.

<p align="center">
  <img src="images/launcher-network.png" width="680" alt="Network with two forwarded ports and the Mac's connection details">
</p>

<p align="center">
  <img src="images/forward-dialog.png" width="360" alt="The box that asks for a port to forward: TCP or UDP, the port of your computer and the Mac's, and whether other computers may connect">
</p>

**Network, Modem and USB & Serial** (`launch_network()`, `launch_modem()`
and `launch_usb()`) share the machine's saved settings (`forward`,
`modem_listen`, `serial` and `usb` in `struct settings_machine`).

- *Ports forwarded to the Mac* (`UI_LAUNCH_FORWARD_ADD` with the text `tcp 8080 80`,
  `UI_LAUNCH_FORWARD_REMOVE` with the row). The box asks for TCP or UDP, the two
  ports and whether other computers may connect; the launcher parses the text
  (`settings_forward_parse()`, the same as `--forward`'s and the file's), asks
  the host whether it can have the port (`net_forward_check()`: it binds it and lets go, so
  that "in use" and "needs more rights" are said as they're added, and not kept
  if they are), and keeps it. 16 at most; the same host port, kind and address (or
  all addresses) twice isn't kept.
- *Incoming calls on* (`UI_LAUNCH_MODEM_LISTEN`): `[ADDRESS:]PORT` as
  `--modem-listen` has it (`settings_listen_ok()`), or none. Like the other things
  the modem is made with, a change is for the Mac's next start (`machinecfg_restart_needed()`).
- *Serial port on* (`UI_LAUNCH_SERIAL`): the host device the Mac's serial port is on, typed (a
  device's path, or `pty`, a pseudo-terminal Blue makes: `serial_spec_ok()`), or chosen from
  **Choose...**, which lists "none", a pseudo-terminal, ImageWriter to PDF
  (`imagewriter`, in Old World Mode) and the host's serial devices
  (`serial_list()`, listed again with the USB devices' Refresh), the current one ticked. The Mac has
  the port in its device tree from the start, so a change is for the next start too. In a run
  the field's tooltip says what the port is on, or why it has no device, which Settings also says once.
- *USB devices* (`UI_LAUNCH_USB_SET` with a row's spec, `UI_LAUNCH_USB_REFRESH`): the
  USB list requires Mac OS 8.1 or later. In Old World Mode the launcher
  caches the System version from the startup disk check. Both the running
  guest and the staged configuration must allow USB for live changes.
  Otherwise Refresh lists only serial devices and saved choices stay in
  the settings file. When USB is available, the
  rows are your computer's devices (listed by a source: the launcher's own libusb before a
  Mac, started when the page is first shown and let go of before the Mac starts; in a
  run, the machine's, `launcher_usb_source()`, which also says which are on the Mac's ports)
  and, after them, the devices the machine has that aren't plugged in, by the name
  they had when they were ticked. A tick keeps `device = VID:PID NAME` (the
  device's IDs, so that it's found again wherever it's plugged in; a spec that
  was given as `BUS-PORT`, by `--usb`, stays as it was). When both ports
  are taken, the tooltip explains why a third device can't be ticked.
  The page lists the devices once as it comes up (`ui->devices_shown`)
  and when Refresh is pressed, not on every frame, since listing is libusb's work.
- *The network:* `net_info` says what the Mac sees (`net.h`'s addresses), or why there's
  no network behind it (libslirp can't be loaded; it's off), shown in red then. In a run,
  `nk.c` writes it (the packets so far) and says why the run has none.

In a run, the machine's changes that need no restart are made at once
(`settings_live()` in `src/nk.c`, after `launcher_do()` has changed the machine): a device
ticked is taken (`usb_take()`: macOS's password for one its own driver has, as the
menu's Connect asks) and one unticked goes from its port; and the ports forwarded are put in
place again (`net_forwards_set()`, which takes the ones there are away first, then
adds each: libslirp's `slirp_remove_hostfwd()` and `slirp_add_hostfwd()`, on the
machine's own thread, which is also the one that services the network, so nothing
needs a lock). A port that couldn't be is said in Settings' news line. At a Mac's start
the same are made from the options (`machinecfg_apply()`): `forwards_set()` after the
network starts, `usb_startup()` for the devices, which is before the Mac's clock starts and
waits (`usb_take()`'s `wait`) for the password of a device macOS's own driver has: the helper is
started with `usbremote_start()`, whose dialog is on a thread of its own, and `usbremote_wait()`
blocks until it's ready or has failed. A refused password leaves the Mac to start without that
device, and `usb_declined` keeps the next from asking again. A device ticked in a run is taken
without waiting (the Mac is up already), and a helper a run that's applying settings had is kept
for the next (`kept_usb_helper`), so the password's asked for once.

**Several machines** (`machine_control()` and `machine_dialog()`, with
`machine_op()` in `src/launcher.c`): the settings file has a machine chosen, which is
what everything else here changes, and the others as spares (settings.h); the
button at the right of the pages is a pop-up of their names, the one chosen
first, then the rest by name, with a tick, and New Machine..., Duplicate...,
Rename... and Delete... below. Going to another is `settings_machine_choose()`,
a swap, so the machine chosen is always `machine`; the one that was is a spare, and a
machine with no name becomes "Mac" as it goes (a spare's name is its section's,
`[machine NAME]`, and a section `[machine ]` would be read as the first
machine's). New makes one with nothing in it, and Duplicate a copy, each with an NVRAM
file of its own named for it, beside the settings (a copy of the first's, if there was
one), and either is then the one chosen; Delete makes the first of the others by name the
one chosen, and takes the machine away from the file, not its images or NVRAM file. A
name is asked for in a box (`machine_dialog()`), which only
the launcher has: Settings in a run says which machine it's of, and the launcher
refuses a change of machine for a run (it would be a restart into another), as it does
for one started with options.

**About Blue** (`about_box()`): the version (`BLUE_VERSION`, version.h),
website, source, licence and credits.

Start closes the launcher's window and starts the machine on the same
thread (`start_machine()`, which `boot` runs too), in the same
`display_main()`: the machine opens a window of its own, SDL having been shut
down and started again in between (a window opened, closed and opened
again three times over with macOS's own driver did it without trouble). What the machine is, is what `boot` with no options
would start.

**Start this Mac as Blue opens** (Mac & Startup; `[launcher] skip` in
the settings file, the same for every machine) skips the launcher: `blue
launch` starts the machine chosen at once (`launcher_skip()`), without
opening the launcher's window, if it can start (the check Start makes);
if it can't, the launcher opens as usual and says why. The switch is in
Settings in a run too, to turn it off again.

### Testing it

`build/blue-tests ui` draws the menu, a prompt and the launcher (each page,
a missing image, no room, no way to start, the New Disk and Resize Disk boxes, file paths,
USB devices and port forwarding, the machine menu and its boxes, About, a prompt over it) and the file browser, with
SDL's software renderer into a surface, with no window or display,
and clicks and types at them: the places are from the pictures, which
`BLUE_TEST_UI_SHOTS=DIR` saves as PNGs (and `BLUE_TEST_UI_PIXELS=2` draws
for a high-density display, as in the user guide). `build/blue-tests launcher`
makes what's done in the launcher into the machine (the limits, what's
kept, images dropped, new disks, the files, what was used lately, the machines,
the ports forwarded, the modem's address, the serial port's device and the USB devices (from a source of the test's),
when the startup disk is looked at again,
and the machine of a run: see below) and runs the whole in a window of SDL's
dummy video driver, clicked with mouse events pushed to SDL. `build/blue-tests
browser` is the file browser's model, in a folder of its own making.

## The file browser

The launcher's Add Disk... and the rest, the Choose... buttons, and the menu's Insert...
(drives, in a run) all ask for a file, a folder or a place for one in Blue's
own browser (`src/browser.c` is its model, `browser_box()` in `src/ui.cpp` its
window), so that it's the same on every host and needs no other program. It
replaced the host's own chooser (`src/chooser.c` and `chooser_mac.m`: NSOpenPanel,
zenity or kdialog), which `BLUE_CHOOSER=host` in the environment has `display.c`
use instead; the browser is the only one on a host without one, and the launcher
and Settings can't tell which gave a path.

<p align="center">
  <img src="images/browser.png" width="560" alt="The file browser: places, a folder's contents with their sizes, and its buttons">
</p>

It's `struct browser`, kept by the window's thread (`display.c`'s `d->browser`, in
`ui_state.browser`, so that `ui_draw()` shows and changes it): a file (`BROWSER_FILE`),
a folder (`BROWSER_FOLDER`) or a file to be made (`BROWSER_SAVE`, whose name goes in a
field), the folder shown with its entries (folders first, then by name, not by case; hidden
ones with the checkbox; at most 5000), the selected one, the places (Home, Desktop, Documents
and Downloads where there are such folders, a place of the request's own, Computer, and
the volumes mounted: `/Volumes` on macOS; `/media/USER`, `/run/media/USER` and `/mnt` on
Linux), and what was used lately, shown as Recent. A path is made by its text alone
(`normalize()`: `.` and `..` are taken out without looking at links, so a link's name stays; `~` is the
home folder), and a path typed that's a file goes to its folder with it selected, and
for a save puts its name in the field. The button chooses what's selected (for a folder: that
one, or the one shown if none); it opens a folder that's selected in a file's browser (and says Open);
a save of a file that's there asks first (the button says Replace the second time), unless the
request says it may be (`existing_ok`: Mac OS's settings file is used as it is). Where a
folder can't be read it says why and stays where it was. `display.c` opens it where the last
of that kind was chosen (`browse_dir`) or, with none, where the newest of those used lately is.

Esc closes it, and a New Folder box over it first (`ui_wants_keys()` says the window's boxes
want Esc and the editing keys: the menu's Esc, which closes the menu, isn't theirs then).
Return is the default button's. Up and Down, Page Up and Page Down, Home and End move the selection,
typing finds a name by its start (a second of it, kept), and Backspace is the folder above, when no
field is being edited. A box that's over another is the one that gets clicks: the one under it is
dimmed, and `NoBringToFrontOnFocus` keeps a click on it from bringing it up over the box.

## Text fields

`text_field()` in `src/ui.cpp` is Mac OS 8's: white in a black frame, shadowed along its
top and left, drawn over Dear ImGui's `InputText`, which does the editing (the caret,
selecting with the mouse and Shift, Home and End, copy, cut and paste, undo). The window
gives it what it needs: SDL's `SDL_TEXTINPUT` events (text typed by the layout and input
methods, UTF-8, not the guest's keys) as `ui_text()` while the menu or launcher is up,
the editing keys (Backspace, Delete, Home, End, Page Up and Down, Esc, A, C, V and X,
for the shortcuts) as `ui_key()`, and the modifiers held as `ui_modifiers()` (Command on
a Mac, Control elsewhere is what Dear ImGui takes: it knows which). Copy and paste go to the
host's clipboard (`SDL_SetClipboardText()`, loaded as the rest of SDL is), where Blue's
clipboard sharing shows the text to Mac OS as it does any other.
A field gives a result when Return is pressed in it (which ends the editing) or it's left after it
was changed; Return is otherwise the default button's.

## Settings in a run

The menu's **Settings…** (F12) shows the launcher's eight pages in the
menu's place, for the machine that's running (`ui_state.settings`; `struct
ui_launcher` has `running`, `pending`, `armed` and `news` for it). It is the
launcher's box (`launcher_box()` in `src/ui.cpp`), with Done where the
launcher has Quit, and Restart Now… and Shut Down and Apply beside it. It
has its own place in the menu's layering: Dear ImGui puts a window that
appears in front, so the box is in front of the menu, which was opened in
front of a prompt that was waiting (the guest tools' offer, say), and is
usable over it, where the launcher's box, which a prompt is in front of, is
dimmed while one is up.

The machine is the same model as the launcher's (`src/launcher.c`), started
by `launcher_attach()` in `settings_start()` (`src/nk.c`) and kept on the
machine's thread; it differs in what it's compared with. `running` is
the machine the run was started with, and `pending` is
`machinecfg_restart_needed()`: whether what's chosen differs from it in what only a
restart changes (processor, memory, drives, floppies, shared folder, ROM file, NVRAM,
the network, modem, sound and GPU switches; a switch not given is what it is
without the file, and 128 MB is memory not given). The window's scale,
whole-number scaling, status bar and seamless mode aren't compared: they're the window's
own, which `display.c` and `nk.c` change as they're chosen (`UI_SCALE`,
`UI_STATUS_BAR`, `UI_INTEGER_SCALE` and `UI_SEAMLESS`), and keep like the rest. So are the
right button's Control-click and the microphone (`UI_RIGHT_CLICK`, `UI_MIC`, the
live actions on Input and Sound), which aren't a machine's at
all but the settings file's own (`[mouse]` and `[sound]`), the same for every
machine: in the launcher before a Mac they're switches of their own
(`UI_SWITCH_RIGHT_CLICK`, `UI_SWITCH_MIC`) that `launcher_do()` changes in the
file's settings and keeps, not in `settings_machine`; in a run they act on the
running Mac, as the menu's do, since the launcher's copy of the file may not be
the run's (a run started with options has a copy of its own). When the run
is the saved machine (`nk_boot_options.saved_machine`: the launcher's Start, `boot`
with no options that say what the Mac is, or `--save`), `running` is the
file's machine, made absolute, rather than made again from the options (which
would call a path as it was typed or the empty CD-ROM drive a window adds a
change), and what's chosen is kept in the file. Otherwise the run is a
session: the model has a private copy, `keep()` doesn't write it, and the box
says "This run only".

Apply ends the run and starts the machine again from what was chosen.
`nk_boot()` returns `NK_APPLY` with the machine in `nk_boot_options.apply` (with
`apply` NULL, as in a run without a window or in instruction time, there's
no Settings), the window and the drives having been let go of, and
`run_applied()` (`src/main.c`) takes the options back
(`machinecfg_reset()`: everything `machinecfg_apply()` sets, and where the
ROM came from, which a machine with a ROM file of its own would otherwise
find a startup disk's) and puts the machine in them, then `start_machine()`
runs it as the launcher's Start does: on the same thread, in the same
`display_main()`, a window of its own. It is a loop, as often as Settings
are applied. Restart Now… does it after confirmation, as Restart's reset does (Mac OS isn't
shut down). Shut Down and Apply presses the power key as Shut down… does and
waits (`apply_on_off`): the run ends as it always does when the guest powers
off (`rtas.power_off` or `cuda.power_off`), and is applied then, not if it
ended otherwise (Turn off, closing the window). The guest's own question can be
cancelled; the run is then still waiting to apply, until what's chosen is what's
running again (`settings_state()` takes it back).

Where `restart_machine()` starts the same machine again (Restart in the
menu, Mac OS restarting), it keeps `conf`, `running` and `apply_on_off` as
it keeps the rest of what the menu changed.

### Testing it

The same tests as the launcher's: `build/blue-tests ui` has the menu with and
without Settings, the box as a run's (the pages, the live controls, Apply
off or on, a startup disk that can't start, the machine waiting for Mac OS
to shut down), a tooltip that was showing as the box opened (nothing is
left of it), and Settings over a waiting prompt; `build/blue-tests settings`
has `machinecfg_restart_needed()` and `machinecfg_reset()`, and `launcher`
the machine attached to a run (a saved one and a session's).

The whole of it has been run on a clone of a Mac OS 9 disk, under
`SDL_VIDEODRIVER=dummy` and `SDL_AUDIODRIVER=dummy` with `main()` renamed and
a thread pushing SDL's events (F12, clicks) from a script: memory
changed and applied now, applied after Mac OS shut down (the guest's own
question answered), applied twice over in a session run (64, 256, 512 MB,
the settings file left as it was), and from the launcher's Start. See
[findings.md](findings.md) (Settings in a run, and applying them) for what
the runs showed.

## The menu

F12 opens the menu (Dear ImGui's, from `third_party/imgui`, drawn over
the screen through the same run-time SDL2 by `src/ui.cpp`; SDL 2.0.18 or
later). The guest is paused while it's open. F12 resumes it. Esc backs out
one level and resumes from the main menu. Guest time doesn't count the
pause, so the Mac's clock is that much behind afterwards.

Resume, Screenshot and [Settings](#settings-in-a-run) come first, followed
by fullscreen, seamless mode, [scale](#the-scale), [removable drives](drives.md#removable-drives)
and [Refresh Folder](shared-folder.md#put-away-and-offered-again). Outside Old
World Mode, USB Devices opens `usb_menu()` for connections during this run. Controllers opens
`mappings()` with the [current mapping](input.md#mappings-of-ones-own) and
the switch for controller input. The menu keeps mouse capture, microphone
status and Hang Up during a call close at hand. Install Guest Tools and
About Blue sit above the power controls.

Shut Down sends the Mac's power key so applications can ask to save.
Restart resets the Mac and Turn Off cuts power. `confirm_power()` guards
both actions and Restart Now in Settings. Return and Esc cancel.

A box taller than the window (the menu in a small one, Settings) scrolls, with the
wheel, the keyboard and a scroll bar down its right edge, which is drawn only when
there's more than the box shows (`scroll_bar()`, from `end_box()`). It's Platinum's: an
arrow at each end of a trough, and in it the thumb, bevelled and gripped, which shows
where the box is in its contents and how much of them it shows. An arrow scrolls a line
(and again, while it's held), the trough a page, and the thumb follows the pointer. Dear
ImGui's own bar has no arrows and not that look, so `ui.cpp` draws and handles this one,
setting the box's scroll with `SetScrollY()` (applied with the next frame); the wheel and
the keyboard are Dear ImGui's.

The title bar mustn't scroll away, or be scrolled under (the keyboard would take a
focused button to where the bar hides it). So a box has a menu bar in Dear ImGui's eyes:
empty, and as high as the title bar (a frame, as a button is: `ui.cpp` checks that),
which `begin_box()` paints. The contents are cut under it and short of the box's frame
(`box_draw_list()` too, for what a widget draws outside itself, as a focus ring). The bar
goes where the box's margin is (16 units at the right, which a bar and the frame's inside
fill), so a box that doesn't scroll is as it was. `tests/test_ui.c` draws and uses it in a
window 300 high (`BLUE_TEST_UI_SHOTS`: `menu-scroll*.png`, `settings-scroll*.png`):
arrows, trough, thumb, wheel and keyboard.

## Quitting

SDL turns the window's close button (or the window manager's Close, on
Linux), Quit in the menu bar and the Dock, and logging out of macOS (a
Quit Apple event: SDL's application has `terminate:` send SDL_QUIT) into
SDL_QUIT, which the window passes on as `DISPLAY_EVENT_CLOSE`. Once Mac
OS has started up (the Finder has been the current application since the
Mac last started), Blue asks over the Mac's screen, as the guest tools'
offer does (in its place if that's showing, and with the menu closed): "Mac
OS is still running. Shut it down before Blue quits?", with Shut Down
(the default: the power key, as the menu's Shut down... presses, so Mac
OS asks and Blue quits when it turns itself off), Cancel (Esc: back to
the Mac, and to the offer if it was showing) and Turn Off (on the left:
at once). Asked again while it's asking, it goes on asking: Turn Off is
there, and a second click on the close button shouldn't lose anyone's
work. Before the Finder is up there's nothing to lose but a startup, so
Blue quits at once, as it does in scripted runs (whose input is the
script's) and with an SDL too old for the menu. Logging out of macOS
waits while Blue asks, and macOS gives up on the logout if Mac OS takes
too long. The run's last line says why it ended: `window closed`, `turned
off on quitting`, `turned off from the menu`, or `guest powered off`.

SIGINT and SIGTERM still end a window's run at once: SDL would make them
SDL_QUIT too, so while the window is open Blue has handlers of its own,
put in place before SDL's would be (SDL leaves alone a handler it finds,
as it does SIG_IGN, a background job's), and the window passes them on as
`DISPLAY_EVENT_QUIT` (`told to quit (SIGINT or SIGTERM)`).

## The look

The menu, the prompts (the guest tools' offer and news, and whether to
shut Mac OS down on quitting) and the status
bar look like Mac OS 8's Platinum, in the colours of Blue's site
(`site/style.css`), the same on macOS and Linux, in a window or
fullscreen: Platinum grey boxes in a black frame, bevelled (light top
and left edges, dark bottom and right), with a shadow and their title in
a striped title bar; bevelled, rounded push buttons, dark while pressed;
checkboxes whose check overhangs the box; radio buttons, round, with a
dot; etched lines between parts; and Bondi Blue for the checks, the
radio buttons' dots, the keyboard's focus ring and the processor's light
as it naps. A prompt has Blue's icon beside its text, as a Mac OS
alert has its icon, and its buttons below in Mac OS's order: the default
on the right, with Mac OS's thick ring around it, the other beside it,
and a third (Don't Ask Again) on the left. Return presses the default
button (Resume, in the menu), Esc the other (in the menu, Esc resumes);
Tab and the arrows move the focus ring, and Space presses the button it's
on. The UI uses Blue Platinum, an approximation of Mac OS 8 and 9's
Charcoal. `tools/fonts.py` draws the letters and digits on a 12-pixel
grid and uses Robin Casady's public-domain ChicagoFLF for punctuation
and extended characters. The font is rasterized at the display's density
(24 pixels to the em at 2x). The packed font in `src/font_data.inc` is
part of the source tree. Only regenerating it requires Python's fontTools.

## The status bar

The status bar (shown unless `--no-status-bar`; Settings > Display toggles it) sits
below the screen, Platinum like a Mac OS 9 window's edge, so the window grows by its height rather than covering
anything (fullscreen, or maximized, the screen fitted to the window
shrinks instead). It has lights for the disks, CD-ROMs, the floppy drive
(if there's one) and network, lit
for a tenth of a second whenever they move data (green, amber while a
disk is written; a light is dimmed if there's no such device), each with
what it read and wrote over the last second (the network's what it
received and sent, in bits; the disks' in bytes; a CD-ROM only reads),
and one for the processor, green as bright as the share of the time the
guest isn't napping, and softly blue for the rest, while it naps (with
idle sleep). Beside that is its speed: millions of instructions a second of
the time actually spent running them, as a clock rate (the Mac thinks it
has a 266 MHz G3, which runs about one instruction a cycle), worked out
once a second from a random 1 in 32 runs (timing each costs too much),
and not shown while the guest naps (busy less than a tenth of the time)
or the menu pauses it. A Microphone light, amber, is there only while
the host's microphone is open for Mac OS.
In narrow windows (640 wide, say) the names are shortened and the text
made smaller to fit.

## The rest of the host side

The host side also has PNG screenshots (`src/png.c`), NVRAM kept
in a file and real-time guest time (the window's, or `--headless --realtime`).

### Disks

`blue disk create` lays out an empty HFS volume the way Disk Initialization
does (`hfsck` from hfsutils accepts it). `src/hfs.c` also lays out the
shared folder's HFS volume, with B-trees of any size. With `--hfs+`,
`src/hfsplus.c` makes an HFS+ volume with 4 KB allocation blocks and
B-tree nodes, the allocation file, then the extents and catalog B-trees.
macOS's `fsck_hfs` accepts it, and Mac OS 8.5 and 9.2.2 mount it.

Mac OS 9 needs an HFS wrapper (TN1150) to start up from HFS+. This is a
software-locked HFS volume that marks the embedded HFS+ volume as bad
blocks. The Start Manager runs 'boot' resource 2 from the wrapper's System
file to mount the HFS+ volume. Without a wrapper, even Apple's own 9.2.2
volume shows the flashing question mark. `hfs_wrapper_write()` in
`src/hfs.c` puts the HFS+ volume 8 MB in (`HFS_WRAPPER_OFFSET`). That
leaves room to rebuild the wrapper as the disk grows to 128 GB without
moving the volume.

The wrapper starts out empty. Mac OS 9.1's installer expects a System
file there even before it installs Mac OS. Blue prepares the wrapper in
two stages, using resources from the user's copy of Mac OS:

- At startup, `fill_wrappers()` in `src/nk.c` passes the startup System's
  resource fork to `disk_wrapper_fill()` for writable disk images. For a
  new disk with an empty Blue wrapper and no System of its own, Blue builds
  a small System file and an empty Finder, blesses the wrapper's root and
  writes missing boot blocks. During installation the source is the CD.
- On each writable attach, `disk_wrapper_refresh()` keeps that System file
  until the HFS+ volume has its own. After installation it rebuilds the
  wrapper's System file from the blessed System Folder on the disk. Both
  stages use `hfs_wrapper_system()` to extract the resources, including
  'boot' 22460, which becomes 'boot' 2 in the wrapper.

`blue disk resize` and the launcher's Resize... grow an HFS+ volume with its image
(`disk_grow()` in `src/disk.c`, `hfsplus_grow()`): the allocation file
covers the new blocks (taking an extent of them if it must be longer), the
alternate volume header moves to the new end, an Apple partition map's
last HFS partition takes the room, and Blue's wrapper is laid out again
around the volume (a wrapper Mac OS made, with files of its own, isn't).
Both stop at 128 GB (`DISK_MAX_SIZE`).
