#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cdimage.h"
#include "disk.h"
#include "display.h"
#include "env.h"
#include "hfsplus.h"
#include "hfsread.h"
#include "hostlib.h"
#include "launcher.h"
#include "usbhost.h"
#include "machinecfg.h"
#include "mem.h"
#include "nk.h"
#include "ppc.h"
#include "printer.h"
#include "oldworld.h"
#include "rom.h"
#include "rtas.h"
#include "serial.h"
#include "settings.h"
#include "share.h"
#include "startup.h"
#include "tools.h"
#include "version.h"
#include "welcome.h"

static int usage(void)
{
	fprintf(stderr,
		BLUE_ABOUT "\n"
		"\n"
		"usage: blue <command> [args]\n"
		"\n"
		"  --version                    Blue's version, and the SDL2, libslirp, libusb and\n"
		"                               Ghostscript it finds\n"
		"  rom info <file>              describe a Mac OS ROM file or 4 MB ROM image\n"
		"  rom config <file>            show the NanoKernel ConfigInfo and memory map\n"
		"  rom parcels <file>           list the parcels in a Mac OS ROM file\n"
		"  rom extract <file> <out>     write the decoded 4 MB Toolbox ROM image\n"
		"  rom trampoline <file> <out>  write the NewWorld Trampoline (ELF)\n"
		"                               (the file may be a disk or CD image: then the Mac OS\n"
		"                               ROM file in its System Folder, as boot would use it)\n"
		"  usb                          list the host's USB devices (for boot's --usb)\n"
		"  ps2pdf <in.ps> <out.pdf>     make a PDF of a PostScript file, as the printer does (the\n"
		"                               Ghostscript Blue carries, or BLUE_GHOSTSCRIPT's)\n"
		"  launch [--settings <file>]   a window to choose the Mac's disks, CDs and settings,\n"
		"                               kept in the settings file, then start it (what a\n"
		"                               double-click on Blue.app or the AppImage opens)\n"
		"  boot [options]               start Mac OS under the native kernel, in a window\n"
		"                               (keyboard and mouse go to the guest), in real time\n"
		"                               until Mac OS shuts down or Blue quits, from the Mac\n"
		"                               OS ROM file in the startup disk's System Folder (the\n"
		"                               one NVRAM's boot-device names, else the first drive\n"
		"                               with one, as a New World Mac's firmware does; with C\n"
		"                               held as it starts or restarts, the first CD's). Once\n"
		"                               the Finder is up, offers to install the guest tools\n"
		"                               on the startup disk if they're missing or from\n"
		"                               another version of Blue (then Mac OS restarts, as\n"
		"                               Special > Restart does)\n"
		"                               With no options, it starts the machine saved in the\n"
		"                               settings file (--save), if there is one\n"
		"      --rom <file>             use this Mac OS ROM file or 4 MB ROM image instead\n"
		"      --old-world              experimental System 7.1 to 8.1 support (requires --rom)\n"
		"                               offers Blue Enhancements, Game Controllers,\n"
		"                               RAVE from 7.1.2 and Pippin from 7.5.3; resizing\n"
		"                               on 7.1.2, 7.5.3 (see the README) and 8.1\n"
		"      --enabler <file>         MacBinary System Enabler for Old World Mode\n"
		"      --ram <MB>               RAM size (default 128)\n"
		"      --cpu g3|g4              G3 (750, default) or G4 (7400, AltiVec)\n"
		"      --headless               no window: guest time counts instructions (runs are\n"
		"                               reproducible) unless --realtime, until --max\n"
		"      --realtime               with --headless: guest time follows the host clock\n"
		"      --instruction-time       in the window too, guest time counts instructions\n"
		"                               (scripted runs are reproducible)\n"
		"      --window                 (the default; still accepted)\n"
		"      --no-idle                in real time, don't sleep while the guest is idle\n"
		"      --no-fast-start          in real time, don't run guest time faster until the\n"
		"                               Finder is up\n");
	fprintf(stderr,
		"      --no-sound               don't play the guest's sound (only played in the\n"
		"                               window, in real time)\n"
		"      --no-mic                 Mac OS records silence: your microphone is never\n"
		"                               opened (in real time, it's opened only while Mac OS\n"
		"                               records from it; F12's menu turns it off and on)\n"
		"      --mic-file <file.wav>    the microphone hears this WAV file, over and over,\n"
		"                               instead (in instruction time too)\n"
		"      --no-right-click         the right mouse button is the Mac's second button (a USB\n"
		"                               mouse's), instead of a Control-click (F12's menu too)\n"
		"      --scale auto|1|2|3|4     the window's: the display's pixels to a screen pixel,\n"
		"                               a whole number (auto, the default: Mac OS at about 80\n"
		"                               pixels per inch, as on a 1999 Mac; F12's menu changes\n"
		"                               it); with the guest tools, a resized window asks Mac\n"
		"                               OS for its size in pixels over this\n"
		"      --integer-scale          the window scales a screen that isn't its own size\n"
		"                               (without the guest tools, or a resolution chosen in\n"
		"                               Mac OS) by whole numbers only (crisp pixels; may\n"
		"                               leave a border)\n"
		"      --no-status-bar          start without the window's status bar (its lights\n"
		"                               and the processor's speed; F12's menu shows it)\n"
		"      --seamless               seamless mode: Mac OS's windows float over your\n"
		"                               desktop once the Finder and Blue Enhancements run\n"
		"      --usb <VID:PID>|<BUS-PORT>\n"
		"                               in real time, pass this device to Mac OS 8.1 or later\n"
		"                               (8.1 requires USB extensions), into one of the Mac's\n"
		"                               two USB ports (repeatable; lsusb's IDs, or where it's\n"
		"                               plugged in, as 1-2.3; F12's menu lists them)\n"
		"      --usb-test-disk <file>   plug the USB test disk into a USB port: a USB mass\n"
		"                               storage device whose medium is this image (for tests\n"
		"                               and debugging; in instruction time too)\n"
		"      --no-net                 in real time, no network behind the guest's Ethernet\n"
		"                               (with: NAT to the host's, DHCP on 10.0.2.0/24)\n"
		"      --forward <tcp|udp>:[<address>:]<port>:<guest port>\n"
		"                               in real time, send connections to this port of the\n"
		"                               host's to the guest's, so that Mac OS can serve\n"
		"                               (address 127.0.0.1, this computer only, without one;\n"
		"                               0.0.0.0 is all of them; repeatable, up to 16)\n"
		"      --no-modem               no internal modem (a window or real time has one,\n"
		"                               whose calls go over TCP: ATDT host:port)\n"
		"      --no-printer             disable the LPR printer (10.0.2.5, queue \"blue\")\n"
		"                               and the virtual ImageWriter\n"
		"      --modem-listen [<address>:]<port>\n"
		"                               in real time, a connection to this port is a call\n"
		"                               to the modem: it rings (ATA, or S0 answers)\n"
		"      --modem-phonebook <file> numbers the modem dials: lines of\n"
		"                               \"NUMBER HOST:PORT [telnet|raw]\"\n"
		"      --serial <device>        in real time, the Mac has a serial port (where the iMac's\n"
		"                               infrared port was) on this host serial device, as\n"
		"                               /dev/cu.usbserial-1410 or /dev/ttyUSB0; \"pty\" makes\n"
		"                               a pseudo-terminal for other programs to open;\n"
		"                               \"imagewriter\" prints to PDF from System 7\n");
	fprintf(stderr,
		"      --no-gpu                 the guest tools' 3D engine draws in software (in real\n"
		"                               time it draws with the GPU, if there's OpenGL 3.3)\n"
		"      --interp                 interpret PowerPC code instead of translating it\n"
		"      --seconds <s>            stop after s seconds of host time\n"
		"      --fixed-time <unix time> start the guest clock here, not at the host's time\n"
		"                               (with instruction time, runs are reproducible)\n"
		"      --input <file>           scripted input, lines of \"<insn count> <command>\":\n"
		"                               move X Y, click X Y, dblclick X Y, down, up,\n"
		"                               motion DX DY (the mouse moved, as games read it),\n"
		"                               key HEX [down|up] (48, 49, 4A: volume up, down,\n"
		"                               mute), eject (the eject key), resize W H,\n"
		"                               screenshot FILE,\n"
		"                               floppy insert FILE, floppy eject, cdrom insert FILE,\n"
		"                               cdrom eject, modem ring|pickup|hangup, modem recv TEXT\n"
		"                               (the modem's far end), usb connect FILE (the USB test\n"
		"                               disk), usb disconnect [PORT], mic play FILE, mic stop,\n"
		"                               tools install|later|never (the answer to that offer;\n"
		"                               never: Don't Ask Again), tools offer (the offer, now)\n"
		"      --max <n>                stop after n PowerPC instructions (with --headless,\n"
		"                               500000000 unless given)\n");
	fprintf(stderr,
		"      --io-ram                 back touched I/O pages with plain RAM and keep going\n"
		"      --trace                  log every instruction to stderr\n"
		"      --trace-from <n>         start logging after n instructions (implies --trace)\n"
		"      --trace-reg <r>          include GPR r in each log line (r24 = 68k pc)\n"
		"      --trace-range <lo:hi>    log only instructions at hex addresses lo..hi, with\n"
		"                               instruction counts, r3-r5 and lr (implies --trace)\n"
		"      --trace-insn <hex>       ... and only this instruction word\n"
		"      --watch <hex addr>       log every write to the page holding addr\n"
		"      --traps <n>              log the first n 68k A-line traps\n"
		"      --traps-after <n>        ... starting after n instructions\n");
	fprintf(stderr,
		"      --disk <image>           attach a disk image (writable if the file is; a\n"
		"                               compressed one, .dmg or Disk Copy 6, read-only);\n"
		"                               drives are numbered, and tried for startup, in\n"
		"                               command-line order. Eight slots total for disks, CDs,\n"
		"                               the shared folder and a boot floppy.\n"
		"      --cdrom <image>          attach an image read-only, in a CD-ROM drive (whose\n"
		"                               disc can be swapped in a window: drop an image on it,\n"
		"                               or Insert... in the menu, F12)\n"
		"      --cdrom-drive            an empty CD-ROM drive (add explicitly in Old World Mode)\n"
		"      --floppy <image>         a floppy image for the floppy drive (raw 400K, 720K,\n"
		"                               800K, 1440K or 2880K, Disk Copy 4.2, or compressed:\n"
		"                               .dmg, Disk Copy 6); the first is in it at startup, the\n"
		"                               others go in, in turn, as Mac OS ejects the one in\n"
		"      --boot-floppy            start from a temporary copy of the first --floppy\n"
		"                               (System 7, requires --old-world); others stay removable\n"
		"      --floppy-drive           an empty floppy drive (add explicitly in Old World Mode)\n"
		"      --share <folder>         show a host folder to Mac OS as a volume; what Mac OS\n"
		"                               changes on it is written back when it shuts down\n"
		"      --nvram <file>           keep NVRAM (PRAM, settings) in this file; Mac OS 9.1\n"
		"                               and later's Startup Disk choice is kept there too\n"
		"      --settings <file>|none   Blue's own settings (game controllers' mappings, and\n"
		"                               the machine --save keeps) in this file, or none;\n"
		"                               without, a window in real time (without --input)\n"
		"                               keeps them in the platform's place\n"
		"      --machine <name>         start the saved machine of this name (they are made in\n"
		"                               the launcher, or the settings file): it's the one\n"
		"                               started without the option from then on\n"
		"      --save                   keep the machine these options describe (the drives,\n"
		"                               CPU, RAM, ROM, NVRAM, shared folder, floppies, scale,\n"
		"                               status bar, network, forwarded ports, modem, USB,\n"
		"                               sound and GPU options, with\n"
		"                               the saved machine's for what isn't given) in the\n"
		"                               settings file, then start it; options given when it's\n"
		"                               started come before the saved ones (--disk, --cdrom or\n"
		"                               --cdrom-drive replace all its drives)\n"
		"      --screenshot <file.png>  save the screen when the run ends\n"
		"      --dump-ram <file>        save guest RAM when the run ends\n"
		"      --log-hostcalls          log driver requests handled natively\n");
	fprintf(stderr,
		"  disk toc <image>             list a CD image's tracks (a .cue, .nrg, .mds, .ccd or\n"
		"                               .chd's, or one data track) as its CD-ROM drive gives\n"
		"                               them\n"
		"  disk create [--hfs+] <file> <size> [name]\n"
		"                               make a disk image holding an empty HFS volume, or\n"
		"                               HFS+ (Mac OS Extended, 20M or more, in an HFS wrapper\n"
		"                               as Mac OS 9 makes them) with --hfs+ (size in bytes,\n"
		"                               or with K, M or G; 1M to 128G, or a floppy's: 400K,\n"
		"                               720K, 800K or 1440K)\n"
		"  disk resize <file> <size>    make a disk image bigger, up to 128G, and its HFS+\n"
		"                               volume with it (the volume fills the image, or the\n"
		"                               last partition of its Apple partition map)\n"
		"  tools create <file>          make a volume of the guest tools, to install them by\n"
		"                               hand (attach it with --cdrom; drag its files onto\n"
		"                               the System Folder); in a window, Blue offers to\n"
		"                               install them itself\n"
		"  run-raw <file> <addr> [n]    load raw PowerPC code at hex <addr> in 64 MB of\n"
		"                               RAM, run up to n instructions, dump registers\n");
	return 2;
}

static int write_file(const char *path, const void *data, size_t size)
{
	FILE *f = fopen(path, "wb");
	if (!f || fwrite(data, 1, size, f) != size) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		if (f)
			fclose(f);
		return 1;
	}
	return fclose(f) ? 1 : 0;
}

/* Whether a file is a ROM file (4 MB, or a bootinfo file) rather than a disk image; true if unreadable */
static bool is_rom_file(const char *path)
{
	FILE *f = fopen(path, "rb");
	char head[128];
	if (!f)
		return true;            /* rom_load() says why */
	size_t n = fread(head, 1, sizeof head, f);
	bool rom = (n >= 11 && !memcmp(head, "<CHRP-BOOT>", 11)) ||
		   (n == sizeof head && !head[0] && !memcmp(head + 65, "tbxi", 4));
	if (!rom && fseek(f, 0, SEEK_END) == 0)
		rom = ftell(f) == ROM_IMAGE_SIZE;
	fclose(f);
	return rom;
}

static int cmd_rom(int argc, char **argv)
{
	if (argc < 2)
		return usage();

	const char *sub = argv[0], *path = argv[1];
	struct rom rom;
	struct startup start;
	char err[256], note[8], *from = start.from;

	from[0] = '\0';
	if (is_rom_file(path)) {
		if (rom_load(path, &rom, err, sizeof err)) {
			fprintf(stderr, "%s\n", err);
			return 1;
		}
	} else {
		int found = startup_rom(&path, 1, NULL, 0, &rom, &start, note, sizeof note);
		if (found > 0)
			fprintf(stderr, "%s: not a ROM file, nor a disk image with a Mac OS ROM file in its System Folder\n",
				path);
		if (found)
			return 1;
		if (strcmp(sub, "info") != 0)
			fprintf(stderr, "rom: %s\n", from);
	}

	int rc = 0;
	if (strcmp(sub, "info") == 0) {
		char nk[40], version[64];
		uint32_t stored = rom_stored_checksum(&rom), computed = rom_computed_checksum(&rom);

		rom_nanokernel_id(&rom, nk, sizeof nk);
		printf("file:          %s (%zu bytes)\n", from[0] ? from : path, rom.file_size);
		if (rom.format == ROM_FORMAT_BOOTINFO || rom.format == ROM_FORMAT_PARCELS) {
			printf("format:        NewWorld bootinfo, %s\n",
			       rom.format == ROM_FORMAT_PARCELS ? "parcels" : "LZSS Toolbox image");
			printf("compatible:    %s\n", rom.compatible);
			if (rom.elf_size)
				printf("trampoline:    ELF at 0x%X, %u bytes, entry 0x%08X\n",
				       rom.elf_offset, rom.elf_size, rom.elf_entry);
			if (rom.format == ROM_FORMAT_PARCELS) {
				printf("parcels:       %u at 0x%X, %u bytes (\"rom parcels\" lists them)\n",
				       rom.parcels.count, rom.lzss_offset, rom.lzss_size);
				if (rom_file_version(&rom, version, sizeof version))
					printf("file version:  %s\n", version);
			} else {
				printf("toolbox image: %u bytes compressed at 0x%X -> %u bytes\n",
				       rom.lzss_size, rom.lzss_offset, ROM_IMAGE_SIZE);
			}
		} else {
			printf("format:        raw 4 MB ROM image\n");
		}
		printf("checksum:      0x%08X (%s)\n", stored, stored == computed ? "ok" : "MISMATCH");
		printf("rom version:   0x%04X, release 0x%04X\n", rom_version(&rom), rom_release(&rom));
		printf("nanokernel id: \"%s\"\n", nk);
		printf("resource map:  0x%08X\n", rom_resource_map_offset(&rom));
		printf("trap tables:   0x%08X\n", rom_trap_table_offset(&rom));
	} else if (strcmp(sub, "config") == 0) {
		struct nk_config ci;
		if (nk_config_parse(&rom, &ci, err, sizeof err)) {
			fprintf(stderr, "%s: %s\n", path, err);
			rc = 1;
		} else {
			nk_config_dump(&rom, &ci, stdout);
		}
	} else if (strcmp(sub, "parcels") == 0) {
		if (rom.format != ROM_FORMAT_PARCELS)
			fprintf(stderr, "%s: no parcels in this file\n", path);
		for (unsigned k = 0; k < rom.parcels.count; k++) {
			const struct parcel *p = &rom.parcels.list[k];
			printf("'%s' flags 0x%05X", p->type, p->flags);
			if (p->a[0] || p->b[0])
				printf("  %s / %s", p->a, p->b);
			printf("\n");
			for (unsigned j = 0; j < p->count; j++) {
				const struct parcel_blob *b = &p->blobs[j];
				printf("    '%s' flags 0x%05X %8u bytes  %s", b->type, b->flags, b->size, b->name);
				if (strcmp(b->type, "cstr") == 0 || strcmp(b->type, "csta") == 0)
					for (uint32_t o = 0; o < b->size; o += (uint32_t)strnlen((const char *)b->data + o, b->size - o) + 1)
						printf(" \"%.*s\"", (int)strnlen((const char *)b->data + o, b->size - o), b->data + o);
				printf("\n");
			}
		}
		rc = rom.format != ROM_FORMAT_PARCELS;
	} else if (strcmp(sub, "extract") == 0 && argc >= 3) {
		rc = write_file(argv[2], rom.image, ROM_IMAGE_SIZE);
	} else if (strcmp(sub, "trampoline") == 0 && argc >= 3) {
		if (!rom.elf_size) {
			fprintf(stderr, "%s: no Trampoline in this file\n", path);
			rc = 1;
		} else {
			rc = write_file(argv[2], rom.file + rom.elf_offset, rom.elf_size);
		}
	} else {
		rc = usage();
	}

	rom_free(&rom);
	return rc;
}

static int cmd_run_raw(int argc, char **argv)
{
	if (argc < 2)
		return usage();

	const uint32_t ram_size = 64u << 20;
	uint32_t addr = (uint32_t)strtoul(argv[1], NULL, 16);
	uint64_t budget = argc >= 3 ? strtoull(argv[2], NULL, 0) : 100000000ull;

	FILE *f = fopen(argv[0], "rb");
	if (!f) {
		fprintf(stderr, "%s: %s\n", argv[0], strerror(errno));
		return 1;
	}

	struct mem mem;
	if (mem_init(&mem)) {
		fprintf(stderr, "cannot reserve guest address space\n");
		fclose(f);
		return 1;
	}
	mem_map(&mem, 0, ram_size, MEM_RWX);

	size_t n = 0;
	if (addr < ram_size)
		n = fread(mem_ptr(&mem, addr), 1, ram_size - addr, f);
	fclose(f);
	if (n == 0) {
		fprintf(stderr, "%s: nothing loaded at 0x%08X\n", argv[0], addr);
		mem_free(&mem);
		return 1;
	}

	struct ppc_cpu cpu;
	ppc_init(&cpu, &mem);
	cpu.pc = addr;
	cpu.gpr[1] = ram_size - 0x100;
	if (getenv("BLUE_TRACE"))
		cpu.trace = stderr;

	enum ppc_exit e = ppc_run(&cpu, budget);
	printf("exit: %s at %08x (insn %08x", ppc_exit_name(e), cpu.pc, cpu.exit_insn);
	if (e == PPC_EXIT_DSI || e == PPC_EXIT_ISI)
		printf(", %s 0x%08x", cpu.fault_write ? "write" : "read", cpu.fault_addr);
	printf(")\n");
	ppc_dump(&cpu, stdout);

	mem_free(&mem);
	return 0;
}

/*
 * The machine to start again with, when a run ends to apply what its Settings chose (nk_boot() puts it
 * here, and gives NK_APPLY): the run's drives and the rest are let go of by then
 */
static struct settings_machine applied;

static int start_machine(struct nk_boot_options *opt, const char *rom_path, const char *share_dir, bool headless,
			 bool in_window, int argc, char **argv);

/*
 * A run that ended to apply Settings, run again with them: as many times as they're applied. It's the
 * thread of a window that's running already, whose window the machine opens its own in.
 */
static int run_applied(struct nk_boot_options *opt, int argc, char **argv)
{
	static struct settings_machine now;
	int rc = NK_APPLY;
	while (rc == NK_APPLY) {
		now = applied;
		machinecfg_reset(opt);
		const char *rom_path = NULL, *share_dir = NULL;
		machinecfg_apply(&now, opt, &rom_path, &share_dir);
		rc = start_machine(opt, rom_path, share_dir, false, true, argc, argv);
	}
	return rc;
}

/* The machine, then its ROM and shared folder let go of (what Mac OS changed in the folder is written back) */
static int run_once(struct nk_boot_options *opt, struct rom *rom, struct share *share)
{
	int rc = nk_boot(rom, opt);
	rom_free(rom);
	if (share_close(share))
		rc = 1;
	return rc;
}

struct boot {
	struct rom *rom;
	struct nk_boot_options *opt;
	struct share *share;
	int argc;
	char **argv;
};

/* The body of the window's thread: the machine, and again with Settings that were applied */
static int boot_machine(void *arg)
{
	struct boot *b = arg;
	int rc = run_once(b->opt, b->rom, b->share);
	return rc == NK_APPLY ? run_applied(b->opt, b->argc, b->argv) : rc;
}

/*
 * No drive has a System Folder with a Mac OS ROM file: why, in the terminal
 * and (but with --headless) over a black screen in the window, until Quit.
 * A Pippin disc gets its own words, with the command that adds a Mac OS
 * disk to these arguments. The exit status is 1 either way.
 */
static int no_startup_disk(const struct nk_boot_options *opt, bool images, bool headless, int argc, char **argv)
{
	static char text[2048], command[2 * PATH_MAX + 1024];
	char blue[PATH_MAX + 8], name[HFSREAD_NAME_MAX];
	bool moved;
	unsigned drive;
	struct welcome_boot b = { blue, argc, argv, images, NULL, NULL };
	if (!welcome_command(blue, sizeof blue, &moved))
		snprintf(blue, sizeof blue, "blue");
	if (startup_pippin(opt->disk, opt->disks, &drive, name, sizeof name)) {
		b.pippin = name;
		b.pippin_image = opt->disk[drive];
	}
	welcome_no_startup(&b, text, sizeof text, command, sizeof command);
	fprintf(stderr, "%s\n", text);
	if (!headless)
		welcome_notice(text, command[0] ? command : NULL);
	return 1;
}

/* `path` of the saved machine isn't there: 0 if it is, else why, with what it was for and where it was saved */
static int saved_file_missing(const char *path, const char *what, const char *settings)
{
	if (!path[0] || access(path, R_OK) == 0)
		return 0;
	fprintf(stderr, "%s: %s\n  (the saved machine's %s, in %s: put it back, change the file, or leave the saved "
		"machine out with --settings none)\n", path, strerror(errno), what, settings);
	return 1;
}

/* Check the combined drive list before saving it or opening any images. */
static bool drives_fit(const struct nk_boot_options *opt, const char *share)
{
	if (opt->disks + (share != NULL) + opt->boot_floppy <= NK_MAX_DISKS)
		return true;
	fprintf(stderr, "at most %d drives, including CD-ROM drives, the shared folder and a boot floppy\n", NK_MAX_DISKS);
	return false;
}

/* Check explicit --usb requests against the effective drives before --save.
 * Saved choices stay on disk when starting a system without USB. */
static int check_usb_startup(const struct nk_boot_options *opt, const char *rom)
{
	if (!opt->usbs || !opt->old_world)
		return 0;
	struct nk_boot_options check = *opt;
	check.rom_file = rom;
	struct oldworld_startup early;
	char why[256];
	if (!opt->boot_floppy && oldworld_start(&check, &early, NULL, NULL, why, sizeof why) == 1 &&
	    oldworld_usb(true, early.version))
		return 0;
	fprintf(stderr, "--usb: Old World Mode needs a Mac OS 8.1 startup disk and USB extensions for passthrough.\n");
	return 2;
}

/*
 * The machine the settings file saves (settings.h), under the options given:
 * what they say comes first, field by field, and their drives (or their
 * floppies) replace all of the saved machine's. With --save, the whole is
 * kept in the file. Like the rest of the file, it's for a window in real
 * time without a script, or --settings FILE. 0, or the exit status.
 */
static int saved_machine(struct nk_boot_options *opt, const char **rom, const char **share, bool ram_given,
			 bool cpu_given, bool scale_given, bool save, const char *machine)
{
	static struct settings file;
	static struct settings_machine given, whole;     /* (what the options point into stays) */
	char path[SETTINGS_PATH], why[1200];

	bool explicit_usb = opt->usbs != 0;
	settings_run_path(opt->settings, opt->window, opt->realtime, opt->input_script != NULL, path, sizeof path);
	if (!path[0]) {
		if (save || machine)
			fprintf(stderr, "%s: this run keeps no settings file (it isn't a window in real time, or "
				"has --settings none): --settings FILE names one\n", save ? "--save" : "--machine");
		return save || machine ? 2 : check_usb_startup(opt, *rom);
	}
	bool fits = machinecfg_from_options(&given, opt, *rom, *share, ram_given, scale_given);
	if (cpu_given)                 /* --cpu g3 overrides a saved G4 too */
		given.g4 = opt->g4;
	/* (a file that can't be read is said by the run: it goes by its options and Blue's own settings) */
	bool unread = settings_load(&file, path, why, sizeof why) != 0;
	if (save && (unread || !fits)) {
		fprintf(stderr, "--save: %s\n", unread ? why : "a path is too long for the settings file");
		return 1;
	}
	if (machine) {
		/* (the machine of that name is the one chosen from then on, kept as it's chosen: bare `boot` starts it next) */
		int k = unread ? -1 : settings_machine_find(&file, machine);
		if (unread || k < 0) {
			if (unread) {
				fprintf(stderr, "--machine: %s\n", why);
				return 1;
			}
			fprintf(stderr, "--machine: no machine called \"%s\" in %s (", machine, path);
			for (unsigned j = 0; j < settings_machine_count(&file); j++)
				fprintf(stderr, "%s\"%s\"", j ? ", " : "", settings_machine_label(settings_machine_nth(&file, j)));
			fprintf(stderr, ")\n");
			return 2;
		}
		if (k > 0) {
			settings_machine_choose(&file, (unsigned)k);
			if (settings_save(&file, path, why, sizeof why))
				fprintf(stderr, "settings: %s\n", why);
		}
	}
	if (unread || !fits)
		return check_usb_startup(opt, *rom);
	whole = file.machine;
	settings_machine_overlay(&whole, &given);
	if (settings_machine_given(&file.machine)) {
		opt->saved_machine = !settings_machine_given(&given);
		machinecfg_apply(&whole, opt, rom, share);
		if (!given.drives && file.machine.drives) {
			if (file.machine.name[0])
				printf("settings: starting the machine \"%s\" saved in %s\n", file.machine.name, path);
			else
				printf("settings: starting the machine saved in %s\n", path);
		}
		/* (a drive or a folder of the file's that has gone: said, not left out, which would start another disk) */
		for (unsigned k = 0; !given.drives && k < file.machine.drives; k++)
			if (saved_file_missing(file.machine.drive[k].path, "drive", path))
				return 1;
		for (unsigned k = 0; !given.floppies && k < file.machine.floppies; k++)
			if (saved_file_missing(file.machine.floppy[k], "floppy", path))
				return 1;
		if ((!given.share[0] && saved_file_missing(file.machine.share, "shared folder", path)) ||
		    (!given.rom[0] && saved_file_missing(file.machine.rom, "ROM file", path)))
			return 1;
	}
	if (explicit_usb && check_usb_startup(opt, *rom))
		return 2;
	if (save) {
		char err[1200];
		if (!drives_fit(opt, *share))
			return 2;
		file.machine = whole;
		if (!settings_machine_absolute(&file.machine)) {
			fprintf(stderr, "--save: a path is too long for the settings file\n");
			return 1;
		}
		if (settings_save(&file, path, err, sizeof err)) {
			fprintf(stderr, "--save: %s\n", err);
			return 1;
		}
		printf("settings: saved the machine in %s\n", path);
		opt->saved_machine = true;
	}
	return 0;
}

/*
 * Starts the machine the options describe, once they're all given: the empty
 * drives a window has, the ROM file (the startup disk's, or --rom's) and the
 * shared folder, then the machine. `in_window`: this is the thread of a
 * window that's running already (the launcher's), so there's no window to run
 * (and no window for a missing startup disk to be said in: it's said here).
 */
static int start_machine(struct nk_boot_options *opt, const char *rom_path, const char *share_dir, bool headless,
			 bool in_window, int argc, char **argv)
{
	if (!drives_fit(opt, share_dir))
		return 2;
	/*
	 * Where someone can put discs in as Mac OS runs (a window, real time), an
	 * empty CD-ROM drive and floppy drive if none was given, as with
	 * --cdrom-drive and --floppy-drive. (Not in instruction-time runs without
	 * a window: they stay as they were, the same instruction for instruction.
	 * Old World Mode also keeps the drive list exactly as supplied.)
	 */
	if ((opt->window || opt->realtime) && !opt->old_world) {
		bool cd = false;
		for (unsigned k = 0; k < opt->disks; k++)
			cd |= opt->cdrom[k];
		if (!cd && opt->disks + (share_dir != NULL) < NK_MAX_DISKS) {
			opt->cdrom[opt->disks] = true;
			opt->disk[opt->disks++] = NULL;
			opt->auto_cdrom = true;
		} else if (!cd) {
			printf("drives: no CD-ROM drive: all %d drives are taken%s\n", NK_MAX_DISKS,
			       share_dir ? " (the shared folder's included)" : "");
		}
		opt->floppy_drive = true;
	}

	struct rom rom;
	char err[256], version[64];
	int found = 0;
	struct startup start = { 0 };
	if (opt->boot_floppy && !opt->old_world) {
		snprintf(err, sizeof err, "Floppy startup needs Old World Mode.");
		goto need_old_world;
	}
	if (rom_path && oldworld_required(opt, NULL, err, sizeof err))
		goto need_old_world;
	if (rom_path || opt->old_world) {
		found = opt->old_world ? oldworld_rom(rom_path, &rom, err, sizeof err) :
					rom_load(rom_path, &rom, err, sizeof err);
		if (found)
			fprintf(stderr, "%s\n", err);
	} else {
		/* (Open Firmware's boot-device, in NVRAM, may choose it: see startup.h) */
		static uint8_t nvram[RTAS_NVRAM_SIZE];
		FILE *f = opt->nvram ? fopen(opt->nvram, "rb") : NULL;
		bool have_nvram = f && fread(nvram, 1, sizeof nvram, f) == sizeof nvram;
		if (f)
			fclose(f);
		char note[HFSREAD_PATH_MAX + 512];
		found = startup_rom(opt->disk, opt->disks, have_nvram ? nvram : NULL, sizeof nvram, &rom, &start, note,
				    sizeof note);
		if (oldworld_required(opt, start.chosen ? &start : NULL, err, sizeof err)) {
			if (!found)
				rom_free(&rom);
			goto need_old_world;
		}
		opt->rom_from_disk = !found;
		opt->rom_disk = start.drive;
		opt->rom_part = start.part;
		opt->rom_chosen = start.chosen;
		if (note[0])
			printf("rom: %s: starting up from the first drive with one\n", note);
		bool images = false;
		for (unsigned k = 0; k < opt->disks; k++)
			images |= opt->disk[k] != NULL;
		if (found > 0)
			return no_startup_disk(opt, images, headless || in_window, argc, argv);
		if (!found && rom_file_version(&rom, version, sizeof version))
			printf("rom: %s (Mac OS ROM %s, %zu bytes)%s\n", start.from, version, rom.file_size,
			       start.chosen ? ", which boot-device names" : "");
		else if (!found)
			printf("rom: %s (Toolbox release 0x%04X, %zu bytes)%s\n", start.from, rom_release(&rom),
			       rom.file_size, start.chosen ? ", which boot-device names" : "");
	}
	struct share *share = NULL;
	if (!found && share_dir) {
		share = share_open(share_dir, opt->fixed_time);
		if (!share) {
			rom_free(&rom);
			found = 1;
		}
	}
	if (found)
		return 1;
	opt->share = share;
	opt->rom_file = rom_path;
	opt->apply = opt->window && opt->realtime ? &applied : NULL;    /* (Settings can start the machine again) */
	/*
	 * (with a window, the machine runs on a thread of its own, and this one runs the window: unless this is
	 * that thread already, the launcher's, or a run's again after Settings)
	 */
	if (opt->window && !in_window) {
		struct boot boot = { &rom, opt, share, argc, argv };
		return display_main(boot_machine, &boot);
	}
	return run_once(opt, &rom, share);

need_old_world:
	fprintf(stderr, "%s\nUse --old-world --rom FILE and, if needed, --enabler FILE.\n", err);
	if (!headless && !in_window)
		welcome_notice(err, NULL);
	return 1;
}

static int cmd_boot(int argc, char **argv)
{
	struct nk_boot_options opt = {
		.ram_size = 128u << 20,
		.max_insns = 500000000ull,
		.trace_reg = -1,
	};
	bool max_given = false, instruction_time = false, headless = false, ram_given = false, scale_given = false;
	bool save = false, cpu_given = false;
	const char *machine = NULL;
	const char *rom_path = NULL, *share_dir = NULL;
	for (int k = 0; k < argc; k++) {
		if (strcmp(argv[k], "--rom") == 0 && k + 1 < argc) {
			rom_path = argv[++k];
		} else if (strcmp(argv[k], "--old-world") == 0) {
			opt.old_world = true;
		} else if (strcmp(argv[k], "--enabler") == 0 && k + 1 < argc) {
			opt.enabler = argv[++k];
		} else if (strcmp(argv[k], "--cpu") == 0) {
			if (++k == argc || (strcmp(argv[k], "g3") && strcmp(argv[k], "g4"))) {
				fprintf(stderr, "--cpu must be g3 or g4\n");
				return 2;
			}
			opt.g4 = !strcmp(argv[k], "g4");
			cpu_given = true;
		} else if (strcmp(argv[k], "--ram") == 0 && k + 1 < argc) {
			unsigned long mb = strtoul(argv[++k], NULL, 0);
			if (mb < 8 || mb > 1024) {
				fprintf(stderr, "--ram must be between 8 and 1024 MB\n");
				return 2;
			}
			opt.ram_size = (uint32_t)mb << 20;
			ram_given = true;
		} else if (strcmp(argv[k], "--max") == 0 && k + 1 < argc) {
			opt.max_insns = strtoull(argv[++k], NULL, 0);
			max_given = true;
		} else if (strcmp(argv[k], "--io-ram") == 0) {
			opt.io_as_ram = true;
		} else if (strcmp(argv[k], "--trace") == 0) {
			opt.trace = true;
		} else if (strcmp(argv[k], "--trace-from") == 0 && k + 1 < argc) {
			opt.trace = true;
			opt.trace_from = strtoull(argv[++k], NULL, 0);
		} else if (strcmp(argv[k], "--window") == 0) {
			/* (the default) */
		} else if (strcmp(argv[k], "--headless") == 0) {
			headless = true;
		} else if (strcmp(argv[k], "--input") == 0 && k + 1 < argc) {
			opt.input_script = argv[++k];
		} else if (strcmp(argv[k], "--settings") == 0 && k + 1 < argc) {
			opt.settings = argv[++k];
		} else if (strcmp(argv[k], "--machine") == 0 && k + 1 < argc) {
			machine = argv[++k];
		} else if (strcmp(argv[k], "--save") == 0) {
			save = true;
		} else if (strcmp(argv[k], "--fixed-time") == 0 && k + 1 < argc) {
			opt.fixed_time = strtoll(argv[++k], NULL, 0);
		} else if (strcmp(argv[k], "--interp") == 0) {
			opt.interp = true;
		} else if (strcmp(argv[k], "--no-idle") == 0) {
			opt.no_idle = true;
		} else if (strcmp(argv[k], "--no-fast-start") == 0) {
			opt.no_fast_start = true;
		} else if (strcmp(argv[k], "--no-sound") == 0) {
			opt.no_sound = true;
		} else if (strcmp(argv[k], "--no-mic") == 0) {
			opt.no_mic = true;
		} else if (strcmp(argv[k], "--no-right-click") == 0) {
			opt.no_right_click = true;
		} else if (strcmp(argv[k], "--mic-file") == 0 && k + 1 < argc) {
			opt.mic_file = argv[++k];
		} else if (strcmp(argv[k], "--integer-scale") == 0) {
			opt.integer_scale = true;
		} else if (strcmp(argv[k], "--scale") == 0 && k + 1 < argc) {
			const char *s = argv[++k];
			scale_given = true;
			if (strcmp(s, "auto") == 0) {
				opt.scale = DISPLAY_SCALE_AUTO;
			} else if (s[0] >= '1' && s[0] <= '0' + DISPLAY_SCALE_MAX && !s[1]) {
				opt.scale = (unsigned)(s[0] - '0');
			} else {
				fprintf(stderr, "--scale wants auto, 1, 2, 3 or 4\n");
				return 2;
			}
		} else if (strcmp(argv[k], "--no-status-bar") == 0) {
			opt.no_status_bar = true;
		} else if (strcmp(argv[k], "--seamless") == 0) {
			opt.seamless = true;
		} else if (strcmp(argv[k], "--usb") == 0 && k + 1 < argc) {
			if (opt.usbs >= NK_MAX_USB) {
				fprintf(stderr, "at most %d USB devices (the Mac has %d ports)\n", NK_MAX_USB, NK_MAX_USB);
				return 2;
			}
			char spec[SETTINGS_USB_SPEC];
			if (!settings_usb_spec(argv[k + 1], spec, sizeof spec)) {
				fprintf(stderr, "--usb %s: it's VID:PID in hex (as lsusb says), or where the device is plugged in "
					"(1-2.3)\n", argv[k + 1]);
				return 2;
			}
			opt.usb[opt.usbs++] = argv[++k];
		} else if (strcmp(argv[k], "--usb-test-disk") == 0 && k + 1 < argc) {
			opt.usb_disk = argv[++k];
		} else if (strcmp(argv[k], "--forward") == 0 && k + 1 < argc) {
			struct settings_forward f;
			char why[200];
			if (opt.forwards >= NET_MAX_FORWARDS) {
				fprintf(stderr, "--forward: at most %d forwarded ports\n", NET_MAX_FORWARDS);
				return 2;
			}
			if (!settings_forward_parse(argv[k + 1], &f, why, sizeof why) ||
			    !machinecfg_forward_net(&f, &opt.forward[opt.forwards])) {
				fprintf(stderr, "--forward %s: %s\n", argv[k + 1], why);
				return 2;
			}
			for (unsigned j = 0; j < opt.forwards; j++) {
				struct settings_forward other;
				machinecfg_forward_settings(&opt.forward[j], &other);
				if (settings_forward_conflict(&other, &f)) {
					fprintf(stderr, "--forward %s: port %u of the host is forwarded already\n", argv[k + 1], f.host_port);
					return 2;
				}
			}
			opt.forwards++;
			k++;
		} else if (strcmp(argv[k], "--no-net") == 0) {
			opt.no_net = true;
		} else if (strcmp(argv[k], "--no-modem") == 0) {
			opt.no_modem = true;
		} else if (strcmp(argv[k], "--no-printer") == 0) {
			opt.no_printer = true;
		} else if (strcmp(argv[k], "--modem-listen") == 0 && k + 1 < argc) {
			char why[200];
			if (!settings_listen_ok(argv[k + 1], why, sizeof why)) {
				fprintf(stderr, "--modem-listen %s: %s\n", argv[k + 1], why);
				return 2;
			}
			opt.modem_listen = argv[++k];
		} else if (strcmp(argv[k], "--serial") == 0 && k + 1 < argc) {
			char why[200];
			if (!serial_spec_ok(argv[k + 1], why, sizeof why)) {
				fprintf(stderr, "--serial %s: %s\n", argv[k + 1], why);
				return 2;
			}
			opt.serial = argv[++k];
		} else if (strcmp(argv[k], "--modem-phonebook") == 0 && k + 1 < argc) {
			opt.modem_phonebook = argv[++k];
		} else if (strcmp(argv[k], "--no-gpu") == 0) {
			opt.no_gpu = true;
		} else if (strcmp(argv[k], "--seconds") == 0 && k + 1 < argc) {
			opt.max_seconds = strtod(argv[++k], NULL);
		} else if (strcmp(argv[k], "--realtime") == 0) {
			opt.realtime = true;
		} else if (strcmp(argv[k], "--instruction-time") == 0) {
			instruction_time = true;
		} else if (strcmp(argv[k], "--nvram") == 0 && k + 1 < argc) {
			opt.nvram = argv[++k];
		} else if (strcmp(argv[k], "--dump-ram") == 0 && k + 1 < argc) {
			opt.dump_ram = argv[++k];
		} else if ((strcmp(argv[k], "--disk") == 0 || strcmp(argv[k], "--cdrom") == 0) && k + 1 < argc) {
			if (opt.disks >= NK_MAX_DISKS) {
				fprintf(stderr, "at most %d disks\n", NK_MAX_DISKS);
				return 2;
			}
			opt.cdrom[opt.disks] = strcmp(argv[k], "--cdrom") == 0;
			opt.disk[opt.disks++] = argv[++k];
		} else if (strcmp(argv[k], "--cdrom-drive") == 0) {
			if (opt.disks >= NK_MAX_DISKS) {
				fprintf(stderr, "at most %d disks\n", NK_MAX_DISKS);
				return 2;
			}
			opt.cdrom[opt.disks] = true;
			opt.disk[opt.disks++] = NULL;
		} else if (strcmp(argv[k], "--floppy") == 0 && k + 1 < argc) {
			if (opt.floppies >= NK_MAX_FLOPPIES) {
				fprintf(stderr, "at most %d floppy images\n", NK_MAX_FLOPPIES);
				return 2;
			}
			opt.floppy[opt.floppies++] = argv[++k];
		} else if (strcmp(argv[k], "--boot-floppy") == 0) {
			opt.boot_floppy = true;
		} else if (strcmp(argv[k], "--floppy-drive") == 0) {
			opt.floppy_drive = true;
		} else if (strcmp(argv[k], "--share") == 0 && k + 1 < argc && !share_dir) {
			share_dir = argv[++k];
		} else if (strcmp(argv[k], "--screenshot") == 0 && k + 1 < argc) {
			opt.screenshot = argv[++k];
		} else if (strcmp(argv[k], "--log-hostcalls") == 0) {
			opt.log_hostcalls = true;
		} else if (strcmp(argv[k], "--traps-after") == 0 && k + 1 < argc) {
			opt.trap_log_from = strtoull(argv[++k], NULL, 0);
		} else if (strcmp(argv[k], "--traps") == 0 && k + 1 < argc) {
			opt.trap_log = strtoul(argv[++k], NULL, 0);
		} else if (strcmp(argv[k], "--watch") == 0 && k + 1 < argc) {
			opt.watch = (uint32_t)strtoul(argv[++k], NULL, 16);
		} else if (strcmp(argv[k], "--trace-range") == 0 && k + 1 < argc) {
			char *end;
			opt.trace = true;
			opt.trace_lo = (uint32_t)strtoul(argv[++k], &end, 16);
			opt.trace_hi = *end == ':' ? (uint32_t)strtoul(end + 1, NULL, 16) : 0;
			if (opt.trace_hi <= opt.trace_lo) {
				fprintf(stderr, "--trace-range wants LO:HI (hex)\n");
				return 2;
			}
		} else if (strcmp(argv[k], "--trace-insn") == 0 && k + 1 < argc) {
			opt.trace_insn = (uint32_t)strtoul(argv[++k], NULL, 16);
		} else if (strcmp(argv[k], "--trace-reg") == 0 && k + 1 < argc) {
			const char *r = argv[++k];
			opt.trace_reg = (int)strtol(r[0] == 'r' ? r + 1 : r, NULL, 10) & 31;
		} else if (argv[k][0] != '-') {
			fprintf(stderr, "blue boot: \"%s\": a ROM file goes after --rom (without one, the startup "
				"disk's is used)\n", argv[k]);
			return 2;
		} else {
			return usage();
		}
	}

	/* a window, in real time, unless --headless (instruction time there, unless --realtime) */
	if (!headless)
		opt.window = opt.realtime = true;
	if (instruction_time)
		opt.realtime = false;
	if (opt.window && !max_given)
		opt.max_insns = UINT64_MAX;     /* run until the window is closed */
	int saved = saved_machine(&opt, &rom_path, &share_dir, ram_given, cpu_given, scale_given, save, machine);
	if (saved)
		return saved;
	if (argc < 1 && !opt.disks)             /* (nothing saved to start) */
		return usage();
	return start_machine(&opt, rom_path, share_dir, headless, false, argc, argv);
}

#define LAUNCHER_WIDTH 760u
#define LAUNCHER_HEIGHT 540u

struct launch {
	const char *settings;           /* --settings's */
	struct launcher launcher;
};

/*
 * The launcher's window, then (with Start) the machine, on this thread,
 * which is the window's machine thread already: the machine saved in the
 * settings file, as `boot` with no options would start it. -1 if there's no
 * window to show it in.
 */
static int launch_body(void *arg)
{
	struct launch *a = arg;
	if (!launcher_init(&a->launcher, a->settings, machinecfg_check, NULL)) {
		fprintf(stderr, "launcher: no memory\n");
		return -1;
	}
	if (launcher_skip(&a->launcher)) {
		printf("launcher: skipped ([launcher] skip): starting the Mac\n");
	} else {
		struct display *d = display_open("Blue", LAUNCHER_WIDTH, LAUNCHER_HEIGHT, false, DISPLAY_SCALE_OWN);
		if (!d) {
			fprintf(stderr, "launcher: no window (%s)\n", display_failure());
			launcher_free(&a->launcher);
			return -1;
		}
		if (!display_has_menu(d)) {
			fprintf(stderr, "launcher: it needs SDL 2.0.18 or later to draw with\n");
			display_close(d);
			launcher_free(&a->launcher);
			return -1;
		}
		enum launcher_result result = launcher_run(&a->launcher, d, LAUNCHER_WIDTH, LAUNCHER_HEIGHT);
		display_close(d);
		if (result == LAUNCHER_QUIT) {
			launcher_free(&a->launcher);
			return 0;
		}
	}
	struct nk_boot_options opt = {
		.ram_size = 128u << 20,
		.max_insns = UINT64_MAX,
		.trace_reg = -1,
		.window = true,
		.realtime = true,
		.settings = a->settings,
		.saved_machine = true,          /* (what's chosen in Settings is kept as it's chosen in the launcher) */
	};
	const char *rom_path = NULL, *share_dir = NULL;
	machinecfg_apply(&a->launcher.file->machine, &opt, &rom_path, &share_dir);
	int rc = start_machine(&opt, rom_path, share_dir, false, true, 0, NULL);
	if (rc == NK_APPLY)
		rc = run_applied(&opt, 0, NULL);
	launcher_free(&a->launcher);
	return rc;
}

static int cmd_launch(int argc, char **argv)
{
	static struct launch launch;
	for (int k = 0; k < argc; k++) {
		if (strcmp(argv[k], "--settings") == 0 && k + 1 < argc)
			launch.settings = argv[++k];
		else
			return usage();
	}
	return display_main(launch_body, &launch);
}

static int cmd_tools(int argc, char **argv)
{
	if (argc != 2 || strcmp(argv[0], "create") != 0)
		return usage();
	return tools_create(argv[1]) ? 1 : 0;
}

static void print_msf(uint32_t lba, bool length)
{
	uint8_t m, s, f;
	cd_msf(length ? lba - CD_MSF_OFFSET : lba, &m, &s, &f);
	printf("%02u:%02u:%02u", m, s, f);
}

/* A CD image's table of contents, as the CD-ROM drive gives it */
static int cmd_toc(const char *path)
{
	char why[400];
	struct cdimage *c = cdimage_open(path, why, sizeof why);
	if (!c) {
		fprintf(stderr, "%s: %s\n", path, why);
		return 1;
	}
	printf("%s: %s, %u track%s, %u session%s, lead-out at ", path, c->kind, c->tracks, c->tracks == 1 ? "" : "s",
	       c->sessions, c->sessions == 1 ? "" : "s");
	print_msf(c->leadout, false);
	printf(" (LBA %u)\n", c->leadout);
	for (unsigned k = 0; k < c->tracks; k++) {
		const struct cd_track *t = &c->track[k];
		printf("  %2u  %-6s  ", t->number, t->mode ? (t->mode == 1 ? "mode 1" : "mode 2") : "audio");
		print_msf(t->start, false);
		printf("  LBA %6u  ", t->start);
		print_msf(t->end - t->start, true);
		if (t->start > t->pregap) {
			printf("  (pregap ");
			print_msf(t->start - t->pregap, true);
			printf(")");
		}
		if (c->sessions > 1)
			printf("  session %u", t->session);
		printf("%s\n", (int)k == c->data ? "  (Mac OS sees its data)" : "");
	}
	cdimage_close(c);
	return 0;
}

/* A size as given: bytes, or with K, M or G; 0 if it isn't one */
static uint64_t size_arg(const char *arg)
{
	char *end;
	unsigned long long size = strtoull(arg, &end, 0);
	unsigned shift = 0;
	switch (*end) {
	case 'k': case 'K': shift = 10; end++; break;
	case 'm': case 'M': shift = 20; end++; break;
	case 'g': case 'G': shift = 30; end++; break;
	}
	if (*end || end == arg || size > (DISK_MAX_SIZE << 1) >> shift)
		return 0;
	return (uint64_t)size << shift;
}

static int cmd_disk(int argc, char **argv)
{
	if (argc == 2 && strcmp(argv[0], "toc") == 0)
		return cmd_toc(argv[1]);
	if (argc == 3 && strcmp(argv[0], "resize") == 0) {
		uint64_t size = size_arg(argv[2]);
		char why[400];
		if (!size || size > DISK_MAX_SIZE) {
			fprintf(stderr, "disk size must be at most 128G\n");
			return 2;
		}
		if (disk_grow(argv[1], size, false, why, sizeof why)) {
			fprintf(stderr, "%s: can't be made bigger: %s\n", argv[1], why);
			return 1;
		}
		return 0;
	}
	bool extended = argc > 1 && strcmp(argv[1], "--hfs+") == 0;
	if (extended) {
		argv[1] = argv[0];
		argc--;
		argv++;
	}
	if (argc < 3 || argc > 4 || strcmp(argv[0], "create") != 0)
		return usage();
	uint64_t size = size_arg(argv[2]);
	bool floppy = !extended && floppy_raw_size(size) && size <= 1440u << 10;
	if (size > DISK_MAX_SIZE || (size < (extended ? DISK_MIN_HFSPLUS : 1u << 20) && !floppy)) {
		fprintf(stderr, extended ? "an HFS+ disk's size must be 20M to 128G\n" :
					   "disk size must be 1M to 128G, or a floppy's (400K, 720K, 800K, 1440K)\n");
		return 2;
	}
	return disk_create(argv[1], size, argc > 3 ? argv[3] : floppy ? "Untitled" : "Macintosh HD", extended) ? 1 : 0;
}

/* blue usb: the host's USB devices, as --usb names them */
static int usb_devices(void)
{
	char err[300];
	struct usbhost *h = usbhost_start(err, sizeof err);
	if (!h) {
		fprintf(stderr, "%s\n", err);
		return 1;
	}
	struct usbhost_info info[64];
	unsigned n = usbhost_list(h, info, 64);
	if (!n)
		printf("no USB devices (hubs aren't listed)\n");
	for (unsigned k = 0; k < n && k < 64; k++) {
		static const char *const speeds[] = { "low speed", "full speed", "high speed: Mac OS has it at full speed",
						      "super speed: Mac OS has it at full speed" };
		bool password = info[k].held && geteuid() != 0;
		printf("%04x:%04x  %-9s %s (%s%s)\n", info[k].vendor, info[k].product, info[k].id,
		       info[k].name[0] ? info[k].name : "(no name)", speeds[info[k].speed < 4 ? info[k].speed : 3],
		       password ? "; macOS's driver has it: Blue asks for your password" : "");
	}
	usbhost_stop(h);
	return 0;
}

static int version(void)
{
	printf(BLUE_ABOUT "\n");
	for (int k = 0; k < HOSTLIBS; k++) {
		char about[1200];
		hostlib_about((enum hostlib)k, about, sizeof about);
		printf("%s\n", about);
	}
	char gs[1200];
	printer_converter_about(gs, sizeof gs);
	printf("%s\n", gs);
	return 0;
}

/* A PostScript file made into a PDF, with the Ghostscript the printer uses (for trying it, and for CI) */
static int cmd_ps2pdf(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: blue ps2pdf <in.ps> <out.pdf>\n");
		return 2;
	}
	char gs[1024], err[400];
	if (!printer_find_converter(gs, sizeof gs)) {
		fprintf(stderr, "ps2pdf: no Ghostscript found (Blue.app and the AppImages carry one; BLUE_GHOSTSCRIPT names another)\n");
		return 1;
	}
	if (!printer_convert_file(gs, argv[0], argv[1], err, sizeof err)) {
		fprintf(stderr, "ps2pdf: %s\n", err);
		return 1;
	}
	printf("%s: made with %s\n", argv[1], gs);
	return 0;
}

/* Opened from the desktop (Finder, Tracker or the AppImage) */
static bool from_desktop(void)
{
	if (isatty(STDIN_FILENO) || isatty(STDOUT_FILENO) || isatty(STDERR_FILENO))
		return false;
#ifdef __APPLE__
	return getppid() == 1;          /* (launchd starts what the Finder opens) */
#elif defined(__HAIKU__)
	return true;                    /* Tracker and Deskbar launch without a terminal */
#else
	return getenv("APPIMAGE") != NULL;
#endif
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);       /* progress shows up even when redirected */
	env_renamed("blue");
#ifdef __HAIKU__
	/* Without TERM, SDL2 changes the working directory to the executable's
	 * directory during startup, breaking relative disk and settings paths. */
	setenv("TERM", "dumb", 0);
#endif
#ifdef __APPLE__
	if (argc == 2 && strncmp(argv[1], "-psn_", 5) == 0)    /* (the Finder's, from older macOS) */
		argc = 1;
#endif
	if (argc < 2) {
		if (from_desktop()) {
			int rc = cmd_launch(0, NULL);
			if (rc >= 0)
				return rc;
		}
		return usage();
	}
	if (strcmp(argv[1], "--version") == 0)
		return version();
	if (strcmp(argv[1], "rom") == 0 && argc >= 3)
		return cmd_rom(argc - 2, argv + 2);
	if (strcmp(argv[1], "disk") == 0)
		return cmd_disk(argc - 2, argv + 2);
	if (strcmp(argv[1], "tools") == 0)
		return cmd_tools(argc - 2, argv + 2);
	if (strcmp(argv[1], "usb") == 0)
		return usb_devices();
	if (strcmp(argv[1], "ps2pdf") == 0)
		return cmd_ps2pdf(argc - 2, argv + 2);
	if (strcmp(argv[1], "launch") == 0)
		return cmd_launch(argc - 2, argv + 2);
	if (strcmp(argv[1], "boot") == 0)
		return cmd_boot(argc - 2, argv + 2);
	if (strcmp(argv[1], "run-raw") == 0)
		return cmd_run_raw(argc - 2, argv + 2);
	return usage();
}
