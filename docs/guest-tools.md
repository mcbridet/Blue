# The guest tools

Some things only code inside Mac OS can do. Blue's guest tools are that
code: Blue Enhancements (the screen following the window, the
clipboard, the scroll wheel, seamless mode's Finder **Go** menu), Blue 3D Engine, Blue's OpenGL libraries, Blue Pippin Library
and Blue Game Controllers. The installer also puts a desktop printer, Blue Printer, on the
Desktop (below), which is no code. This document describes how Blue offers and installs
them, and how each works. How to use them is in the
[user guide](guide.md#the-guest-tools).

## Offering and installing them

Blue offers the full set on Mac OS 8.5 to 9.2.2. In
[Old World Mode](../README.md#old-world-mode) the automatic offer, F12's
Install Guest Tools and scripted installation all select **Blue Enhancements**
and **Blue Game Controllers**. They add **Blue 3D Engine** from 7.1.2 and
**Blue Pippin Library** from 7.5.3. They leave Apple's OpenGL libraries alone. On 8.1
the installer also creates **Blue Printer** if it finds LaserWriter 8 and
Desktop Printer Spooler in Extensions. On System 7 the automatic offer waits for Finder to be
current with no visible dialog in front and for two seconds of idle time
without disk transfers. Finder can idle at the improper-shutdown warning
before rebuilding its desktop. A restart queued there can interrupt the rebuild.

In a window, Blue offers to install them: before Mac OS
starts it looks in the startup disk's System Folder (its folders,
Extensions whatever its name and Extensions (Disabled) among them) for
them, and once the Finder is up, if one is missing or isn't this version's
(both forks compared with what it makes), a box over the screen says so,
with Install and Restart (or Update and Restart), Not Now and Don't Ask
Again (below); Mac OS runs on meanwhile. On Install, Mac OS writes the files itself (see
[findings.md](findings.md), "Running code of Blue's in Mac OS on demand"): each goes to a temporary file in the folder it belongs in, which
then takes the old copy's place, so an error (a full or locked disk) leaves
nothing half written; a disabled copy is updated where it is and stays
disabled. An older Blue Enhancements that's running is asked to quit
first (its file is in use while it runs). Mac OS opens its file some
seconds before it first runs (on 9.2.2 after the Finder is up), so if the
installer still finds it in use as it replaces it, the copy written is
deleted, Enhancements is asked to quit (it does as soon as it runs), and
the installer goes in again once it has. Once everything is in place,
Mac OS restarts as Special > Restart does (Blue's installer sends the
Process Manager the Restart Apple event): programs are asked to quit, and
can ask to save their work first, or stop the restart (the tools are in
place then, and load at the next restart). CDs and floppies stay in their
drives through the restart (see [drives.md](drives.md#removable-drives)). Afterwards the tools load as
any extension does: Blue Enhancements runs, programs find the 3D engine
and Blue's OpenGL, and nothing is offered. If anything goes wrong, Mac
OS doesn't restart, and the box says what. This works on Mac OS 8.5, 8.6,
9.1 and 9.2.2 installed on disk images. The outcome is shown (the box stays
through the restart, until OK) and printed, short: a long list of tools is
counted, and folders are named without the volume and System Folder:

```
tools: installed 7 guest tools in "Extensions"; put the printer "Blue Printer" on the Desktop (choose Set Default Printer in the Printing menu to use it). Mac OS is restarting.
```

With the tools, the installer puts the desktop printer Blue Printer on the Desktop (see
[Blue Printer](#blue-printer)), once they are all in, if the Desktop has no item of that name; a
failure there is said in the same line (`couldn't put the desktop printer ... on the Desktop
(writing its files): the disk is full.`) and leaves nothing of it behind, and the tools stay and
Mac OS restarts all the same. Don't Ask Again writes no printer, and neither does an install
that fails.

Mac OS 9 has OpenGL libraries of Apple's with the names Blue's have
(OpenGLLibrary, OpenGLMemory, OpenGLUtility), so only one set can be
enabled. Once Blue's are in Extensions, the installer moves Apple's to
Extensions (Disabled) and says so (the offer says it will). If Blue's
are gone (deleted by hand) while Apple's are disabled, the offer is to put
Apple's back (Put Back and Restart) instead of installing Blue's, and
Blue's aren't offered again for the rest of the run. Checked on 9.2.2:

```
tools: installed Blue OpenGL Library, Blue OpenGL Memory and Blue OpenGL Utility in "Extensions"; moved Apple's OpenGL libraries to "Extensions (Disabled)". Mac OS is restarting.
```

Nothing is offered when the startup disk is a CD, an image attached
read-only, or a locked volume, nor without a window (`--headless`): an input script can
answer instead (`tools install`, `tools later`, `tools never`), and that
turns the check on; `tools install` restarts Mac OS too, and
instruction-time runs stay reproducible. The startup disk is the partition
the ROM file came from (with `--rom`, the first with boot blocks). In Old
World Mode Blue checks the actual startup volume, including a writable
`.old-world.img` copy if one was prepared. When comparing resource forks,
Blue skips only the system-reserved bytes 16–127: older HFS File Managers
write the temporary file's name and Finder information there.

The offer has a third button, on its left: Don't Ask Again. Blue then
doesn't offer the tools by itself on that disk again, whatever version
they are: Mac OS writes a small preferences file, "Blue Preferences", in
the startup disk's Preferences folder (through the installer, as it writes
the tools; text: `Offer the guest tools: no`), which Blue finds there as it
looks for the tools before startup. The choice goes with the disk, so
another system Blue starts has its own. Install Guest Tools... in Blue's
menu (F12) makes the offer any time there's something to install (it's
disabled otherwise, saying why), Don't Ask Again or not; installing the
tools deletes the file, so newer versions of them are offered again.
Deleting the file by hand does the same. In scripts, `tools offer` is the
menu item.

```
tools: Blue won't offer its guest tools on "MacOS9Lives" again (Blue Preferences in "MacOS9Lives:System Folder:Preferences" says so). To install them later, choose Install Guest Tools... in Blue's menu (F12).
tools: not offered (Blue Preferences: Don't Ask Again; Blue's menu, F12, offers them)
```

They can still be installed by hand: `blue tools create FILE` writes a
small volume, "Blue Tools", holding them, which `--cdrom FILE` attaches
(read-only); drag them onto the System Folder (the Finder puts them in
Extensions) and restart, as Blue's installer does. In Old World Mode copy
only the files listed [above](#offering-and-installing-them) for that system. The Finder shows each
tool with an icon of Blue's (custom icons: resource ID -16455 in each
file, with the Finder flag that says so), and the volume too (an
invisible file at its top, `Icon\r`). Each is described below.

Like the drivers, these are generated code fragments whose logic runs in
Blue through host calls (`src/tools.c`; but for the Pippin library's,
which only says where its AppleJack is).

## Blue Enhancements

We tested two-way text transfer, native Finder scroll bars and seamless mode
on System 7.1.2, System 7.5.3 and retail Mac OS 8.1, and resolution changes on
System 7.1.2 (15 in a row), 7.5.3 and 8.1. Other Old World releases use host
scaling until verified. **Known bug, 7.5.3:** the fourth switch of a run
faults in its Display Manager at `0xFFC8F512`, after it disposes handle
`0x5B3C`: it dereferences a stale pointer at `0xFFC8F510` (reading
`0xC1000129`). That happens at any spacing, on any sizes, with or without
Blue's repaint. It is left enabled, with a warning in the README.

On both tested System 7 releases, `DMSetDisplayMode` opens a colour port in
the calling process. Blue Enhancements runs in the background and had never
called `InitGraf`. In patched ROM 1.7.1 the port setup at `0xFFC90A84` reads
the source of `CopyRgn` from 130 bytes before the address stored at `A5`.
With that pointer zero, the address
wraps to `0xFFFFFF7E`, where four ROM bytes (`0xD74480BF`) became an invalid
region handle. The fault occurred before the driver changed the screen.

Blue Enhancements now locks a temporary handle for its lifetime, calls
`InitGraf` with the address of `QDGlobals.thePort` and checks the pointer
in its A5 world before allowing a switch. It also supplies a `VDSwitchInfoRec`
in the fourth argument of these systems' `DMSetDisplayMode`. Otherwise the
Slot Manager lookup leaves the depth at zero and the driver returns
`paramErr` (−50). Later systems keep the usual zero fourth argument.

On System 7.1.2 with patched ROM 1.7.1, opening the Sound control panel
also exposed stale 68k translations after a code resource was reloaded.
The reproduced fault was in `GetDialogItem`, reading `0x61BA61B8`, while
`AppendDITL` was loading `proc` −32511. It occurred with Enhancements
removed and with Blue's PowerPC JIT bypassed too. Flushing the ROM's
code cache after `LoadResource` allowed Sound to open. The wrapper checks
the caller's resource type and ID so it flushes only for that `proc` load.
Enhancements installs it on 7.1.2 in its locked temporary block, preserves
the call's registers and stack, and restores the previous trap on exit
unless another extension has patched over it. The guest file layout is
unchanged; an existing compatible Enhancements copy gets the workaround
when started with the updated Blue. The separate **Sound Out** crash on
both tested System 7 releases occurred without an output device. Blue
adds [Blue Audio](devices.md#sound) when preparing the HFS startup copy,
independently of the Blue Enhancements offer.

On all three systems a successful mode change can leave `GrayRgn` covering the menu
bar and open windows blank. On the front application's next event, Blue
intersects the desktop region with the screen below `MBarHeight`, calls
`PaintBehind` from the first window and redraws the menu bar.

With Blue Enhancements installed on a supported system, resizing the window changes the
screen's resolution to match once the window has stopped changing (its
size in the display's pixels over the window's scale, see [the window's
scale](window.md#the-scale); while it's being dragged, the window scales the screen), and the
Finder lays out the desktop again. A
resolution chosen in Mac OS (Monitors & Sound, or the Control Strip)
resizes the window instead. Mac OS starts a restart over at its own
resolution, so Blue goes back to the size the screen had once
Enhancements runs again (a window resized meanwhile asks for its own).
Without it, the window scales the
screen. It
also shares the clipboard ([below](#the-clipboard)), and makes the
scroll wheel scroll ([below](#the-scroll-wheel)). One installed by a
version of Blue from before the clipboard or the wheel isn't this
version's (so in a window Blue offers to update it), and it still
switches modes until then: its data carries its version, as the 3D
engine's does, so that Blue finds the older copy's data where it is
(each version's place, from its imports and entries), and says so. An `appe` only starts from Extensions, so
a CD's system can't run it; to try it there, `BLUE_TOOLS_APPL=1 blue
tools create FILE` makes the volume's copy an application the Finder
opens with a double-click.

## The clipboard

In a window in real time, Blue Enhancements shares the clipboard: text
copied in Mac OS is on the host's clipboard, and text copied on the host
is what Command-V pastes in Mac OS, in the front application, without
switching applications (tested: SimpleText, Note Pad, Scrapbook, the
Finder's names and Internet Explorer 4's fields on 8.5, SimpleText on
9.1). Mac OS keeps text in Mac OS Roman with CR line ends (`TEXT`), and
applications that know Unicode (Mac OS 9's MLTE) in UTF-16 too (`utxt`);
the host has UTF-8 with LF. Accents come out precomposed (macOS often
decomposes them), and characters Mac OS Roman lacks become something
close where there is one (½ "1/2", → "->", other spaces a space) or
else "?"; `utxt`, which Blue puts in the scrap too, has them all, for
applications that read it, and is what the host gets when an
application puts both. Styles (`styl`) and pictures aren't passed, nor
texts over 4 MB (Blue says so). How: each application has a scrap of
its own (the Process Manager hands it to the next one brought to the
front), and many keep a private one besides, such as TextEdit's, which
they take from the scrap only when resumed with "the clipboard has
changed". Enhancements patches ZeroScrap and PutScrap to see what
applications copy; puts the host's new text in the front application's
scrap just before it gets its next event (a GetNextEvent filter: some
read the scrap's size in low memory rather than asking); and posts it a
resume event saying the clipboard has changed, as the Process Manager
does when one switches applications. Keys typed in the window meanwhile
wait for that (at most half a second), so that a quick Command-V pastes
the new text. An application that puts its copy in the scrap only when
switched out (from a private scrap, at a suspend) reaches the host once
another Mac application comes to the front. Scripted runs have a
stand-in for the host's clipboard (`clipboard` and `print-clipboard`,
see [debugging.md](debugging.md#input-scripts)); other runs without a window (`--headless`), or in
instruction time, leave the clipboard alone.

## The scroll wheel

Mac OS 8 and 9 know no scroll wheel: Apple's mouse had none, and the
tools of the time (USB Overdrive, Kensington's MouseWorks) scrolled by
the scroll bars, as clicks on their arrows. Blue Enhancements does the
same, for the window under the pointer in the application in front.

The host's turns of the wheel, and a trackpad's two-finger scrolling,
come to the Mac's thread in parts of a line (`src/wheel.c`: SDL's precise
amounts, a notch of a mouse's wheel a line): the parts gather into whole
lines, a turn the other way starts afresh, and at most 16 lines wait each
way, so that a trackpad's swipe, its momentum and all, can't flood Mac OS.
Lines wait for the application in front, which has to look for an event
to take them; one asleep in WaitNextEvent would sleep on, so a key no
keyboard of the time had (F16) wakes it, and the GetNextEvent filter
takes that key away again. As the application gets the key's event (or a
null event), the filter, in its context, looks:

1. Is this the front process (GetCurrentProcess, GetFrontProcess,
   SameProcess)? If not, the lines wait.
2. The window under the pointer (FindWindow at the low-memory `Mouse`): it
   has to be in the contents of one of the application's windows,
   visible and highlighted (the one in front).
3. Its scroll bars that way, up and down (or across, for a wheel turned
   sideways): controls in its list as long and as wide as scroll bars
   are (Mac OS's 16, Appearance's small ones 11), with somewhere to go
   (active, the maximum past the minimum): the one under the pointer
   first, then those beside it, to its right (or below) first.
4. The arrow wanted, found with TestControl: up (or left) at the start,
   or else second from the end, where Mac OS 9's Smart Scrolling puts
   both; down at the end, or else second from the start.
5. The event becomes a click there: a mouse-down at the arrow, in the
   screen's coordinates, the button down. The application handles it as
   it would a click: FindWindow, FindControl, TrackControl with its own
   action procedure.
6. TrackControl's patch, seeing that click (the control and the process
   it was made for), calls the action procedure the application gives it
   (or the control's own, given -1) once for each line, as holding the
   button down on the arrow would, instead of tracking the mouse, and
   returns the arrow's part. An application without an action procedure
   (that scrolls by TrackControl's answer) gets a line a click, the rest
   another click each.

The application's procedure runs in its own click handling, with
whatever that sets up: calling SimpleText's from the filter itself, as
an action procedure seen earlier, crashed it ([findings.md](findings.md),
"Scrolling as the tools of the time did"). A click the application
didn't take to TrackControl by the next event (it looked with EventAvail,
say) is tried once more, then let go. Without a scroll bar under the
pointer (the desktop, a game's window), the lines are the arrow
keys, a press each, as they were before Blue Enhancements scrolled; a
scroll bar with nowhere to go (all of the document showing) takes them,
and so does a window in back. Lines not taken within a quarter of a
second of guest time (an application that doesn't look for events, a
game) are the arrow keys too. Without Blue Enhancements (or with a copy
from before), the wheel is the arrow keys at once.

Tried on Mac OS 8.5 and 9.2.2 in instruction time, with scripted turns
(`wheel DX DY` in an input script: lines, or parts of one, right and up;
see [debugging.md](debugging.md#input-scripts)) and screenshots:
SimpleText's long document and the Finder's windows (icons and lists, up
and down and sideways) scroll by their own action procedures, with the
pointer where it was; the desktop gets the arrow keys. `BLUE_LOG_WHEEL=1`
says where each turn went:

```
wheel: SimpleText: 3 lines down: a click on the scroll bar (-1,600,527,616)'s down arrow
wheel: SimpleText: TrackControl: 3 lines, by the program's action procedure
wheel: Finder: 2 lines right: nowhere to scroll
wheel: Finder: the pointer isn't in a window's contents (FindWindow: 0): the arrow keys
```

Carbon applications under CarbonLib get the same clicks (their scroll
bars are the Control Manager's too) rather than CarbonLib's own wheel
event (`kEventMouseWheelMoved`): telling them apart, and sending that to
the window's event target, would take CarbonLib's calls from inside each
application. Applications with scroll bars of their own drawing, that
aren't controls (some browsers' pages, some editors), get the arrow keys.

### Seamless mode's Finder Go menu

In [seamless mode](window.md#the-scale), the Finder's desktop backdrop (and
its icons) are cut out. Blue Enhancements (version 4) adds a **Go** menu to
the Finder's menu bar while seamless mode is on and the Finder is the front
application (`NewMenu` / `InsertMenu` / `DrawMenuBar` from the `GetNextEvent`
filter, removed again with `DeleteMenu` / `DisposeMenu` when seamless mode
turns off). Patching `MenuSelect` populates **Go** on click from the mounted
online volumes in `VCBQHdr` (`0x0356`, named with `SetMenuItemText` so
meta-characters in volume names are shown literally), followed by a separator
and **Trash**; choosing an item unhilites the menu bar and sends an `'aevt'`
`'odoc'` AppleEvent (`FSMakeFSSpec`, `FindFolder` for `'trsh'`, `AESend` to
`'MACS'`) on the helper's next wake. System 7.1's Finder ignores that event,
so Blue sends `'aevt' 'open'` with an alias made by `NewAlias` there.
When seamless mode engages, or when the
Finder comes to the front or Blue regains host focus while the Finder has no
visible windows, `nk.c` likewise asks the helper to open the startup disk
(never on `⌘W` while already focused in the Finder).

## Blue 3D Engine

Blue 3D Engine is a QuickDraw 3D RAVE drawing engine (put it in
Extensions). QuickDraw 3D's interactive renderer and RAVE games then find
an accelerator: it reports itself as an ATI engine (vendor 1, engine 5),
because games of the time, Bugdom among them, take nothing else for
hardware. Contexts draw to the screen or to memory, with textures and
bitmaps in the 16- and 32-bit formats, Z buffering, Gouraud shading,
perspective-correct and mipmapped texturing (modulate, decal, highlight),
fog, alpha test, the blend modes including OpenGL-style factors, and
depth-sorted transparency (`kQATag_ZSortedHint`). The host side
(`src/rave.c`) records each frame's drawing, a batch at a time, and while
the guest goes on recording the next, the GPU or a software rasterizer
draws it:

- In real time (the window, or `--headless --realtime`) the host's GPU draws, if it has
  hardware OpenGL 3.3 (`src/gpu.c`): in an off-screen context of its own
  (CGL on macOS, EGL without a window system elsewhere; `src/gl.c`,
  loaded at run time, so not a build dependency), on a thread of its own,
  and each frame is read back into the context's device in guest memory as
  before. The first context says which (`3d: drawing with OpenGL 4.1
  Metal - 91.7 (Apple M5)`). The pixels are those of the software
  rasterizer but for rounding in filtering (and at the odd triangle edge),
  and mipmapping, which is per pixel (trilinear with the Best texture filter,
  with anisotropic filtering where there is some). If OpenGL fails, the
  engine says so and goes on in software.
- Otherwise, a software rasterizer (`src/raster.c`) draws it in bands of
  rows on helper threads (with vertices snapped to 1/256 of a pixel, as
  GPUs snap them, and exact edges: triangles sharing an edge leave no
  gap and draw no pixel twice); the pixels are always the same, however many
  threads draw them, and it's built without the fused multiply-adds
  compilers use on some hosts (Apple silicon's), so instruction-time runs
  stay the same on every host. `BLUE_RASTER_THREADS` sets the number
  (default 3, counting the emulated processor's).

The rasterizer and the GPU take what Mac OS 9's OpenGL needs too: two
texture units combined in stages as OpenGL's texture environments combine
them, blend equations, colour masks, fog by a fog coordinate, a stencil
buffer and its test; RAVE's texture operations are such stages.

`--no-gpu` (or `BLUE_GPU=0`) draws in software in real time too;
`BLUE_GPU=1` draws with OpenGL in any run, a software renderer such as
Mesa's llvmpipe included. `BLUE_RAVE_FPS=1` prints the frame rate every
second, and `BLUE_LOG_RAVE=1` logs every call. [3d.md](3d.md) describes
the engine and both backends in full.

Frames for the screen come at most one a vertical blank of the display's
(60 a second of guest time), which shows no more; the iMac's 3D hardware
drew games no faster. The call that ends one (QARenderEnd) returns once
the display shows it: in real time the guest waits in it, taking
interrupts meanwhile; in instruction time guest time moves on instead.
Games of the time go wrong at the frame rates the host's GPU reaches:
Unreal Tournament's engine ticks its actors at least 5 ms at a time, so
at 400 frames a second its game, timers and match clock included, ran
at twice the speed (see [3d.md](3d.md#presenting-and-pacing)). Waiting, the host sleeps,
as when the guest idles (but guest time ahead of the host clock isn't
made up then: the game would show it). In a window in real time, the
window shows each such frame when it's due, so frames come at an even
pace.

The engine's data carries its version, so one installed by an older
version of Blue isn't asked for what it lacks: Blue says to install it
again (and a window offers to update it). How Bugdom and Unreal
Tournament use the engine is in [software.md](software.md#bugdom-and-unreal-tournament).

## Blue OpenGL Library, Memory and Utility

These are Mac OS 9's OpenGL libraries, as Blue's own, under
Apple's fragment names (OpenGLLibrary, OpenGLMemory, OpenGLUtility) with
Apple's exports, put in Extensions; on Mac OS 9 Apple's go to Extensions
(Disabled) meanwhile ([above](#offering-and-installing-them); installing by hand, move them there too). Their
calls are host calls (`src/opengl.c`), but for most of gl's: the
library's own code records those in a buffer in the program's memory,
done on the host all together at its next host call (a swap,
`glGetError`). A front end on the host (`src/glfront.c`, `src/gltex.c`)
does OpenGL's
fixed function, and it draws with the 3D engine's backend, on the GPU in
real time and in software otherwise, into the context's window (clipped
to its regions), the screen or an offscreen buffer, when it's swapped.
They do AGL (ATI's accelerated "Rage 128 OpenGL Engine" as on Mac OS 9,
and, for pixel formats with an accumulation buffer, auxiliary buffers or
colour indexes, which only Apple's software renderer offered, that one,
"Generic", drawn the same way but
with Apple's strings; their pixel formats and renderer info; contexts
laid out as Apple's, with their dispatch tables; drawables, swaps, swap
and buffer rectangles) and, of
OpenGL 1.2, the matrices and their stacks, `glBegin` and `glEnd`'s points,
lines, triangles, quads and polygons with their colours, transformed,
clipped, culled, flat or smooth shaded, depth tested, blended or by logic
ops, alpha tested, masked and scissored in the viewport; points and lines
by OpenGL's rules (wide, antialiased, stippled, textured), the polygon
stipple, antialiased polygons, the accumulation buffer, auxiliary buffers,
colour index (through a colour map), 16-bit drawables dithered, Apple's
specular vector, the texture LOD bias and texture environment combine
extensions; textures
(objects, 1D and 2D images in every format and type, parameters, two
units with their texture environments, the texture matrices);
client arrays (`glDrawArrays`, `glDrawElements`, interleaved, compiled);
lighting (`src/gllight.c`: 8 lights, materials, two sides, separate
specular), fog, generated texture coordinates, user clip planes,
stencil, polygon offset and modes, the attribute stacks
(`src/glarray.c`, `src/glattrib.c`); display lists (`src/gllist.c`);
the raster position, `glBitmap`, `glDrawPixels`, `glCopyPixels` and the
pixel transfer (`src/glpixel.c`); `glReadPixels`, `glCopyTexImage` and
`glGetTexImage`; 3D textures; clears, strings, errors and queries;
OpenGLMemory's allocations; and OpenGLUtility, done on the host as SGI's
GLU does it (`src/glu.c`: the matrices, `gluProject`, scaled images and
mipmaps, quadrics; tessellators, `src/glutess.c`; NURBS, `src/glunurbs.c`); selection and feedback (`src/glselect.c`);
evaluators (`src/gleval.c`); `aglSetFullScreen` (the Display Manager
switches the screen to the size asked for, and back when the drawable
goes) and `aglUseFont` (QuickDraw draws the glyphs, as with Apple's).
Antialiased polygons, auxiliary buffers and colour index are there too. S3TC
and paletted textures aren't offered (nor were they by Apple's for a
Rage 128). An OpenGLLibrary installed by an older version of Blue is left
alone, and Blue says to update it.
Unreal Tournament's OpenGL build (on the UT CD, `Extras:OpenGL UT.sea`)
and Quake III Arena's demo play with them, on the GPU and in software.
Swaps to the screen or a window are paced as the 3D engine's frames are
([Blue 3D Engine](#blue-3d-engine)). `BLUE_GL_FPS=1` prints the frame rate every second, and
`BLUE_LOG_GL=1` logs every call. `BLUE_GL_PROFILE=FILE` writes a line
to FILE for each frame shown on the screen: the host time since the one
before and where it went (the libraries' host calls, waiting for the
backend, reading back from the GPU, writing the frame to guest memory,
waiting for the frame's turn), the calls, records and primitives, and
the GPU thread's time drawing and reading back; and a line for each
update of the window (see [3d.md](3d.md#where-a-frames-time-goes)).
How they work, and how they're tested, is in [3d.md](3d.md#blues-opengl).

## Blue Pippin Library

Blue Pippin Library is PippinPPC, the Bandai Pippin's library, for
Pippin titles (below; and [software.md](software.md#pippin-titles)), put in Extensions. Unlike the
others its code is its own, calling Mac OS through InterfaceLib and an
optional AppearanceLib; its only host calls tell Blue of the title's AppleJack
(below).

Discs for the Bandai Pippin (Apple's 1996 console design, System 7.5) are
HFS CDs, and many of their programs run on a Mac, but some link to the
Pippin's own library, PippinPPC, which Mac OS hasn't got ("could not be
opened because "PippinPPC" could not be found"). Blue Pippin Library is Blue's own PippinPPC, with the Pippin's
twelve functions mapped onto System 7.5.3 and later (`src/pippin.c`; [findings.md](findings.md), "PippinPPC
on a Pippin", has what each does on a Pippin):

- The Pippin's file dialogs are Standard File's, starting in the title's
  folder: on a Pippin that is at the root of its 120 KB of flash (or a
  floppy's), here `System Folder:Preferences:Pippin:` and the title's name
  (its `pipn` resource's, else the application's). Saves and preferences
  go there, never to the CD. The file chosen comes back with a working
  directory for its folder as its vRefNum, as the old Standard File's did,
  since titles such as Marathon take the folder from that.
  `PippinStandardDeleteFile`, the Pippin's "make room" dialog, is a file
  chosen in the title's folder, deleted once a caution alert is answered
  Delete. `StandardAlert` is a weak import: without AppearanceLib, deletion
  returns `userCanceledErr` and zero bytes freed. `MakeWritesPermanent` (writing the flash) flushes the volume;
  there's no floppy dock; the soft keyboard and the Pippin's extra PRAM do
  nothing.
- While a title that links to it runs, Gestalt answers `pipn` (titles
  check it, and Super Marathon quits without it: "Sorry, but this game is
  only for the Pippin."), and ShutDwnStart and ShutDwnPower return at once:
  a Pippin turns off when its title quits, which here would shut Mac OS
  down.
- And the title has AppleJacks, the Pippin's controllers, for the host's
  game controllers ([input.md](input.md#a-pippin-titles-applejacks)). The AppleJack
  was an ADB device whose driver (in the Pippin's ROM; on a Mac, the
  Applejack extension) turned its 18 switches into keys and mouse clicks
  by a mapping a title can change: its data, AJGlobalData (Apple's
  Pippin Technical Note "Applejack Input Device Driver",
  PPBD-JHACEF003), begins with `pipp`, then switchStates (a bit for each
  switch, 0 while it's down), then a SwitchData for each switch: a function
  (nothing, the mouse button, a double-click, the mouse button locked, a
  key, a modifier), modifiers (Command, Shift, Caps Lock, Option,
  Control), a virtual key code and a character. A title's `pipp` resources
  are such data. A title finds the driver's as Apple's note says: among
  the ADB devices (CountADBs, GetIndADB) one originally at address 3 whose
  data area is a cursor device record whose refCon points at data that
  begins `pipp`; it copies a `pipp` resource's switches there. Super
  Marathon does that with its two: `pipp` 1000 as its menus come up (the
  D-pad the arrow keys, the fire buttons the mouse button, the system
  buttons Command-Q, a locked mouse button and a double-click) and 1001 as
  a game starts (the D-pad O, K, ; and L, the fire buttons Z and X, the
  coloured buttons Shift, Tab, Space and Option, the system buttons
  Command-Q, Control and P), and only if Gestalt says `pipn`, into every
  AppleJack it finds. The library has that data for two AppleJacks (the
  driver's own mapping in each, from Apple's note, or the title's first
  `pipp` resource's, as a Pippin loads one when a title starts), and, as
  the title's own patches, CountADBs counting as many more devices as
  there are AppleJacks now (one, or two while two pads are plugged in: a
  count in the library's data, after the two AJGlobalData, which Blue
  sets) and GetIndADB giving those as AppleJacks, at addresses 15 and 14,
  each with a cursor device record of its own (68k code: the routines
  patched over are called for the others); its initialization tells Blue
  where the data is, and the title's process (a host call, undone at its
  termination). Blue reads each one's switches' mapping there as a pad's
  buttons go down (the second pad is the second AppleJack), and keeps
  each one's switchStates as the pads have them, for titles that read the
  AppleJacks themselves. It says each mapping a title gives them:

  ```
  pippin: marathon.ppc runs, with AppleJacks for game controllers (their data at 0x06F437FC and 0x06F43858)
  pippin: marathon.ppc has two AppleJacks: the second pad is the second
  pippin: marathon.ppc is in front: the pads are its AppleJack
  pippin: marathon.ppc's AppleJack mapping: D-pad up O, left K, right ;, down L, A (red) Shift, B (green) Tab, X (yellow) Space, Y (blue) Option, left shoulder (left fire) Z, right shoulder (right fire) X, Back Command-Q, Guide Control, Start P
  pippin: marathon.ppc's second AppleJack mapping: the same
  ```

  The mapping is the title's only while it's the front application:
  Blue Enhancements asks Mac OS which is (GetFrontProcess, as it looks
  round, while a title runs); without Enhancements, a title that runs is
  taken to be in front.

Nothing provides the Pippin's video calls (`PippinVideo.h`'s, which
aren't among PippinPPC's twelve) or its floppy dock, for titles that use
them.

## Blue Game Controllers

Blue Game Controllers is an InputSprocket driver (`src/isp.c`): a shared
library of creator `insp` in Extensions, which InputSprocketLib loads for
each game that starts it, so that each of the host's pads is a game
controller of its own in games that use InputSprocket, set up in the
game's own controls dialog. Its code is a host call for each entry, as
the 3D engine's; how it works is in [input.md](input.md#inputsprocket).
Other makers' InputSprocket drivers (`insp` too) are left alone by the
check, which knows Blue's by its host call. A copy from another version
of Blue doesn't run (each copy carries a hash of its layout), and Blue
says so:

```
isp: the guest's Blue Game Controllers is from another version of Blue: update it (Blue offers to, in a window), or by hand from a volume made with "blue tools create"
```

## Blue Printer

A desktop printer for Desktop Printing (Mac OS 8.1 to 9.2.2): LaserWriter 8's, an LPR printer at
Blue's virtual printer (`10.0.2.5`, queue `blue`; see [printing.md](printing.md)), named Blue
Printer. The installer makes what Desktop Printer Utility makes for such a printer, through the File
Manager (`src/install.c`, `tools_printer()` in `src/tools.c`): a folder, Blue Printer, on the Desktop
(FSpDirCreate, then its Finder information: a custom icon, and no position, which the Finder
chooses), holding two invisible files:

- `Configuration`, type `dtpc`, creator `dcdc`, a resource fork only: `cnfg` 1 (the driver, type
  `nlpr` creator `NLPR`, "LaserWriter 8"), `PAPA` -8192 (the printer's name, type `LaserWriter` and
  zone `=LPR`, then a `TAGS` block with `Q   ` the queue, `TCP ` the address and `TYPE` `=LPR`), `PORT`
  128, `STR#` 128, `SIZE` -1, `stop` 0, and its icons.
- `Icon\r`, type `icon`, creator `MACS`: the folder's custom icon (resource -16455), as for any
  folder.

Both files are invisible (Finder flag 0x4000). Nothing of Apple's is copied: the
Desktop Printer Spooler that Desktop Printer Utility also puts in the folder is made by Mac OS the
first time the printer is used, and the registry (`DesktopPrinters DB`) and the parsed PPD are
Mac OS's to make too. Mac OS does replace the printer's icons in `Configuration` with its own.

The same files, byte for byte as to their resources, are what Desktop Printer Utility writes on
Mac OS 8.5, 8.6 and 9.2.2 (checked on disk images of each: only the resource fork's container
differs). Copying a printer with the Finder doesn't give one that prints ("unable to print ... use the
Chooser"), so the installer makes it, as Desktop Printer Utility does. Printing from Mac OS 8.5, 8.6
and 9.2.2, through a printer made by the installer, came out as PDFs on the host.

It isn't made the default printer: that is for the user (select it, Printing > Set Default Printer,
⌘L), as Mac OS keeps that choice in its own preferences. It's put on the Desktop whenever the tools
are installed or updated and nothing of the name is on the Desktop. Blue doesn't look for it on its
own, so a printer deleted while the tools are current isn't offered again (Install Guest Tools...
is disabled then): it comes back with the next install or update, or is made with Desktop Printer
Utility ([printing.md](printing.md#mac-oss-side)).
