#include "machinecfg.h"

#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>

#include "hfsread.h"
#include "keyboard.h"
#include "oldworld.h"
#include "rom.h"
#include "rtas.h"
#include "serial.h"
#include "startup.h"

_Static_assert(SETTINGS_DRIVES == NK_MAX_DISKS, "the settings' drives are the options'");
_Static_assert(SETTINGS_FLOPPIES == NK_MAX_FLOPPIES, "the settings' floppies are the options'");
_Static_assert(SETTINGS_FORWARDS == NET_MAX_FORWARDS, "the settings' forwarded ports are the network's");
_Static_assert(SETTINGS_USBS == NK_MAX_USB, "the settings' USB devices are the options'");
_Static_assert(SETTINGS_SERIAL == SERIAL_PATH, "the settings' serial device is the serial port's");

/* `from` into `to`; false if it doesn't fit (a NULL or empty one is none) */
static bool copy_path(char *to, const char *from)
{
	if (!from || !from[0])
		return true;
	size_t len = strlen(from);
	if (len >= SETTINGS_PATH)
		return false;
	memcpy(to, from, len + 1);
	return true;
}

bool machinecfg_forward_net(const struct settings_forward *f, struct net_forward *out)
{
	struct in_addr a;
	if (inet_pton(AF_INET, f->address, &a) != 1)
		return false;
	*out = (struct net_forward){ .udp = f->udp, .address = ntohl(a.s_addr), .host_port = f->host_port,
				     .guest_port = f->guest_port };
	return true;
}

void machinecfg_forward_settings(const struct net_forward *f, struct settings_forward *out)
{
	struct in_addr a = { htonl(f->address) };
	memset(out, 0, sizeof *out);
	out->udp = f->udp;
	inet_ntop(AF_INET, &a, out->address, sizeof out->address);
	out->host_port = f->host_port;
	out->guest_port = f->guest_port;
}

bool machinecfg_from_options(struct settings_machine *m, const struct nk_boot_options *opt, const char *rom,
			     const char *share, bool ram, bool scale)
{
	settings_machine_init(m);
	bool ok = copy_path(m->rom, rom) && copy_path(m->nvram, opt->nvram) && copy_path(m->share, share) &&
		  copy_path(m->phonebook, opt->modem_phonebook) && copy_path(m->enabler, opt->enabler);
	if (ram)
		m->ram_mb = opt->ram_size >> 20;
	if (opt->g4)
		m->g4 = 1;
	if (opt->no_fast_start)
		m->fast_start = 0;
	if (opt->no_idle)
		m->idle_sleep = 0;
	if (opt->interp)
		m->jit = 0;
	if (opt->no_fast_memory)
		m->fast_memory = 0;
	if (opt->no_loop_optimisation)
		m->loop_optimisation = 0;
	if (scale)
		m->scale = (int8_t)opt->scale;
	if (opt->no_gpu)
		m->gpu = 0;
	if (opt->old_world)
		m->old_world = 1;
	if (opt->no_net)
		m->net = 0;
	if (opt->no_modem)
		m->modem = 0;
	if (opt->no_sound)
		m->sound = 0;
	if (opt->no_status_bar)
		m->status_bar = 0;
	if (opt->integer_scale)
		m->integer_scale = 1;
	if (opt->seamless)
		m->seamless = 1;
	m->throttle_mhz = opt->throttle_mhz;
	m->keyboard = opt->keyboard;
	if (opt->swap_option_command)
		m->swap_option_command = 1;
	for (unsigned k = 0; k < opt->disks && k < SETTINGS_DRIVES; k++) {
		struct settings_drive *d = &m->drive[m->drives++];
		d->cdrom = opt->cdrom[k];
		ok = ok && copy_path(d->path, opt->disk[k]);
	}
	m->boot_floppy = opt->boot_floppy;
	for (unsigned k = 0; k < opt->floppies && k < SETTINGS_FLOPPIES; k++)
		ok = ok && copy_path(m->floppy[m->floppies++], opt->floppy[k]);
	if (opt->modem_listen) {
		if (settings_listen_ok(opt->modem_listen, NULL, 0))
			snprintf(m->modem_listen, sizeof m->modem_listen, "%s", opt->modem_listen);
		else
			ok = false;
	}
	if (opt->serial) {
		if (serial_spec_ok(opt->serial, NULL, 0))
			snprintf(m->serial, sizeof m->serial, "%s", opt->serial);
		else
			ok = false;
	}
	for (unsigned k = 0; k < opt->usbs && k < SETTINGS_USBS; k++)
		ok = settings_usb_add(m, opt->usb[k], "", NULL, 0) && ok;
	for (unsigned k = 0; k < opt->forwards && k < SETTINGS_FORWARDS; k++) {
		struct settings_forward f;
		machinecfg_forward_settings(&opt->forward[k], &f);
		ok = settings_forward_add(m, &f, NULL, 0) && ok;
	}
	return ok;
}

void machinecfg_apply(const struct settings_machine *m, struct nk_boot_options *opt, const char **rom,
		      const char **share)
{
	if (m->ram_mb)
		opt->ram_size = (uint32_t)m->ram_mb << 20;
	if (m->g4 >= 0)
		opt->g4 = m->g4 == 1;
	opt->no_fast_start |= m->fast_start == 0;
	opt->no_idle |= m->idle_sleep == 0;
	opt->interp |= m->jit == 0;
	opt->no_fast_memory |= m->fast_memory == 0;
	opt->no_loop_optimisation |= m->loop_optimisation == 0;
	if (m->rom[0])
		*rom = m->rom;
	if (m->enabler[0])
		opt->enabler = m->enabler;
	if (m->old_world >= 0)
		opt->old_world = m->old_world == 1;
	if (m->nvram[0])
		opt->nvram = m->nvram;
	if (m->share[0])
		*share = m->share;
	if (m->phonebook[0])
		opt->modem_phonebook = m->phonebook;
	if (m->scale >= 0)
		opt->scale = (unsigned)m->scale;
	opt->no_gpu = m->gpu == 0 ? true : opt->no_gpu;
	opt->no_net = m->net == 0 ? true : opt->no_net;
	opt->no_modem = m->modem == 0 ? true : opt->no_modem;
	opt->no_sound = m->sound == 0 ? true : opt->no_sound;
	opt->no_status_bar = m->status_bar == 0 ? true : opt->no_status_bar;
	opt->integer_scale = m->integer_scale == 1 ? true : opt->integer_scale;
	opt->seamless = m->seamless == 1 ? true : opt->seamless;
	opt->throttle_mhz = m->throttle_mhz;
	opt->keyboard = m->keyboard;
	if (m->swap_option_command >= 0)
		opt->swap_option_command = m->swap_option_command == 1;
	if (m->drives) {
		opt->disks = m->drives;
		for (unsigned k = 0; k < m->drives; k++) {
			opt->cdrom[k] = m->drive[k].cdrom;
			opt->disk[k] = m->drive[k].path[0] ? m->drive[k].path : NULL;
		}
	}
	opt->boot_floppy = m->boot_floppy;
	if (m->floppies) {
		opt->floppies = m->floppies;
		for (unsigned k = 0; k < m->floppies; k++)
			opt->floppy[k] = m->floppy[k];
	}
	if (m->modem_listen[0])
		opt->modem_listen = m->modem_listen;
	if (m->serial[0])
		opt->serial = m->serial;
	if (m->usbs) {
		opt->usbs = m->usbs;
		for (unsigned k = 0; k < m->usbs; k++)
			opt->usb[k] = m->usb[k].spec;
	}
	if (m->forwards) {
		opt->forwards = 0;
		for (unsigned k = 0; k < m->forwards; k++)
			if (machinecfg_forward_net(&m->forward[k], &opt->forward[opt->forwards]))
				opt->forwards++;
	}
}

void machinecfg_reset(struct nk_boot_options *opt)
{
	opt->ram_size = (uint32_t)MACHINECFG_DEFAULT_RAM_MB << 20;
	opt->g4 = false;
	opt->no_fast_start = opt->no_fast_memory = opt->no_loop_optimisation = false;
	opt->no_idle = opt->interp = false;
	memset(opt->disk, 0, sizeof opt->disk);
	memset(opt->cdrom, 0, sizeof opt->cdrom);
	opt->disks = 0;
	memset(opt->floppy, 0, sizeof opt->floppy);
	opt->floppies = 0;
	opt->boot_floppy = false;
	opt->floppy_drive = false;
	opt->share = NULL;
	opt->rom_file = NULL;
	opt->enabler = NULL;
	opt->old_world = false;
	opt->rom_from_disk = opt->rom_chosen = opt->rom_cd = false;     /* (a start looks for them again: see main.c's start_machine()) */
	opt->rom_disk = opt->rom_part = 0;
	opt->auto_cdrom = false;
	opt->nvram = NULL;
	opt->modem_phonebook = NULL;
	opt->modem_listen = NULL;
	opt->serial = NULL;
	memset(opt->usb, 0, sizeof opt->usb);
	opt->usbs = 0;
	opt->forwards = 0;
	opt->scale = 0;
	opt->integer_scale = false;
	opt->seamless = false;
	opt->throttle_mhz = 0;
	opt->keyboard = 0;
	opt->swap_option_command = false;
	opt->no_gpu = opt->no_net = opt->no_modem = opt->no_sound = opt->no_status_bar = false;
}

bool machinecfg_check(const struct settings_machine *m, char *what, size_t size, unsigned *early_version, void *arg)
{
	(void)arg;
	*early_version = 0;
	static struct nk_boot_options opt;
	static uint8_t nvram[RTAS_NVRAM_SIZE];
	const char *rom_path = NULL, *share = NULL;
	struct rom rom;
	struct startup start;
	char err[256], note[HFSREAD_PATH_MAX + 512], name[HFSREAD_NAME_MAX];
	unsigned drive;
	memset(&opt, 0, sizeof opt);
	machinecfg_apply(m, &opt, &rom_path, &share);
	if (share && opt.disks >= NK_MAX_DISKS) {
		snprintf(what, size, "The shared folder needs a free drive. Remove a disk or CD-ROM drive first.");
		return false;
	}
	if (!oldworld_floppy(&opt, share != NULL, what, size))
		return false;
	if (opt.old_world) {
		struct oldworld_startup early;
		/* Keep the disk's version for the picker even when the selected
		 * ROM or enabler prevents startup. This check never prepares a disk. */
		opt.rom_file = rom_path;
		int rc = oldworld_start(&opt, &early, NULL, NULL, what, size);
		*early_version = early.version;
		if (rc != 1)
			return false;
		if (oldworld_rom(rom_path, &rom, what, size))
			return false;
		rom_free(&rom);
		return true;
	}
	if (rom_path) {
		if (oldworld_required(&opt, NULL, what, size))
			return false;
		if (rom_load(rom_path, &rom, err, sizeof err)) {
			snprintf(what, size, "The ROM file can't be used: %s", err);
			return false;
		}
		rom_free(&rom);
		snprintf(what, size, "Starts up from the ROM file %s.", rom_path);
		return true;
	}
	FILE *f = opt.nvram ? fopen(opt.nvram, "rb") : NULL;
	bool have_nvram = f && fread(nvram, 1, sizeof nvram, f) == sizeof nvram;
	if (f)
		fclose(f);
	int found = startup_rom(opt.disk, opt.disks, have_nvram ? nvram : NULL, sizeof nvram, &rom, &start, note,
				sizeof note);
	if (oldworld_required(&opt, start.chosen ? &start : NULL, what, size)) {
		if (!found)
			rom_free(&rom);
		return false;
	}
	if (found < 0) {
		snprintf(what, size, "A disk or CD couldn't be read (the terminal says which).");
		return false;
	}
	if (found > 0) {
		if (startup_pippin(opt.disk, opt.disks, &drive, name, sizeof name))
			snprintf(what, size, "\"%.100s\" is a Pippin disc, which runs inside Mac OS: add a Mac OS disk or "
				 "CD as well.", name);
		else
			snprintf(what, size, "None of the disks or CDs has a System Folder with a Mac OS ROM file: add "
				 "a Mac OS CD (8.5 to 9.2.2), or a disk Mac OS is installed on.");
		return false;
	}
	/* (`from` is "Volume:System Folder:Mac OS ROM" from the image: the file's name, then the drive and ROM's version) */
	char file[200] = "", version[96], number[64];
	const char *quote = start.from[0] == '"' ? strchr(start.from + 1, '"') : NULL;
	if (quote)
		snprintf(file, sizeof file, "%.*s", (int)(quote - start.from - 1), start.from + 1);
	if (rom_file_version(&rom, number, sizeof number))
		snprintf(version, sizeof version, "Mac OS ROM %s", number);
	else
		snprintf(version, sizeof version, "Toolbox release 0x%04X", rom_release(&rom));
	rom_free(&rom);
	snprintf(what, size, "Starts up from \"%s\", on drive %u (%s).", file[0] ? file : "the startup disk",
		 start.drive + 1, version);
	return true;
}

/* A switch as it is run: one not given (-1) is on */
static bool is_on(int8_t v)
{
	return v != 0;
}

bool machinecfg_restart_needed(const struct settings_machine *r, const struct settings_machine *w)
{
	if ((r->g4 == 1) != (w->g4 == 1))
		return true;
	if (is_on(r->jit) != is_on(w->jit) || is_on(r->idle_sleep) != is_on(w->idle_sleep) ||
	    is_on(r->fast_start) != is_on(w->fast_start) || is_on(r->fast_memory) != is_on(w->fast_memory) ||
	    is_on(r->loop_optimisation) != is_on(w->loop_optimisation))
		return true;
	if (keyboard_index(r->keyboard) != keyboard_index(w->keyboard))
		return true;
	if (r->throttle_mhz != w->throttle_mhz)
		return true;
	if ((r->old_world == 1) != (w->old_world == 1) || (w->old_world == 1 && strcmp(r->enabler, w->enabler)))
		return true;
	if ((r->ram_mb ? r->ram_mb : MACHINECFG_DEFAULT_RAM_MB) != (w->ram_mb ? w->ram_mb : MACHINECFG_DEFAULT_RAM_MB))
		return true;
	if (strcmp(r->rom, w->rom) || strcmp(r->nvram, w->nvram) || strcmp(r->share, w->share) ||
	    strcmp(r->phonebook, w->phonebook) || strcmp(r->modem_listen, w->modem_listen) || strcmp(r->serial, w->serial))
		return true;
	if (is_on(r->gpu) != is_on(w->gpu) || is_on(r->net) != is_on(w->net) || is_on(r->modem) != is_on(w->modem) ||
	    is_on(r->sound) != is_on(w->sound))
		return true;
	if (r->drives != w->drives || r->floppies != w->floppies || r->boot_floppy != w->boot_floppy)
		return true;
	for (unsigned k = 0; k < r->drives; k++)
		if (r->drive[k].cdrom != w->drive[k].cdrom || strcmp(r->drive[k].path, w->drive[k].path))
			return true;
	for (unsigned k = 0; k < r->floppies; k++)
		if (strcmp(r->floppy[k], w->floppy[k]))
			return true;
	return false;
}
