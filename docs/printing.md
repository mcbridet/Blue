# Printing

Blue accepts [ImageWriter graphics over the serial port](#imagewriter-to-pdf)
on System 7 and LaserWriter 8 PostScript over LPR on Mac OS 8.1 to 9.2.2.
Both use the same PDF conversion and print dialog. For setup instructions,
see [Printing](guide.md#printing).

**LPR is built** (`src/lpr.c`, `src/printer.c`, `src/printdialog_mac.m`, and `net_service_*` in
`src/net.c`), and was tried with Mac OS 8.5's Desktop Printer Utility and LaserWriter 8 (8.6): a page
from SimpleText came out as 399,271 bytes of PostScript, whole, and Ghostscript made a PDF of it that
macOS draws right. Blue.app and the AppImages carry the Ghostscript. **What isn't built yet:** a
Devices page entry and a setting for the printer (it's on with the network; `--no-printer` turns it
off), the dialog on Linux (the PDF opens in the viewer there), and AppleTalk printing. What was
checked is said so; what wasn't is in [Open questions](#open-questions).

## What it's for

A document printed from a Mac OS program arrives on the host as something that can be
printed there: a PDF in a folder of Blue's, and your computer's print dialog (or its viewer)
opened on it, so that it goes to the printer you use, or to a PDF of your own. No printer of
the time is needed, and nothing is asked of the network or an administrator, or of the user: the
Ghostscript that makes the PDFs comes with Blue.app and the AppImages.

## What is known

- **Mac OS 8.5 doesn't offer the serial port for printing.** With the Mac's
  [serial port](devices.md#the-serial-port) on a pseudo-terminal, the Chooser's StyleWriter 1200
  panel says `<No Printer Port>` and `<No Modem Port>`, and AppleTalk's Connect via lists
  channel B as Infrared Port (IrDA) however the device tree names it. What would make Mac OS offer
  a Printer Port isn't found ([findings.md](findings.md)).
- **The 8.5 install has the drivers of its time:** the Chooser shows AppleShare, the Color StyleWriters, the
  LaserWriter 300/LS, LaserWriter 8 and the StyleWriter 1200. There's no ImageWriter driver
  among them. The install has Desktop Printer Utility, with a *Printer (LPR)* type in it
  (its strings are on the disk).
- **The host can't make anything of PostScript.** macOS 27 has no PostScript converter left:
  `pstopdf` and `cgpdftops` are gone, `cupsfilter` says "No filter to convert from
  application/postscript to application/pdf", and CoreGraphics' `CGPSConverter` still exists but
  returns true and writes nothing. LaserWriter 8, which most programs print through, writes
  PostScript, so Blue has to bring a renderer: Ghostscript.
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
| ImageWriter on the serial port | ImageWriter escape codes and bitmaps | Works on System 7 with the ImageWriter driver and the printer port free |
| StyleWriter on the serial port | Apple's own raster format | Undocumented |
| A virtual LaserWriter on AppleTalk | PostScript | An AppleTalk responder in Blue, which isn't there |

The first is the way to start: it needs neither the serial port nor AppleTalk, it works with the
driver every install has, and the host half the others need (a job in, a PDF, the dialog) is the same.

## LPR to a virtual printer

### What Blue does

All five are built: a job is kept as PostScript, made into a PDF by Ghostscript, and the PDF goes to
the host's print dialog (macOS) or its viewer (`open`, `xdg-open`).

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
4. **A PDF**, by running `gs` (Ghostscript's `pdfwrite`, `-dSAFER`) as a program of its own, each job
   a process, with the `.log` of its messages kept only if it fails. Blue.app and the AppImages carry
   one (Ghostscript is AGPL, as Blue is since v2026.11.5, and Artifex lets an AGPL application ship
   it, run as a separate program, without a commercial licence: see
   [THIRD-PARTY-NOTICES.md](../THIRD-PARTY-NOTICES.md#ghostscript)); it's one executable, built by
   `tools/build-ghostscript.sh` with its initialization files and fonts compiled in, so it needs no
   files beside it. Blue takes the one `BLUE_GHOSTSCRIPT` names, else its own beside the executable
   (`../Resources/ghostscript/gs`, `../libexec/blue/ghostscript/gs`, or `ghostscript/gs` for a build from
   source: `make ghostscript`), else the host's (the `PATH`, Homebrew's and MacPorts' places), looked for
   again with each job, so one installed meanwhile is used at once. Without one, or if it fails, the
   PostScript stays where it is, and Blue says so in an alert on the window (once for no Ghostscript, each
   time for a failure) as well as at the terminal: a Blue built from source, without one, had printed
   three jobs and shown nothing.
5. **Your computer's dialog:** on macOS, `PDFDocument`'s `NSPrintOperation` for the PDF, shown as a sheet on
   Blue's window by the window's thread (`display_print()` hands it over, as the menu's prompts are;
   several jobs wait their turn), with the printers the Mac knows, Preview and PDF ▸ Save as PDF; on
   Linux, which has no one dialog, the PDF is opened in the default viewer (`xdg-open`), where
   printing is a keystroke. Runs with no window, and scripted ones, open nothing. The job's PDF and
   PostScript stay in the `Prints` folder either way, whether it was printed or the dialog cancelled.

### Mac OS's side

In Mac OS: a *Printer (LPR)* desktop printer for LaserWriter 8, the address Blue says and a queue
name, with a PPD: the choice (the Generic one, or a LaserWriter's) decides what the PostScript asks for
(fonts, paper sizes). The guest tools' installer puts one on the Desktop, Blue Printer
([guest-tools.md](guest-tools.md#blue-printer)); it's made with Desktop Printer Utility otherwise (in Apple
Extras on 8.5 and 8.6, Applications (Mac OS 9), Utilities on 9.2.2), whose *Create...* writes the same
folder of two files. Nothing of Blue's is needed in Mac OS for printing to work, only the printer.

### What was seen

Mac OS 8.5, a copy of its install, Desktop Printer Utility: *Printer (LPR)* with LaserWriter 8; the
Internet Printer dialog takes `10.0.2.5` and queue `blue`, and Verify says "The printer is located at:
10.0.2.5" (it looks the address up, and sends nothing). A page printed from SimpleText arrived as
one job, a `%!PS-Adobe-3.0` file of 399,271 bytes ending in `%%EOF`, its creator "SimpleText: LaserWriter
8 8.6", fonts Helvetica and Charcoal. The desktop printer's queue showed the whole document waiting to
be sent before it began.

Ghostscript 10.08.0, built for Blue (19 MB, loading only libSystem and libiconv, and it ran alone in an
empty folder with an empty environment), made that job a 1-page, 10 KB PDF in 58 ms. macOS's PDF
engine draws it whole, with the page's "- 14 -" in Charcoal, the font LaserWriter 8 had downloaded as
a TrueType, which stet's PDF of it lost (see [Open questions](#open-questions)).

Mac OS 8.6 and 9.2.2 (copies of installs on disk images) have the same Desktop Printer Utility, with
*Printer (LPR)* too, and it wrote the same printer there: a folder holding `Configuration` and `Icon\r`,
resource for resource what 8.5's did (the name aside). The installer's Blue Printer, made by Mac OS's File
Manager from Blue's generated files, was chosen with Set Default Printer and printed from SimpleText on
8.5 (667 KB of PostScript), on 8.6 (695 KB) and on 9.2.2, whose LaserWriter 8 is 8.7.1 (710 KB): each
arrived as one job and became a PDF (the 9.2.2 one looked at: its page of text is right). A printer copied with the Finder (a genuine one
too) says "unable to print" at the first job: what Desktop Printer Utility makes isn't a thing to copy.

On macOS 27, with the real Ghostscript, a page printed from Mac OS 8.5 opened the host's own print
dialog on Blue's window: a 14-page job (458 KB of PostScript, a 29 KB PDF) with its pages in the preview, and Blue
went on running while it was open.

### What it settles

Page fidelity. A LaserWriter 8 job names the printer's built-in fonts and downloads the rest;
`gs` has its own for the 35 standard ones, so lines break where they did, and the glyphs aren't a
LaserWriter's. That is how it is without a LaserWriter, and no worse than a PDF made from a Mac OS 9
"Save as PostScript" file by hand.

## Old World Mode

On retail Mac OS 8.1 we set TCP/IP to Alternate Ethernet and DHCP,
selected Blue Printer as default and printed from SimpleText. LaserWriter
8.5.1 sent a 568,718-byte PostScript job via LPR to `10.0.2.5`. Blue's
bundled Ghostscript produced a one-page PDF containing the test text.
The installer checks for LaserWriter 8 and Desktop Printer Spooler in
Extensions before creating the printer on 8.1. For a system with Blue
Enhancements already installed, Desktop Printer Utility is in Apple Extras,
Apple LaserWriter Software.

The tested System 7 installs didn't include an LPR desktop printer stack.
In Chooser, ImageWriter offered a serial printer port. Using a host
pseudo-terminal to answer the driver's printer identification request,
7.5.3 sent a raster job and returned to SimpleText. On 7.1.2 its original
SimpleText started sending data but crashed. Keeping the 7.1.2 printer
driver and using SimpleText from 7.5.3 produced the same 363-byte job as
7.5.3, byte for byte from the ImageWriter identification request onward.
This test used no physical printer.

## ImageWriter to PDF

`--serial imagewriter` attaches a virtual ImageWriter II to SCC channel B.
The Mac's driver sends `ESC ?` and Blue replies `IW10F` followed by a
carriage return (narrow carriage, monochrome, sheet feeder). The receiver
ignores traffic before the query, including LocalTalk startup traffic.
The driver closes the port by dropping DTR. Blue then decodes the buffered
job, up to 8 MiB and 256 sheets, and discards the buffer. A guest reset
also discards any unfinished job.

`src/imagewriter.c` handles the graphics commands seen from ImageWriter
7.0.1. `ESC F` positions the head, `ESC T` sets the line feed in 1/144 inch
units, and `ESC f` and `ESC r` select forward and reverse feed. In Automatic
mode the two `ESC H` commands give the paper length and feeder travel. The
US Letter jobs advance 1,872 units plus 72 for loading each sheet. The
driver sends multiple copies as successive sheets in a single job.

`ESC G` supplies a count followed by that many binary columns, top pin in
bit zero. Faster uses 80 × 72 dpi. Best uses two 160 × 72 dpi passes offset
by 1/144 inch. PostScript `imagemask` draws the ink in each pass without
erasing earlier dots. Only numeric coordinates and hex-encoded graphics
enter the generated PostScript. The decoder rejects unsupported commands
and interrupted graphics jobs before submitting anything to Ghostscript.
Draft uses printer fonts and isn't supported.

With networking off, SimpleText from 7.5.3 printed through the installed
drivers on 7.1.2 and 7.5.3. We rendered the resulting PDFs back to pixels
and checked the text and page numbers. On 7.1.2 the original SimpleText
still crashed with both Faster and Best.

## A virtual LaserWriter on AppleTalk

Once the Chooser could find a printer by AppleTalk (NBP), LaserWriter 8 would print to it with no
set-up at all. It needs an AppleTalk responder *inside Blue* (DDP, NBP, ATP and PAP), which is
not a bridge to a real network, and it
ends in the same PostScript and the same host half. It is the nicest to use and the most to build.

## Open questions

- **LPR from Mac OS 9.x,** and with PPDs other than Generic (8.5 with Generic works).
- **How long a job waits:** a document sat queued "678.9K left to send" before it was
  taken, and it isn't known whether that was the queue, Open Transport's connection, or a command
  Blue didn't answer (state requests, `\003` and `\004`, get no reply: Blue can't close a connection to
  end one).
- **libslirp's age:** `slirp_add_guestfwd()` is in the header of 4.9.7; Ubuntu 22.04's libslirp0 is 4.6.1,
  and Blue's own AppImage and app carry their own copies. Blue loads libslirp's functions by name
  (`hostlib.c`), so a missing one would have to be noticed at run time.
- **Another renderer than Ghostscript:** Ghostscript is Artifex's, under the AGPL (or a commercial
  licence): Blue went to the AGPL (v2026.11.5) so that it can carry it, run as a program of its own, which
  Artifex's published conditions for aggregation allow (its own directory, usable alone, started by
  `exec` so that another can replace it, and its source offered). `libgs` is not used. macOS 27 has no
  PostScript converter left (`pstopdf` and `cgpdftops` are gone, and `CGPSConverter` reports success and
  writes nothing). A permissively licensed interpreter was tried, [stet](https://github.com/AndyCappDev/stet)
  0.12.0 (Apache-2.0 or MIT, pure Rust, a 26 MB static binary with its fonts inside; pre-1.0): the job
  above became a 1-page PDF in 8 ms, with the text and its wrapping right. Its PDF has a flaw for macOS, though:
  a font LaserWriter 8 downloads (Charcoal, a TrueType) is embedded as a subset with no `cmap` table, and
  macOS's PDF engine draws that text as boxes (the page's "- 14 -", in `sips`'s render; stet's own PNG of
  it is right; other PDF viewers weren't tried). Fonts the printer has (Helvetica, Times, Courier) are
  named, not embedded, and fine. Ghostscript's PDF of the same job draws right in macOS.
- **Linux's dialog:** a viewer is what's planned; whether Blue should ask CUPS (`lp`) for the default
  printer instead, or offer both.
- **Serial printing after System 7:** whether later Chooser drivers can use the same port.

## Order of work

1. **See a job:** done (see above).
2. **The LPR server and the job store,** with its tests: done (`tests/test_lpr.c`,
   `tests/test_printer.c`, and `test_service` in `tests/test_net.c`).
3. **The PDF and the dialog:** done: Ghostscript, bundled and found (`BLUE_GHOSTSCRIPT`, beside Blue,
   then the host's), the PostScript where there's none, the viewer, and macOS's print sheet. The tests
   use a stand-in for `gs`; `blue ps2pdf` and CI's smoke tests use the real one.
4. **The Devices page and the menu:** an on switch, the address to give Mac OS, the jobs; a setting.
   Not done (`--no-printer` is the switch for now).
5. **System 7 serial printing:** experimental ImageWriter graphics support. AppleTalk printing remains open.

## Sources

- The line printer daemon protocol: [RFC 1179](https://www.rfc-editor.org/rfc/rfc1179).
- libslirp: [its source](https://gitlab.freedesktop.org/slirp/libslirp) and `libslirp.h`
  (`slirp_add_guestfwd()`, `slirp_socket_can_recv()`, `slirp_socket_recv()`).
