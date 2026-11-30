# AppleTalk over Ethernet

Mac OS's EtherTalk runs in Blue, and finds nobody: its frames leave through the
Ethernet driver and nothing on the host takes them. This is what it would take
to give them somewhere to go, so that Mac OS in Blue is on one EtherTalk network
with real classic Macs, printers and other Blues: what the code does now, the
design, how a bridge to the host's network works on each host, and what is still
to be checked.

**Nothing here is built.** It was worked out from the code, a few checks on the
development Mac and some outside sources. What was checked is said so; what
wasn't is in [Open questions](#open-questions).

The Ethernet as it is now is in [devices.md](devices.md#networking), and the
README's account is in [its Networking section](../README.md#networking).

## What it's for

Mac OS in a Blue window, on the same EtherTalk network as:

- **real classic Macs**, with file sharing both ways (Blue's Mac serving to them,
  and connecting to theirs), and the Chooser's other services;
- **other instances of Blue**, on the same host or other hosts of the network;
- **AppleTalk printers** (LaserWriters and their kin) in the Chooser.

Much of what AppleTalk did can be done over IP now, which is worth knowing
before building the rest:

- **File sharing.** Mac OS 9's File Sharing can serve over TCP/IP (its control
  panel has "Enable File Sharing clients to connect over TCP/IP", which was said
  to be in Mac OS 9 only), and AppleShare clients from 3.7 on connect that way, so
  a forwarded port (`--forward`, on the Devices page) already reaches it. Whether
  Mac OS 8.5's can wasn't checked. macOS is removing AFP, on the host's side, so
  that route has an end; Netatalk 4 serves AFP over TCP on Linux.
- **Printing** has LPR over IP (Desktop Printer Utility), for printers that speak it.
- **What only AppleTalk does:** programs that only speak AppleTalk (the network
  games of the time that do), the Chooser's zones and LaserWriters, and real
  Macs that have nothing else to offer.

## Where Blue stands

- Mac OS's AppleTalk is on Ethernet and works as far as the guest goes: it sends
  AARP probes (ten, 0.2 s apart), then ZIP GetNetInfo requests (six, 0.5 s apart),
  then NBP, and gives up on finding a router. Those 5 s of startup are in
  [bring-up.md](bring-up.md#mac-os-9) and [findings.md](findings.md); `fast start`
  mostly hides them.
- The frames go through `hal_enet_write` (`L_WRITE` in `src/net.c`) to
  `backend_send()`, which gives every frame to libslirp (`slirp_input()`). libslirp
  is an IP stack: it acts on ARP, IPv4 and IPv6 and nothing else, so AppleTalk's
  frames go nowhere. [devices.md](devices.md#networking) says so: "Only IP gets
  through".
- The way in works. `net_input()` takes any frame of 14 to 1518 bytes, and the
  receive filter lanLib is asked to set is a no-op (the default case of
  `net_call()`), so what the host gives the guest, the guest receives, AppleTalk's
  multicasts included.
- The guest's MAC is fixed: `52:54:00:12:34:56` (`src/nk.c`, QEMU's default),
  and is also the device tree's `local-mac-address`.
- `BLUE_LOG_NET=1` logs the driver's calls, but not the frames' contents (it skips
  `L_WRITE`), so nothing yet shows what the guest actually sends. See
  [Order of work](#order-of-work).

## The design

AppleTalk gets a link of its own beside libslirp. IP stays behind the NAT as it is.

### Sorting frames

`net_call()`'s `L_WRITE` looks at each frame the guest sends:

| Frame | Goes to |
|---|---|
| AppleTalk: 802.3 length, LLC `AA AA 03`, then SNAP `08 00 07 80 9B` (DDP) or `00 00 00 80 F3` (AARP) | the AppleTalk link |
| AppleTalk Phase 1: Ethernet II type `0x809B` or `0x80F3` | the AppleTalk link |
| everything else | libslirp, as now |

Frames the link receives go to `net_input()` as they come, but only AppleTalk
ones: DDP and AARP, for the guest's MAC, or the AppleTalk multicasts
(`09:00:07:xx:xx:xx`, which carry broadcasts and zone traffic), or the Ethernet
broadcast. Nothing else is let through in either direction, so that the
guest's IP traffic isn't on the network and the network's isn't the guest's.

Mac OS 8.5 and 9's AppleTalk is Phase 2 (extended networks, SNAP) as far as is
known; the Phase 1 rows cost almost nothing and let a very old Mac in. The
framing should be confirmed from a capture of the guest's AARP probe first.

### The link

One small interface behind that sorting, so the platform code is only about
getting frames to and from a wire:

- `send(frame)`; frames received are handed to `net_input()`;
- a file descriptor for `net_poll()`'s poll set, which already collects
  libslirp's, so no thread is needed;
- `close`.

The bridge is the first implementation (below). The UDP tunnel (see
[Wi-Fi](#wi-fi)) is a second that needs no rights, so it is also what the tests
can use anywhere.

### The guest's MAC

A shared segment needs a MAC of each machine's own. The fixed one would collide
with every other Blue and every QEMU. So:

- a machine gets a random locally administered MAC the first time its AppleTalk
  link is turned on, kept with the machine's settings, and used from then on;
- a machine that never uses the link keeps `52:54:00:12:34:56`, since some classic
  software ties a licence to the Ethernet hardware address, which a changed MAC
  would break.

### Settings and start

- A Devices-page setting and a settings-file key choose the interface (or off),
  and `--appletalk INTERFACE` is the same for one run only, as `--usb`,
  `--forward` and `--modem-listen` are ("this run only").
- The Devices page lists the host's wired interfaces and says why it leaves out
  the others (Wi-Fi: see below; loopback; bridges).
- The link must be up **before the guest's clock starts**, so that the guest's
  AARP probes are seen and its node address defended: the same rule as the USB
  helper's password (`usb_startup`, `usbremote_wait()`). On a Mac that needs the
  helper, the password is asked for before the Mac starts.
- The link doesn't change with Apply Now while the guest runs, unless it
  is turned on or off, which is a restart as the modem's listening is.

### Echoes

A bridge sees the frames of everything on its interface, which includes its own
sent ones, and those of another Blue on the same host (both taps see outgoing
frames, as far as is known). Each link drops frames whose source MAC is its
guest's, and passes the others, which is how two Blues on one host see each
other. The first needs checking on macOS (see [Open questions](#open-questions)).

### The startup wait

Separate, and optional: a small responder in Blue could answer the guest's ZIP
GetNetInfo, so that AppleTalk starts in a moment on a network with no router
(5 s of startup now; with real Macs on the segment, the guest's own probes are
answered or not as they would be on real hardware). Not part of the link.

## Bridging

What the bridge does on a host: open the interface for raw frames, take only
AppleTalk's, put the guest's on the wire with the guest's own MAC as the source,
and ask the interface to accept frames for that MAC. The rest follows from where
the rights come from.

### macOS: BPF

Blue's calls on a `/dev/bpf*` device, which the SDK in use has:

| Call | For |
|---|---|
| `BIOCSETIF` | the interface |
| `BIOCSHDRCMPLT` | the frame's source MAC stays the guest's (the kernel would otherwise write the interface's) |
| `BIOCPROMISC` | the interface accepts frames for the guest's MAC |
| `BIOCIMMEDIATE`, `BIOCSBLEN` | frames at once, in a buffer of a size |
| `BIOCSETF` | a kernel filter that passes AppleTalk's frames only |
| `BIOCSSEESENT` | whether Blue sees what it and others send (see [Echoes](#echoes)) |

**Rights.** On a stock Mac `/dev/bpf*` belongs to root, mode 0600 (not checked on a
stock Mac; the development Mac has Wireshark's). Wireshark's ChmodBPF makes them
`root:access_bpf`, mode 0660, and adds the installing user to `access_bpf`. The
development Mac has that (the account is in `access_bpf`, and
`org.wireshark.ChmodBPF` is installed), so Blue could open BPF there with no
password. Other Macs need either that setup or a helper.

**The helper.** A second small program beside `blue-usb-helper`, started the same
way (`usbremote.c`: `AuthorizationExecuteWithPrivileges()` found at run time, a
`socketpair`, `posix_spawn`, an administrator's password in macOS's own dialog,
kept until Blue quits). Makefile, packaging and signing follow the USB helper's
(`USB_HELPER` in the `Makefile`, `tools/package-macos.sh`).

**The helper does the I/O**, rather than passing Blue an open descriptor over the
socket. The SDK's `net/bpf.h` has no `BIOCLOCK` or `BIOCSETWF`, so a descriptor
that a root process hands over can have its filter replaced by the holder, who
could then read everything on the interface. With the helper doing the reads and
writes, the filter and the source-MAC check are root's code, and Blue (an ordinary
process, as with USB) can ask only for AppleTalk's frames. The framing over the
socket is simple: a length and a frame each way.

With rights from ChmodBPF, Blue opens BPF itself and the helper isn't used.

### Linux

- An `AF_PACKET` raw socket on the interface, with `SO_ATTACH_FILTER` (the same
  filter as BPF's) and `PACKET_ADD_MEMBERSHIP` for promiscuous mode or the
  AppleTalk multicasts. It needs `CAP_NET_RAW`.
- An AppImage can't carry file capabilities, as far as is known: it runs Blue
  from a mount, not from the file that `setcap` would be run on. So the choices
  are root, or a TAP device you make once and attach to a bridge
  (`ip tuntap add dev tap0 mode tap user $USER`, then `ip link set tap0 master
  br0`), which Blue opens without any right of its own. `--appletalk tap0` would
  take that.
- As for USB's udev rule, the setup is once, in the README, and no helper runs.

### Windows

Not looked at (Windows is a separate, paused thread). An Npcap driver would be
what gives raw frames, installed once.

### What the network has to be

- **Wired Ethernet**, with the Mac on the same segment (switch or VLAN) as the
  others. A managed switch should still flood the AppleTalk multicasts, which
  aren't IP's.
- **The adapter has to pass promiscuous mode and frames with another source MAC.**
  The development Mac's `en5` is a USB Gigabit adapter that reports its MAC as
  `02:00:00:00:00:00`, which looks like a driver or dock quirk: whether it passes
  such frames is the first thing to test.
- **No AppleTalk router is needed.** A segment without one is one network with no
  zones (the Chooser shows no zone list), and the nodes find each other by NBP.
  If a router is there (Netatalk's `atalkd`, a Mac running a router), the zones
  appear.
- **LocalTalk-only Macs** can't join unless something routes for them (a LocalTalk
  bridge, or a Mac with its own LocalTalk and EtherTalk ports routing).

### Wi-Fi

Bridging doesn't work on Wi-Fi. In an infrastructure network the station's frames
carry the station's own MAC as their source (the frame has no field for another,
unless the access point and the station both do four-address "WDS" frames,
which as far as is known macOS stations don't and home access points seldom
offer), so the
guest's MAC never gets onto the air. 68kmla's thread says that AppleTalk with
Basilisk II or SheepShaver needs a wired connection. The ways round it, best
first:

- **Plug in.** A USB or Thunderbolt Ethernet adapter on the Wi-Fi host, which is
  what the development Mac already uses (`en5`). No code, and the bridge is as
  described above.
- **A UDP tunnel with a relay.** The Wi-Fi host sends the guest's AppleTalk
  frames in UDP to a machine on the wire, which puts them on the wire with the
  guest's own MAC (so the real Macs see an ordinary node) and carries what comes
  back. The relay can be any wired machine that is on: a Linux box, a Raspberry Pi
  or another Mac, running Blue's link with no guest (a `relay` mode of the
  same two parts as the tunnel and the bridge, so it needs only a few lines more
  than they do), or existing tools: E-Maculation describes a bridge-mode OpenVPN
  server carrying the frames over a UDP port, which also works for AppleTalk. It
  reaches real Macs and every Blue that is on the tunnel, over Wi-Fi, with no
  translation. The cost is a machine on the wire.
- **A UDP tunnel alone**, between Blues (and other emulators), with no relay: it
  carries Ethernet frames in UDP, so it passes over Wi-Fi and needs no rights.
  Basilisk II and SheepShaver have one on UDP port 6066, by broadcast, so two
  instances on a network speak AppleTalk; matching their format would make Blue
  one of them (their framing hasn't been read here). It doesn't reach real Macs.
- **Translating the MAC on the Wi-Fi host.** The host's MAC goes on the air in the
  guest's place, which AppleTalk allows because it uses a MAC in only two places:
  the frame's header and AARP, which maps an AppleTalk address to a MAC. Blue
  would rewrite AARP's hardware addresses to the host's, answer or relay AARP for
  the guest's address, and give the guest the unicast frames that arrive for the
  host's MAC with the guest's node as DDP's destination (it learns the node from
  the guest's AARP). Two Blues on one host would be told apart the same way. It
  reaches real Macs from Wi-Fi with no second machine, at the cost of the most
  protocol code and the most to get wrong (multicast delivery over Wi-Fi is also
  unreliable: access points send it slowly or filter it). Not tried.
- **Not AppleTalk.** A real Mac with Mac OS 9 and TCP/IP file sharing needs none
  of this: the guest can already open connections to it over IP, as to anything on
  the network, from Wi-Fi or wire (Connect to Server, with its address). The
  other way takes a forwarded port. This covers file sharing and LPR printing;
  it doesn't cover AppleTalk-only programs and printers.

Not a way round it: a "media bridge" (a Wi-Fi client with an Ethernet port) works
only if it handles many MACs, and as far as is known most present one.

## Other ways considered

- **Bridging everything**, IP included, would give the guest an address on the
  network and let it be served without port forwarding, but would put Mac OS 8.5's
  and 9's TCP/IP stack on the network with nothing between. The link carries
  AppleTalk only.
- **macOS's vmnet** bridges VMs to a network, but needs root or the restricted
  `com.apple.vm.networking` entitlement, which is Apple's to grant: no
  better than BPF with a helper, and not an option for an ordinary build.
- **AppleTalk services in the host** (a file or print server): macOS has no AppleTalk
  stack, and Netatalk 4, which brought AppleTalk back (`atalkd`, `papd`), is
  built on the operating system's (its manual says so; a headline says the Linux
  kernel is dropping its own). File sharing is better done over IP. A printer for Mac OS to find in the Chooser is the exception, and
  a different piece: an AppleTalk responder inside Blue, which [printing.md](printing.md#a-virtual-laserwriter-on-appletalk)
  has.
- **AFP over TCP instead** is the answer for file sharing alone (see above), but
  not for real Macs that only speak AppleTalk, printers, or other programs.

## Testing

- **Unit:** the sorting (frames in and out of each kind), the link's interface, the
  echo rule, and two `net` structures joined by a socketpair, so that frames one
  sends the other receives: all without rights, in `make test`.
- **End to end on one host:** two Blue windows over the link (the UDP tunnel
  needs no rights, so it can be the CI's), each opened in the Chooser's
  AppleShare to the other; then on BPF over `en5`.
- **On the network:** the development Mac's `en5` can be used with a test frame
  sent first (a plain AARP probe), and then two Blues on it. Test frames will be
  kept few and labelled. Real hardware, a classic Mac and a printer, is for the
  owner of them to try: it can't be tested otherwise.
- The bridge ships marked experimental until a real Mac has talked to it.

## Open questions

- **The guest's framing.** Confirm Phase 2 SNAP from a capture, and which
  addresses AARP probes and NBP lookups go to (the AppleTalk multicast block or
  the Ethernet broadcast).
- **BPF's echo.** Whether a second `/dev/bpf` on the same interface sees the first's
  sent frames, and whether `BIOCSSEESENT` changes it; and Linux's, where
  `AF_PACKET` sees them as `PACKET_OUTGOING`.
- **`en5`.** Whether its adapter passes promiscuous mode and foreign source MACs.
- **Mac OS 8.5's file sharing over TCP/IP**, which would settle how much IP covers.
- **The real Macs to test against:** their models, whether Ethernet is built in or
  an adapter, their System versions, whether any is LocalTalk-only, and whether
  a printer on EtherTalk is there.
- **The UDP tunnel's format** in Basilisk II and SheepShaver, if Blue is to
  speak it.
- **Wi-Fi hosts**, whether a relay on the wire is acceptable, or the MAC
  translation is wanted; and whether the four-address mode is of any use.

## Order of work

1. **See what the guest sends.** Log the frames' types and first bytes in
   `BLUE_LOG_NET` (for non-IP ones at least), and settle the framing.
2. **The link and the sorting** in `net.c`, with the interface, the guest's MAC and
   the echo rule, and its unit tests (a socketpair link).
3. **The macOS bridge on BPF**, opened directly, with the settings, `--appletalk`
   and the Devices page; tried on `en5` between two Blues, then with a real Mac.
4. **Linux:** `AF_PACKET`, and a TAP device as the way without rights.
5. **The macOS helper**, for Macs that don't have ChmodBPF's rights, before the
   feature is called done.
6. **For Wi-Fi hosts:** the UDP tunnel (also what CI can use), then its relay
   mode. Translating the MAC only if a second machine on the wire is not
   acceptable.
7. **Optionally:** the startup responder.

## Sources

- Netatalk 4 and AppleTalk: [the manual](https://netatalk.io/manual/en/AppleTalk.html)
  ("Classic AFP requires running both atalkd and afpd, while AFP over TCP only
  requires running afpd"), and its
  [4.0 NEWS](https://github.com/Netatalk/netatalk/blob/netatalk-4-0-0/NEWS)
  (AppleTalk support reintroduced).
- AppleTalk with Basilisk II and SheepShaver:
  [68kmla's thread](https://68kmla.org/bb/threads/basilisk-ii-appletalk-networking.42871)
  (it works with libpcap or tun/tap, on wired Ethernet only), and
  [E-Maculation's wireless AppleTalk page](https://www.emaculation.com/doku.php/wireless_appletalk_ss_bii_osx)
  (tunnelling it over UDP).
- vmnet: [Apple's documentation](https://developer.apple.com/documentation/vmnet)
  (`com.apple.vm.networking`).
- AFP over TCP/IP: [AppleShare Client 3.7.4's notes](https://download.info.apple.com/Apple_Support_Area/Apple_Software_Updates/English-North_American/Macintosh/Networking-Communications/AppleShare_Client/AppleShare_Client_3.7.4_Info.txt).
