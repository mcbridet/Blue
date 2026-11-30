# Printing

Mac OS in Blue can't print to anything: there's no printer for it to find. This is what it
would take to give it one that ends in your computer's own print dialog: what is known about the
ways a Mac OS 8.5 to 9.2.2 can print, which of them Blue could stand in for, and what is
still to be checked.

**Nothing here is built.** It was worked out from the code, from runs of Mac OS 8.5 and
9.1 in Blue (the serial port's, see [findings.md](findings.md)), and from the
install CDs' and disks' own strings. What was checked is said so; what wasn't is in
[Open questions](#open-questions).

## What it's for

A document printed from a Mac OS program arrives on the host as something that can be
printed there: a PDF in a folder of Blue's, and your computer's print dialog (or its viewer)
opened on it, so that it goes to the printer you use, or to a PDF of your own. No printer of
the time is needed, and nothing is asked of the network or an administrator.

## What is known

- **The serial port is there, and Mac OS doesn't offer it for printing.** With the Mac's
  [serial port](devices.md#the-serial-port) on a pseudo-terminal, the Chooser's StyleWriter 1200
  panel says `<No Printer Port>` and `<No Modem Port>`, and AppleTalk's Connect via lists
  channel B as Infrared Port (IrDA) however the device tree names it. What would make Mac OS offer
  a Printer Port isn't found ([findings.md](findings.md)).
- **The 8.5 install has the drivers of its time:** the Chooser shows AppleShare, the Color StyleWriters, the
  LaserWriter 300/LS, LaserWriter 8 and the StyleWriter 1200. There's no ImageWriter driver
  among them. The install has Desktop Printer Utility, with a *Printer (LPR)* type in it
  (its strings are on the disk).
- **The host can't make anything of PostScript.** On the development Mac there's no Ghostscript, and
  `cupsfilter` says "No filter to convert from application/postscript to application/pdf".
  LaserWriter 8, which most programs print through, writes PostScript.
- **libslirp has what a virtual printer needs.** `slirp_add_guestfwd()` gives the guest a
  port at an address of the NAT's own (the header of the 4.9.7 that Homebrew has;
  an older libslirp is to be looked at), and calls the program with the bytes the guest
  sends there, with no port opened on the host: nothing to bind, so nothing that needs more rights
  than Blue has (a host port below 1024 is refused, as Blue's networking never asks for them).
- **Blue can show the host's own dialogs** (`chooser.h`: an `NSOpenPanel` on macOS, run on
  the window's thread; zenity's or kdialog's elsewhere), and AppKit is linked on macOS.

## Ways it could go

| Route | What Mac OS sends | Main obstacle |
|---|---|---|
| **LPR to a virtual printer** | PostScript, from LaserWriter 8 | A PostScript renderer on the host |
| ImageWriter on the serial port | ImageWriter escape codes and bitmaps | Mac OS offering a Printer Port; the driver isn't installed |
| StyleWriter on the serial port | Apple's own raster format | Undocumented |
| A virtual LaserWriter on AppleTalk | PostScript | An AppleTalk responder in Blue, which isn't there ([appletalk.md](appletalk.md)) |

The first is the way to start: it needs neither the serial port nor AppleTalk, it works with the
driver every install has, and the host half the others need (a job in, a PDF, the dialog) is the same.

## LPR to a virtual printer

### What Blue does

1. **A printer at an address of the NAT's** (`10.0.2.5`, say, beside the gateway, DNS and
   the Mac), port 515, made with `slirp_add_guestfwd()` when the network starts, and
   taken away with it. A connection to it is Blue's: the bytes come to a callback, and Blue's
   answers go back through `slirp_socket_recv()` as `slirp_socket_can_recv()` allows. It's
   real time only, as the network is.
2. **The line printer daemon protocol** (RFC 1179): the client's `receive a printer job` for a queue
   (`\002queue\n`), then its control file (`\002`, size, name) and data file (`\003`, size,
   name), each followed by a zero byte, and Blue's zero byte after each to say it's taken. The
   control file says who and what (`J` the job's name, `P` the user, `H` the host); the data file is
   the PostScript. A few hundred lines, tested without a network with the bytes of a job as a
   file.
3. **A job store:** the PostScript is written into a folder beside the settings file, named from
   the job and the time, whatever happens next.
4. **A PDF**, by running `gs` (Ghostscript's `pdfwrite`) if it's found (on the `PATH`, and in
   Homebrew's places). Ghostscript is AGPL, which a GPL-2.0-only Blue can't carry, so it's a
   program the host has or hasn't. Without it the PostScript stays where it is, and Blue says so.
5. **Your computer's dialog:** on macOS, a `PDFDocument` and its `NSPrintOperation`, shown on the
   window's thread the way the file chooser is; on Linux, which has no one dialog, the PDF opened in the
   default viewer (`xdg-open`), where printing is a keystroke. A setting chooses whether it's
   opened as the job arrives, or waits for a click in Blue's menu, which lists the jobs.

### Mac OS's side

In Mac OS: Desktop Printer Utility, a *Printer (LPR)* desktop printer, the address Blue says and
a queue name, with a PPD: the choice (the Generic one, or a LaserWriter's) decides what the PostScript
asks for (fonts, paper sizes). Blue's Devices page shows the address and queue. Nothing needs
installing in Mac OS, and nothing of Blue's is needed in it.

### What it settles

Page fidelity. A LaserWriter 8 job names the printer's built-in fonts and downloads the rest;
`gs` has its own for the 35 standard ones, so lines break where they did, and the glyphs aren't a
LaserWriter's. That is how it is without a LaserWriter, and no worse than a PDF made from a Mac OS 9
"Save as PostScript" file by hand.

## The serial route, if it's wanted

An ImageWriter (a dot-matrix printer on a serial port) is the one a serial port could stand in for,
since its language is simple and Blue could make the PDF itself, with no PostScript. It takes:

1. **Mac OS offering a Printer Port on channel B.** What decides that isn't known. Ways to find it: dump
   the device tree of a real Mac that had a printer port and compare (Linux's
   `/proc/device-tree` dumps of beige G3s and PowerBooks are common); take the Open Transport serial
   port scanner and the printer drivers apart with `tools/pef.py` and `tools/disasm.py`; log which
   properties and calls Mac OS makes as the Chooser draws its list.
2. **The ImageWriter driver in Mac OS:** it's an optional part of the system software of the time, and isn't
   in the 8.5 install here.
3. **The protocol:** Apple's ImageWriter II reference (not read here) has the escape sequences: text, and
   bitmap rows for graphics. The page is made as the head would, into a PDF Blue writes.
4. **The handshake and the job's end:** the lines go both ways already (DTR and CTS); a job ends when the driver
   closes the port, which shows as the transmitter turned off (WR5).

It is a second back end to the same job store, PDF and dialog, and its value is mostly in its being the
way a Mac of the time printed. The StyleWriter's raster format would need taking apart first.

## A virtual LaserWriter on AppleTalk

Once the Chooser could find a printer by AppleTalk (NBP), LaserWriter 8 would print to it with no
set-up at all. It needs an AppleTalk responder *inside Blue* (DDP, NBP, ATP and PAP), which is
not the bridge to a real network that [appletalk.md](appletalk.md) plans, and it
ends in the same PostScript and the same host half. It is the nicest to use and the most to build.

## Open questions

- **LPR from Mac OS 8.5 and 9.x:** that Desktop Printer Utility makes the printer, which PPD works, and
  that LaserWriter 8 sends a job a plain LPR server can take (the strings say it's there; no job has
  been sent).
- **libslirp's age:** `slirp_add_guestfwd()` is in the header of 4.9.7; Ubuntu 22.04's libslirp0 is 4.6.1,
  and Blue's own AppImage and app carry their own copies. Blue loads libslirp's functions by name
  (`hostlib.c`), so a missing one would have to be noticed at run time.
- **A renderer without Ghostscript:** a PostScript interpreter small and licensed for Blue isn't known
  to exist. A job saved as PostScript is the fallback, and LaserWriter 8's own *Save as File* is
  there already.
- **Linux's dialog:** a viewer is what's planned; whether Blue should ask CUPS (`lp`) for the default
  printer instead, or offer both.
- **How a printer port is offered to Mac OS at all** (see above): for the serial route only.

## Order of work

1. **See a job:** the guest's LPR connection at a virtual address, logged: what Desktop Printer Utility
   sends, and what LaserWriter 8 does with the answers; one job's bytes kept as a fixture.
2. **The LPR server and the job store,** with its tests (the bytes of a job, a split one, several files,
   a refused queue).
3. **The PDF and the dialog:** `gs` where it's found, the PostScript where it isn't, macOS's print
   operation, Linux's viewer.
4. **The Devices page and the menu:** an on switch, the address to give Mac OS, the jobs; settings
   and `--printer`; the documentation.
5. **Later, and only if wanted:** the serial route's research (the Printer Port question), then the
   AppleTalk responder with the bridge.

## Sources

- The line printer daemon protocol: [RFC 1179](https://www.rfc-editor.org/rfc/rfc1179).
- libslirp: [its source](https://gitlab.freedesktop.org/slirp/libslirp) and `libslirp.h`
  (`slirp_add_guestfwd()`, `slirp_socket_can_recv()`, `slirp_socket_recv()`).
