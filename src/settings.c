#include "settings.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "serial.h"
#include "keyboard.h"
#include "throttle.h"

#define FILE_NAME "settings.ini"
#define SECTION "controller"

bool settings_default_path(char *out, size_t size)
{
	const char *home = getenv("HOME");
#ifdef __APPLE__
	if (!home || home[0] != '/')
		return false;
	return (size_t)snprintf(out, size, "%s/Library/Application Support/Blue/" FILE_NAME, home) < size;
#elif defined(__HAIKU__)
	if (!home || home[0] != '/')
		return false;
	return (size_t)snprintf(out, size, "%s/config/settings/Blue/" FILE_NAME, home) < size;
#else
	const char *config = getenv("XDG_CONFIG_HOME");
	if (config && config[0] == '/')
		return (size_t)snprintf(out, size, "%s/blue/" FILE_NAME, config) < size;
	if (!home || home[0] != '/')
		return false;
	return (size_t)snprintf(out, size, "%s/.config/blue/" FILE_NAME, home) < size;
#endif
}

void settings_machine_init(struct settings_machine *m)
{
	memset(m, 0, sizeof *m);
	m->g4 = m->gpu = m->net = m->modem = m->sound = m->status_bar = m->integer_scale = m->seamless =
		m->old_world = m->swap_option_command = m->scale = -1;
	m->fast_start = m->idle_sleep = m->jit = m->fast_memory = m->loop_optimisation = -1;
}

void settings_init(struct settings *s)
{
	memset(s, 0, sizeof *s);
	s->all = pad_default_map;
	settings_machine_init(&s->machine);
}

void settings_run_path(const char *option, bool window, bool realtime, bool scripted, char *out, size_t size)
{
	out[0] = '\0';
	if (option && strcmp(option, "none"))
		snprintf(out, size, "%s", option);
	else if (!option && window && realtime && !scripted && !settings_default_path(out, size))
		out[0] = '\0';
}

bool settings_machine_given(const struct settings_machine *m)
{
	return m->ram_mb || m->rom[0] || m->enabler[0] || m->nvram[0] || m->share[0] || m->phonebook[0] || m->gpu >= 0 || m->net >= 0 ||
	       m->modem >= 0 || m->sound >= 0 || m->status_bar >= 0 || m->integer_scale >= 0 || m->seamless >= 0 ||
	       m->g4 >= 0 || m->old_world >= 0 || m->swap_option_command >= 0 || m->keyboard || m->throttle_mhz || m->boot_floppy ||
	       m->fast_start >= 0 || m->idle_sleep >= 0 || m->jit >= 0 || m->fast_memory >= 0 || m->loop_optimisation >= 0 ||
	       m->scale >= 0 || m->drives || m->floppies || m->forwards || m->modem_listen[0] || m->usbs || m->serial[0];
}

void settings_machine_overlay(struct settings_machine *base, const struct settings_machine *over)
{
	if (over->ram_mb)
		base->ram_mb = over->ram_mb;
	if (over->throttle_mhz)
		base->throttle_mhz = over->throttle_mhz;
	if (over->keyboard)
		base->keyboard = over->keyboard;
#define TAKE_PATH(f) do { if (over->f[0]) memcpy(base->f, over->f, sizeof base->f); } while (0)
#define TAKE_SWITCH(f) do { if (over->f >= 0) base->f = over->f; } while (0)
	TAKE_PATH(rom);
	TAKE_PATH(enabler);
	TAKE_PATH(nvram);
	TAKE_PATH(share);
	TAKE_PATH(phonebook);
	TAKE_PATH(modem_listen);
	TAKE_PATH(serial);
	TAKE_SWITCH(gpu);
	TAKE_SWITCH(g4);
	TAKE_SWITCH(old_world);
	TAKE_SWITCH(swap_option_command);
	TAKE_SWITCH(fast_start);
	TAKE_SWITCH(idle_sleep);
	TAKE_SWITCH(jit);
	TAKE_SWITCH(fast_memory);
	TAKE_SWITCH(loop_optimisation);
	TAKE_SWITCH(net);
	TAKE_SWITCH(modem);
	TAKE_SWITCH(sound);
	TAKE_SWITCH(status_bar);
	TAKE_SWITCH(integer_scale);
	TAKE_SWITCH(seamless);
	TAKE_SWITCH(scale);
#undef TAKE_PATH
#undef TAKE_SWITCH
	if (over->drives) {
		base->drives = over->drives;
		memcpy(base->drive, over->drive, sizeof base->drive);
	}
	if (over->floppies || over->boot_floppy)
		base->boot_floppy = over->boot_floppy;
	if (over->floppies) {
		base->floppies = over->floppies;
		memcpy(base->floppy, over->floppy, sizeof base->floppy);
	}
	if (over->forwards) {
		base->forwards = over->forwards;
		memcpy(base->forward, over->forward, sizeof base->forward);
	}
	if (over->usbs) {
		base->usbs = over->usbs;
		memcpy(base->usb, over->usb, sizeof base->usb);
	}
}

/* A relative path made from the folder Blue is in ("" stays): false if it doesn't fit */
static bool make_absolute(char *path)
{
	char cwd[SETTINGS_PATH], whole[SETTINGS_PATH];
	if (!path[0] || path[0] == '/')
		return true;
	if (!getcwd(cwd, sizeof cwd))
		return false;
	const char *rel = path;
	while (rel[0] == '.' && rel[1] == '/')
		rel += 2;
	if (snprintf(whole, sizeof whole, "%s%s%s", cwd, strcmp(cwd, "/") ? "/" : "", rel) >= (int)sizeof whole)
		return false;
	memcpy(path, whole, strlen(whole) + 1);
	return true;
}

bool settings_machine_absolute(struct settings_machine *m)
{
	bool ok = make_absolute(m->rom) && make_absolute(m->enabler) && make_absolute(m->nvram) &&
		  make_absolute(m->share) && make_absolute(m->phonebook);
	for (unsigned k = 0; k < m->drives; k++)
		ok = ok && make_absolute(m->drive[k].path);
	for (unsigned k = 0; k < m->floppies; k++)
		ok = ok && make_absolute(m->floppy[k]);
	return ok;
}

static char *trim(char *p)
{
	while (*p == ' ' || *p == '\t')
		p++;
	size_t n = strlen(p);
	while (n && (p[n - 1] == ' ' || p[n - 1] == '\t' || p[n - 1] == '\r' || p[n - 1] == '\n'))
		p[--n] = '\0';
	return p;
}

/* A pad type's entry, by its ID (made if `make`; NULL if there's no room) */
static struct settings_pad *pad_entry(struct settings *s, const char *id, bool make)
{
	for (unsigned k = 0; k < s->pads; k++)
		if (!strcasecmp(s->pad[k].id, id))
			return &s->pad[k];
	if (!make || s->pads == SETTINGS_PADS || !id[0] || strlen(id) >= SETTINGS_ID)
		return NULL;
	struct settings_pad *p = &s->pad[s->pads++];
	memset(p, 0, sizeof *p);
	snprintf(p->id, sizeof p->id, "%s", id);
	p->map = pad_default_map;
	return p;
}

static void warn_once(char *warn, size_t size, unsigned line, const char *why)
{
	if (warn && size && !warn[0])
		snprintf(warn, size, "line %u: %s", line, why);
}

/* A line of a controller section: "name = value" */
static void pad_line(struct pad_map *map, char *pad_name, char *line, unsigned n, char *warn, size_t warn_size)
{
	char *eq = strchr(line, '=');
	if (!eq) {
		warn_once(warn, warn_size, n, "not \"name = value\"");
		return;
	}
	*eq = '\0';
	char *name = trim(line), *value = trim(eq + 1);
	for (char *c = name; *c; c++)
		*c = (char)tolower((unsigned char)*c);
	if (!strcmp(name, "name")) {
		if (pad_name)
			snprintf(pad_name, PAD_NAME, "%s", value);
		return;
	}
	if (!strcmp(name, "leftstickmode") || !strcmp(name, "rightstickmode")) {
		unsigned stick = name[0] == 'r';
		if (!strcasecmp(value, "keys"))
			map->stick[stick] = PAD_STICK_KEYS;
		else if (!strcasecmp(value, "mouse"))
			map->stick[stick] = PAD_STICK_MOUSE;
		else
			warn_once(warn, warn_size, n, "a stick is Keys or Mouse");
		return;
	}
	int c = pad_control_named(name);
	struct pad_switch a;
	if (c < 0)
		warn_once(warn, warn_size, n, "not a controller's button, stick or trigger");
	else if (!pad_action_parse(value, &a))
		warn_once(warn, warn_size, n, "not a key, a click or Nothing");
	else
		map->control[c] = a;
}

/* Keeps a line of a section Blue doesn't know, as it was */
static void keep(struct settings *s, size_t *kept, const char *raw, unsigned n, char *warn, size_t warn_size)
{
	size_t len = strlen(raw);
	while (len && (raw[len - 1] == '\r' || raw[len - 1] == '\n'))
		len--;
	if (*kept + len + 2 > sizeof s->other) {
		warn_once(warn, warn_size, n, "too much Blue doesn't know");
		return;
	}
	memcpy(s->other + *kept, raw, len);
	*kept += len;
	s->other[(*kept)++] = '\n';
	s->other[*kept] = '\0';
}

enum section { SEC_NONE, SEC_SOUND, SEC_MACHINE, SEC_DRIVES, SEC_DISPLAY, SEC_NETWORK, SEC_RECENT, SEC_USB, SEC_SERIAL,
		SEC_MOUSE, SEC_LAUNCHER };

static const struct {
	const char *name;
	enum section section;
} sections[] = {
	{ "sound", SEC_SOUND }, { "machine", SEC_MACHINE }, { "drives", SEC_DRIVES }, { "display", SEC_DISPLAY },
	{ "network", SEC_NETWORK }, { "recent", SEC_RECENT }, { "usb", SEC_USB }, { "serial", SEC_SERIAL },
	{ "mouse", SEC_MOUSE }, { "launcher", SEC_LAUNCHER },
};

static const char *section_name(enum section sec)
{
	for (unsigned k = 0; k < sizeof sections / sizeof *sections; k++)
		if (sections[k].section == sec)
			return sections[k].name;
	return "";
}

/* A problem with a line of a section, in the warning's words */
static void warn_in(char *warn, size_t size, unsigned n, enum section sec, const char *name, const char *why)
{
	char text[160];
	snprintf(text, sizeof text, "[%s] %s: %s", section_name(sec), name, why);
	warn_once(warn, size, n, text);
}

/* "on" or "off" */
static bool parse_switch(const char *value, int8_t *out)
{
	if (strcasecmp(value, "on") && strcasecmp(value, "off"))
		return false;
	*out = !strcasecmp(value, "on");
	return true;
}

const char *settings_machine_label(const struct settings_machine *m)
{
	return m->name[0] ? m->name : "Mac";
}

bool settings_machine_name_ok(const char *name, char *why, size_t why_size)
{
	const char *problem = NULL;
	size_t n = strlen(name);
	if (!n || name[0] == ' ' || name[n - 1] == ' ')
		problem = n ? "A name can't start or end with a space." : "Give it a name.";
	else if (n >= SETTINGS_NAME)
		problem = "That name is too long.";
	else if (strchr(name, ']'))
		problem = "A name can't have a ] in it.";
	for (size_t k = 0; !problem && k < n; k++)
		if ((unsigned char)name[k] < 0x20 || name[k] == 0x7F)
			problem = "A name can't have control characters in it.";
	if (problem && why && why_size)
		snprintf(why, why_size, "%s", problem);
	return !problem;
}

unsigned settings_machine_count(const struct settings *s)
{
	return 1 + s->spares;
}

const struct settings_machine *settings_machine_nth(const struct settings *s, unsigned k)
{
	return k == 0 ? &s->machine : k <= s->spares ? &s->spare[k - 1] : NULL;
}

int settings_machine_find(const struct settings *s, const char *name)
{
	for (unsigned k = 0; k < settings_machine_count(s); k++)
		if (!strcasecmp(settings_machine_label(settings_machine_nth(s, k)), name))
			return (int)k;
	return -1;
}

bool settings_machine_choose(struct settings *s, unsigned k)
{
	if (k == 0 || k > s->spares)
		return k == 0;
	struct settings_machine *chosen = malloc(sizeof *chosen);
	if (!chosen)
		return false;
	if (!s->machine.name[0])                /* (a spare has a name: the one that was "Mac" keeps being called that, in the file too) */
		snprintf(s->machine.name, sizeof s->machine.name, "%s", settings_machine_label(&s->machine));
	*chosen = s->machine;
	s->machine = s->spare[k - 1];
	s->spare[k - 1] = *chosen;
	free(chosen);
	return true;
}

bool settings_machine_add(struct settings *s, const struct settings_machine *m, char *why, size_t why_size)
{
	const char *problem = NULL;
	char text[100];
	if (!settings_machine_name_ok(m->name, text, sizeof text))
		problem = text;
	else if (s->spares + 1 >= SETTINGS_MACHINES)
		problem = "There are as many machines as Blue keeps: delete one first.";
	else if (settings_machine_find(s, m->name) >= 0)
		problem = "There's a machine called that already.";
	if (problem && why && why_size)
		snprintf(why, why_size, "%s", problem);
	if (problem)
		return false;
	s->spare[s->spares++] = *m;
	return true;
}

bool settings_machine_remove(struct settings *s, unsigned k)
{
	if (k == 0 || k > s->spares)
		return false;
	for (unsigned j = k; j < s->spares; j++)
		s->spare[j - 1] = s->spare[j];
	s->spares--;
	memset(&s->spare[s->spares], 0, sizeof s->spare[0]);
	return true;
}

bool settings_machine_rename(struct settings *s, unsigned k, const char *name, char *why, size_t why_size)
{
	const char *problem = NULL;
	char text[100];
	struct settings_machine *m = k == 0 ? &s->machine : k <= s->spares ? &s->spare[k - 1] : NULL;
	if (!m)
		return false;
	int other = settings_machine_find(s, name);
	if (!settings_machine_name_ok(name, text, sizeof text))
		problem = text;
	else if (other >= 0 && (unsigned)other != k)
		problem = "There's a machine called that already.";
	if (problem && why && why_size)
		snprintf(why, why_size, "%s", problem);
	if (problem)
		return false;
	snprintf(m->name, sizeof m->name, "%s", name);
	return true;
}

/* ---- forwarded ports, USB devices and the modem's address ---------------------------- */

/* A port from 1 to 65535, all digits */
static bool parse_port(const char *text, uint16_t *out)
{
	char *end;
	if (!isdigit((unsigned char)text[0]))
		return false;
	unsigned long v = strtoul(text, &end, 10);
	if (*end || v < 1 || v > 65535)
		return false;
	*out = (uint16_t)v;
	return true;
}

bool settings_forward_parse(const char *text, struct settings_forward *out, char *why, size_t why_size)
{
	const char *problem = NULL;
	char copy[96], *word[6];
	unsigned words = 0;
	struct settings_forward f = { 0 };
	if (strlen(text) >= sizeof copy) {
		problem = "That's too long for a forwarded port.";
	} else {
		snprintf(copy, sizeof copy, "%s", text);
		for (char *p = copy; *p;) {                     /* (spaces and colons part words) */
			while (*p == ' ' || *p == ':' || *p == '\t')
				p++;
			if (!*p)
				break;
			if (words == 6) {
				words = 7;
				break;
			}
			word[words++] = p;
			while (*p && *p != ' ' && *p != ':' && *p != '\t')
				p++;
			if (*p)
				*p++ = '\0';
		}
	}
	if (!problem && (words < 3 || words > 4))
		problem = "Say tcp or udp, the port on your computer, and the Mac's: tcp 8080 80.";
	if (!problem && strcasecmp(word[0], "tcp") && strcasecmp(word[0], "udp"))
		problem = "A forwarded port is tcp or udp.";
	if (!problem) {
		f.udp = !strcasecmp(word[0], "udp");
		struct in_addr a;
		if (words == 4 && inet_pton(AF_INET, word[1], &a) != 1)
			problem = "The address is an IPv4 address (127.0.0.1 is this computer, 0.0.0.0 is all of them).";
		else if (words == 4)
			inet_ntop(AF_INET, &a, f.address, sizeof f.address);
		else
			snprintf(f.address, sizeof f.address, "127.0.0.1");
	}
	if (!problem && (!parse_port(word[words - 2], &f.host_port) || !parse_port(word[words - 1], &f.guest_port)))
		problem = "A port is a number from 1 to 65535.";
	if (problem) {
		if (why && why_size)
			snprintf(why, why_size, "%s", problem);
		return false;
	}
	*out = f;
	return true;
}

void settings_forward_format(const struct settings_forward *f, char *out, size_t size)
{
	if (!strcmp(f->address, "127.0.0.1"))
		snprintf(out, size, "%s %u %u", f->udp ? "udp" : "tcp", f->host_port, f->guest_port);
	else
		snprintf(out, size, "%s %s:%u %u", f->udp ? "udp" : "tcp", f->address, f->host_port, f->guest_port);
}

bool settings_forward_conflict(const struct settings_forward *a, const struct settings_forward *b)
{
	return a->udp == b->udp && a->host_port == b->host_port &&
	       (!strcmp(a->address, b->address) || !strcmp(a->address, "0.0.0.0") || !strcmp(b->address, "0.0.0.0"));
}

bool settings_forward_add(struct settings_machine *m, const struct settings_forward *f, char *why, size_t why_size)
{
	const char *problem = NULL;
	char text[100];
	if (m->forwards >= SETTINGS_FORWARDS) {
		problem = "There are as many forwarded ports as Blue keeps: take one away first.";
	} else {
		for (unsigned k = 0; k < m->forwards && !problem; k++)
			if (settings_forward_conflict(&m->forward[k], f)) {
				snprintf(text, sizeof text, "Port %u of your computer is forwarded already.", f->host_port);
				problem = text;
			}
	}
	if (problem) {
		if (why && why_size)
			snprintf(why, why_size, "%s", problem);
		return false;
	}
	m->forward[m->forwards++] = *f;
	return true;
}

bool settings_forward_remove(struct settings_machine *m, unsigned k)
{
	if (k >= m->forwards)
		return false;
	for (unsigned j = k + 1; j < m->forwards; j++)
		m->forward[j - 1] = m->forward[j];
	memset(&m->forward[--m->forwards], 0, sizeof m->forward[0]);
	return true;
}

bool settings_usb_spec(const char *spec, char *out, size_t size)
{
	unsigned vid, pid;
	char extra;
	size_t n = strlen(spec);
	if (!n || n >= SETTINGS_USB_SPEC)
		return false;
	if (strchr(spec, ':')) {                        /* VID:PID, in hex: kept as 046d:c077 */
		for (size_t k = 0; k < n; k++)
			if (!isxdigit((unsigned char)spec[k]) && spec[k] != ':')
				return false;
		if (sscanf(spec, "%4x:%4x%c", &vid, &pid, &extra) != 2)
			return false;
		snprintf(out, size, "%04x:%04x", vid, pid);
		return true;
	}
	/* BUS-PORT[.PORT...], as Linux names where a device is plugged in: 1-2.3 */
	bool digit = false, dash = false;
	for (size_t k = 0; k < n; k++) {
		if (isdigit((unsigned char)spec[k])) {
			digit = true;
		} else if ((spec[k] == '-' && !dash && digit) || (spec[k] == '.' && dash && digit)) {
			dash |= spec[k] == '-';
			digit = false;
		} else {
			return false;
		}
	}
	if (!dash || !digit)
		return false;
	snprintf(out, size, "%s", spec);
	return true;
}

int settings_usb_find(const struct settings_machine *m, const char *spec)
{
	for (unsigned k = 0; k < m->usbs; k++)
		if (!strcasecmp(m->usb[k].spec, spec))
			return (int)k;
	return -1;
}

bool settings_usb_add(struct settings_machine *m, const char *spec, const char *name, char *why, size_t why_size)
{
	char canonical[SETTINGS_USB_SPEC], text[SETTINGS_USB_NAME];
	const char *problem = NULL;
	if (!settings_usb_spec(spec, canonical, sizeof canonical))
		problem = "A USB device is VID:PID, in hex (as lsusb says), or where it's plugged in, as 1-2.3.";
	int at = problem ? -1 : settings_usb_find(m, canonical);
	if (!problem && at < 0 && m->usbs >= SETTINGS_USBS)
		problem = "The Mac has two USB ports: take a device away first.";
	if (problem) {
		if (why && why_size)
			snprintf(why, why_size, "%s", problem);
		return false;
	}
	size_t n = 0;                                   /* (a name without what a line can't hold) */
	for (const char *p = name ? name : ""; *p && n + 1 < sizeof text; p++)
		if ((unsigned char)*p >= 0x20 && *p != 0x7F)
			text[n++] = *p;
	while (n && text[n - 1] == ' ')
		n--;
	text[n] = '\0';
	if (at < 0) {
		at = (int)m->usbs++;
		memset(&m->usb[at], 0, sizeof m->usb[at]);
		snprintf(m->usb[at].spec, sizeof m->usb[at].spec, "%s", canonical);
	}
	if (text[0])                                    /* (one that's there keeps its name if none is given) */
		snprintf(m->usb[at].name, sizeof m->usb[at].name, "%s", text);
	return true;
}

bool settings_usb_remove(struct settings_machine *m, const char *spec)
{
	char canonical[SETTINGS_USB_SPEC];
	if (!settings_usb_spec(spec, canonical, sizeof canonical))
		return false;
	int at = settings_usb_find(m, canonical);
	if (at < 0)
		return false;
	for (unsigned j = (unsigned)at + 1; j < m->usbs; j++)
		m->usb[j - 1] = m->usb[j];
	memset(&m->usb[--m->usbs], 0, sizeof m->usb[0]);
	return true;
}

bool settings_listen_ok(const char *spec, char *why, size_t why_size)
{
	const char *problem = NULL;
	const char *colon = strrchr(spec, ':');
	const char *port = colon ? colon + 1 : spec;
	uint16_t p;
	if (strlen(spec) >= SETTINGS_LISTEN)
		problem = "That's too long.";
	else if (!parse_port(port, &p))
		problem = "That isn't a port (a number from 1 to 65535), or ADDRESS:PORT.";
	for (const char *c = spec; !problem && c < port; c++)
		if ((unsigned char)*c <= ' ' || *c == 0x7F)
			problem = "The address can't have spaces in it.";
	if (!problem && colon && colon == spec)
		problem = "Give the address before the colon, or only the port.";
	if (problem && why && why_size)
		snprintf(why, why_size, "%s", problem);
	return !problem;
}

static void section_line(struct settings *s, struct settings_machine *m, enum section sec, char *line, unsigned n,
			 char *warn, size_t warn_size);

/* A line of a machine's section of its own ("[machine NAME]"): any of the lines of the sections the chosen machine has */
static void named_line(struct settings *s, struct settings_machine *m, char *line, unsigned n, char *warn, size_t warn_size)
{
	static const struct {
		const char *key;
		enum section section;
	} keys[] = {
		{ "ram", SEC_MACHINE }, { "rom", SEC_MACHINE }, { "nvram", SEC_MACHINE }, { "gpu", SEC_MACHINE },
		{ "old-world", SEC_MACHINE }, { "enabler", SEC_MACHINE }, { "slow-68k", SEC_MACHINE },
		{ "68k-mhz", SEC_MACHINE }, { "cpu", SEC_MACHINE }, { "cpu-throttle", SEC_MACHINE },
		{ "fast-start", SEC_MACHINE }, { "fast-memory", SEC_MACHINE }, { "loop-optimisation", SEC_MACHINE },
		{ "idle-sleep", SEC_MACHINE }, { "jit", SEC_MACHINE },
		{ "keyboard", SEC_MACHINE }, { "swap-option-command", SEC_MACHINE },
		{ "boot-floppy", SEC_DRIVES },
		{ "disk", SEC_DRIVES }, { "cdrom", SEC_DRIVES }, { "floppy", SEC_DRIVES }, { "share", SEC_DRIVES },
		{ "scale", SEC_DISPLAY }, { "integer-scale", SEC_DISPLAY }, { "status-bar", SEC_DISPLAY },
		{ "seamless", SEC_DISPLAY },
		{ "net", SEC_NETWORK }, { "modem", SEC_NETWORK }, { "modem-phonebook", SEC_NETWORK }, { "sound", SEC_SOUND },
		{ "forward", SEC_NETWORK }, { "modem-listen", SEC_NETWORK }, { "device", SEC_USB }, { "serial-port", SEC_SERIAL },
	};
	char copy[SETTINGS_PATH + 128];
	snprintf(copy, sizeof copy, "%s", line);
	char *eq = strchr(copy, '=');
	if (!eq) {
		warn_once(warn, warn_size, n, "not \"name = value\"");
		return;
	}
	*eq = '\0';
	const char *key = trim(copy);
	for (unsigned k = 0; k < sizeof keys / sizeof *keys; k++)
		if (!strcasecmp(key, keys[k].key)) {
			section_line(s, m, keys[k].section, line, n, warn, warn_size);
			return;
		}
	warn_once(warn, warn_size, n, "not a setting of a machine");
}

/* A line "name = value" of [sound] or one of the machine's sections */
static void section_line(struct settings *s, struct settings_machine *m, enum section sec, char *line, unsigned n,
			 char *warn, size_t warn_size)
{
	char *eq = strchr(line, '=');
	if (!eq) {
		warn_once(warn, warn_size, n, "not \"name = value\"");
		return;
	}
	*eq = '\0';
	char *name = trim(line), *value = trim(eq + 1);
	int8_t on;
	char *path = NULL;                      /* (a path of the machine's, to be set) */
	int8_t *flag = NULL;                    /* (a switch, likewise) */

	if (sec == SEC_RECENT) {
		static const char *const kinds[SETTINGS_RECENTS] = { "disk", "cdrom", "floppy", "folder" };
		for (unsigned k = 0; k < SETTINGS_RECENTS; k++) {
			if (strcasecmp(name, kinds[k]))
				continue;
			if (!value[0] || strlen(value) >= SETTINGS_PATH)
				warn_in(warn, warn_size, n, sec, name, value[0] ? "too long a path" : "a path");
			else if (s->recents[k] < SETTINGS_RECENT)       /* (the newest first: as many as there's room for) */
				memcpy(s->recent[k][s->recents[k]++], value, strlen(value) + 1);
			return;
		}
		warn_once(warn, warn_size, n, "not a setting of [recent]");
		return;
	}

	if (sec == SEC_SOUND && !strcasecmp(name, "microphone")) {
		if (parse_switch(value, &on))
			s->mic_off = !on;
		else
			warn_in(warn, warn_size, n, sec, name, "on or off");
	} else if (sec == SEC_MOUSE && !strcasecmp(name, "right-click")) {
		if (parse_switch(value, &on))
			s->right_click_off = !on;
		else
			warn_in(warn, warn_size, n, sec, name, "on or off");
	} else if (sec == SEC_LAUNCHER && !strcasecmp(name, "skip")) {
		if (parse_switch(value, &on))
			s->skip_launcher = on;
		else
			warn_in(warn, warn_size, n, sec, name, "on or off");
	} else if (sec == SEC_SOUND && (!strcasecmp(name, "output") || !strcasecmp(name, "sound"))) {
		flag = &m->sound;                       /* ("sound": its name in a machine's section of its own) */
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "cpu")) {
		if (!strcasecmp(value, "g3") || !strcasecmp(value, "g4"))
			m->g4 = value[1] == '4';
		else
			warn_in(warn, warn_size, n, sec, name, "g3 or g4");
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "ram")) {
		char *end;
		unsigned long mb = strtoul(value, &end, 10);
		if (!value[0] || *end || mb < 8 || mb > 1024)
			warn_in(warn, warn_size, n, sec, name, "8 to 1024 (MB)");
		else
			m->ram_mb = (unsigned)mb;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "name")) {
		char why[100];
		if (settings_machine_name_ok(value, why, sizeof why))
			snprintf(m->name, sizeof m->name, "%s", value);
		else
			warn_in(warn, warn_size, n, sec, name, why);
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "rom")) {
		path = m->rom;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "enabler")) {
		path = m->enabler;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "old-world")) {
		flag = &m->old_world;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "slow-68k")) {
		flag = &m->legacy_slow;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "cpu-throttle")) {
		char *end;
		unsigned long rate = strtoul(value, &end, 10);
		if (!strcasecmp(value, "unlimited")) {
			rate = 0;
		} else if (end == value || *end || rate > UINT32_MAX || cpu_preset_index((unsigned)rate) < 0) {
			warn_in(warn, warn_size, n, sec, name, "unlimited or a CPU Throttle preset in MHz");
			return;
		}
		m->throttle_mhz = (unsigned)rate;
		m->throttle_seen = true;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "fast-start")) {
		flag = &m->fast_start;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "idle-sleep")) {
		flag = &m->idle_sleep;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "jit")) {
		flag = &m->jit;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "fast-memory")) {
		flag = &m->fast_memory;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "loop-optimisation")) {
		flag = &m->loop_optimisation;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "keyboard")) {
		for (int k = 0; k < KEYBOARD_KINDS; k++)
			if (!strcasecmp(value, keyboard_kinds[k].name)) {
				m->keyboard = keyboard_kinds[k].handler;
				return;
			}
		warn_in(warn, warn_size, n, sec, name, "extended, standard, extended-iso or standard-iso");
		return;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "swap-option-command")) {
		flag = &m->swap_option_command;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "68k-mhz")) {
		if (!strcmp(value, "8") || !strcmp(value, "16") || !strcmp(value, "40"))
			m->legacy_mhz = (int8_t)strtoul(value, NULL, 10);
		else
			warn_in(warn, warn_size, n, sec, name, "8, 16 or 40 (MHz)");
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "nvram")) {
		path = m->nvram;
	} else if (sec == SEC_MACHINE && !strcasecmp(name, "gpu")) {
		flag = &m->gpu;
	} else if (sec == SEC_DRIVES && (!strcasecmp(name, "disk") || !strcasecmp(name, "cdrom"))) {
		bool cdrom = !strcasecmp(name, "cdrom");
		if (!cdrom && !value[0]) {
			warn_in(warn, warn_size, n, sec, name, "an image's path");
		} else if (strlen(value) >= SETTINGS_PATH) {
			warn_in(warn, warn_size, n, sec, name, "too long a path");
		} else if (m->drives == SETTINGS_DRIVES) {
			warn_in(warn, warn_size, n, sec, name, "too many drives");
		} else {
			struct settings_drive *d = &m->drive[m->drives++];
			d->cdrom = cdrom;
			memcpy(d->path, value, strlen(value) + 1);      /* (an empty one: an empty CD-ROM drive) */
		}
	} else if (sec == SEC_DRIVES && !strcasecmp(name, "boot-floppy")) {
		if (parse_switch(value, &on))
			m->boot_floppy = on;
		else
			warn_in(warn, warn_size, n, sec, name, "on or off");
	} else if (sec == SEC_DRIVES && !strcasecmp(name, "floppy")) {
		if (!value[0] || strlen(value) >= SETTINGS_PATH)
			warn_in(warn, warn_size, n, sec, name, value[0] ? "too long a path" : "an image's path");
		else if (m->floppies == SETTINGS_FLOPPIES)
			warn_in(warn, warn_size, n, sec, name, "too many floppies");
		else
			memcpy(m->floppy[m->floppies++], value, strlen(value) + 1);
	} else if (sec == SEC_DRIVES && !strcasecmp(name, "share")) {
		path = m->share;
	} else if (sec == SEC_DISPLAY && !strcasecmp(name, "scale")) {
		if (!strcasecmp(value, "auto"))
			m->scale = 0;
		else if (value[0] >= '1' && value[0] <= '4' && !value[1])
			m->scale = (int8_t)(value[0] - '0');
		else
			warn_in(warn, warn_size, n, sec, name, "Auto, 1, 2, 3 or 4");
	} else if (sec == SEC_DISPLAY && !strcasecmp(name, "integer-scale")) {
		flag = &m->integer_scale;
	} else if (sec == SEC_DISPLAY && !strcasecmp(name, "status-bar")) {
		flag = &m->status_bar;
	} else if (sec == SEC_DISPLAY && !strcasecmp(name, "seamless")) {
		flag = &m->seamless;
	} else if (sec == SEC_NETWORK && !strcasecmp(name, "net")) {
		flag = &m->net;
	} else if (sec == SEC_NETWORK && !strcasecmp(name, "modem")) {
		flag = &m->modem;
	} else if (sec == SEC_NETWORK && !strcasecmp(name, "modem-phonebook")) {
		path = m->phonebook;
	} else if (sec == SEC_NETWORK && !strcasecmp(name, "modem-listen")) {
		char why[100];
		if (settings_listen_ok(value, why, sizeof why))
			snprintf(m->modem_listen, sizeof m->modem_listen, "%s", value);
		else
			warn_in(warn, warn_size, n, sec, name, why);
	} else if (sec == SEC_NETWORK && !strcasecmp(name, "forward")) {
		struct settings_forward f;
		char why[160];
		if (!settings_forward_parse(value, &f, why, sizeof why) || !settings_forward_add(m, &f, why, sizeof why))
			warn_in(warn, warn_size, n, sec, name, why);
	} else if (sec == SEC_SERIAL && (!strcasecmp(name, "port") || !strcasecmp(name, "serial-port"))) {
		char why[200];
		if (serial_spec_ok(value, why, sizeof why))
			snprintf(m->serial, sizeof m->serial, "%s", value);
		else
			warn_in(warn, warn_size, n, sec, name, why);
	} else if (sec == SEC_USB && !strcasecmp(name, "device")) {
		char *rest = value;
		while (*rest && *rest != ' ' && *rest != '\t')
			rest++;
		if (*rest)
			*rest++ = '\0';
		char why[160];
		if (!settings_usb_add(m, value, trim(rest), why, sizeof why))
			warn_in(warn, warn_size, n, sec, name, why);
	} else {
		char text[64];
		snprintf(text, sizeof text, "not a setting of [%s]", section_name(sec));
		warn_once(warn, warn_size, n, text);
	}
	if (flag && !parse_switch(value, flag))
		warn_in(warn, warn_size, n, sec, name, "on or off");
	if (path && strlen(value) >= SETTINGS_PATH)
		warn_in(warn, warn_size, n, sec, name, "too long a path");
	else if (path)
		memcpy(path, value, strlen(value) + 1);
}

void settings_recent_add(struct settings *s, enum settings_recent_kind kind, const char *path)
{
	if ((unsigned)kind >= SETTINGS_RECENTS || !path[0] || strlen(path) >= SETTINGS_PATH)
		return;
	char (*list)[SETTINGS_PATH] = s->recent[kind];
	unsigned *n = &s->recents[kind], at = *n;
	for (unsigned k = 0; k < *n; k++)
		if (!strcmp(list[k], path))
			at = k;
	if (at == *n) {                         /* (new: room is made at the end, or the oldest goes) */
		if (*n < SETTINGS_RECENT)
			(*n)++;
		at = *n - 1;
	}
	memmove(list[1], list[0], at * SETTINGS_PATH);
	memcpy(list[0], path, strlen(path) + 1);
}

void settings_parse(struct settings *s, const char *text, char *warn, size_t warn_size)
{
	if (warn && warn_size)
		warn[0] = '\0';
	struct pad_map *map = NULL;     /* (in a controller section: its mapping, and the pad's name) */
	char *pad_name = NULL;
	bool other = false;             /* ... in another section: its lines are kept */
	enum section sec = SEC_NONE;    /* ... in one of [sound] and the machine's */
	bool drives_seen = false;       /* ... the drives and floppies of the text start afresh, not added to */
	bool recent_seen = false;       /* ... and so do what was used lately */
	bool network_seen = false;      /* ... the forwarded ports */
	bool usb_seen = false;          /* ... and the USB devices */
	struct settings_machine *named = NULL;  /* ... in a machine's section of its own (a sink, for one that can't be kept) */
	static struct settings_machine sink;
	s->spares = 0;                  /* (the others are those of the text) */
	size_t kept = strlen(s->other);
	unsigned n = 0;
	for (const char *at = text; *at;) {
		const char *end = strchr(at, '\n');
		size_t len = end ? (size_t)(end - at) : strlen(at);
		char raw[SETTINGS_PATH + 128], buf[SETTINGS_PATH + 128];
		n++;
		if (len >= sizeof raw) {
			warn_once(warn, warn_size, n, "too long");
			at += len + (end != NULL);
			continue;
		}
		memcpy(raw, at, len);
		raw[len] = '\0';
		at += len + (end != NULL);
		memcpy(buf, raw, len + 1);
		char *line = trim(buf);
		if (line[0] == '[') {
			char *close = strchr(line, ']');
			if (!close) {
				warn_once(warn, warn_size, n, "a section without its ]");
				map = NULL;
				other = false;
				sec = SEC_NONE;
				continue;
			}
			*close = '\0';
			char *inside = trim(line + 1);
			size_t sn = strlen(SECTION);
			map = NULL;
			pad_name = NULL;
			other = false;
			named = NULL;
			sec = SEC_NONE;
			for (unsigned k = 0; k < sizeof sections / sizeof *sections; k++)
				if (!strcasecmp(inside, sections[k].name))
					sec = sections[k].section;
			if (sec == SEC_DRIVES && !drives_seen) {
				s->machine.drives = s->machine.floppies = 0;
				s->machine.boot_floppy = false;
				drives_seen = true;
			}
			if (sec == SEC_NETWORK && !network_seen) {
				s->machine.forwards = 0;
				network_seen = true;
			}
			if (sec == SEC_USB && !usb_seen) {
				s->machine.usbs = 0;
				usb_seen = true;
			}
			if (sec == SEC_RECENT && !recent_seen) {
				memset(s->recents, 0, sizeof s->recents);
				recent_seen = true;
			}
			if (sec != SEC_NONE)
				continue;
			if (!strncasecmp(inside, "machine ", 8)) {      /* a machine of its own */
				char *name = trim(inside + 8), why[100];
				settings_machine_init(&sink);
				named = &sink;
				if (!settings_machine_name_ok(name, why, sizeof why)) {
					warn_once(warn, warn_size, n, why);
				} else if (settings_machine_find(s, name) >= 0) {
					warn_once(warn, warn_size, n, "two machines have the same name");
				} else if (s->spares + 1 >= SETTINGS_MACHINES) {
					warn_once(warn, warn_size, n, "too many machines");
				} else {
					named = &s->spare[s->spares++];
					settings_machine_init(named);
					snprintf(named->name, sizeof named->name, "%s", name);
				}
				continue;
			}
			if (!strncasecmp(inside, SECTION, sn) && (!inside[sn] || inside[sn] == ' ')) {
				char *id = trim(inside + sn);
				struct settings_pad *p = id[0] ? pad_entry(s, id, true) : NULL;
				if (id[0] && !p) {
					warn_once(warn, warn_size, n, "too many controllers, or too long a name");
					continue;
				}
				map = p ? &p->map : &s->all;
				pad_name = p ? p->name : NULL;
				continue;
			}
			other = true;
		}
		if (other) {
			keep(s, &kept, raw, n, warn, warn_size);
			continue;
		}
		if (!line[0] || line[0] == '#' || line[0] == ';')
			continue;
		if (sec != SEC_NONE) {
			section_line(s, &s->machine, sec, line, n, warn, warn_size);
			continue;
		}
		if (named) {
			named_line(s, named, line, n, warn, warn_size);
			continue;
		}
		if (!map) {
			warn_once(warn, warn_size, n, "not in a [section]");
			continue;
		}
		pad_line(map, pad_name, line, n, warn, warn_size);
	}
	/* Old files can give the switch and the speed in either order. */
	for (unsigned k = 0; k <= s->spares; k++) {
		struct settings_machine *m = k ? &s->spare[k - 1] : &s->machine;
		if (!m->throttle_seen && m->legacy_slow == 1)
			m->throttle_mhz = m->legacy_mhz ? (unsigned)m->legacy_mhz : 8;
		m->throttle_seen = false;
		m->legacy_slow = m->legacy_mhz = 0;
	}
	/* (the chosen machine's name is a line of its own: it may be the name of one of the others, which is said, and not kept) */
	for (unsigned k = 0; k < s->spares; k++)
		if (!strcasecmp(settings_machine_label(&s->machine), s->spare[k].name)) {
			warn_once(warn, warn_size, n, "two machines have the same name");
			s->machine.name[0] = '\0';
			break;
		}
}

/* A mapping's lines */
static size_t format_map(const struct pad_map *map, char *out, size_t size)
{
	size_t n = 0;
	for (unsigned c = 0; c < PAD_CONTROLS; c++) {
		char what[64];
		if (c == PAD_STICK_UP || c == PAD_RSTICK_UP) {
			bool left = c == PAD_STICK_UP;
			n += (size_t)snprintf(out + (n < size ? n : size), n < size ? size - n : 0, "%sstickmode = %s\n",
					      left ? "left" : "right",
					      map->stick[!left] == PAD_STICK_MOUSE ? "Mouse" : "Keys");
		}
		pad_action_name(&map->control[c], what, sizeof what);
		n += (size_t)snprintf(out + (n < size ? n : size), n < size ? size - n : 0, "%s = %s\n",
				      pad_control_name(c), what);
	}
	return n;
}

size_t settings_format(const struct settings *s, char *out, size_t size)
{
	size_t n = 0;
#define PUT(...) (n += (size_t)snprintf(out + (n < size ? n : size), n < size ? size - n : 0, __VA_ARGS__))
	PUT("# Blue's settings, written by Blue as they're changed in its menu (F12) or saved by\n"
	    "# \"blue boot --save\": see its README, \"Keeping your settings\". Lines are\n"
	    "# \"name = value\" under a [section]; a line starting with # is a comment.\n");
	size_t other = strlen(s->other);
	while (other && s->other[other - 1] == '\n')
		other--;
	if (other)
		PUT("\n%.*s\n", (int)other, s->other);
	const struct settings_machine *m = &s->machine;
	if (m->name[0] || m->ram_mb || m->rom[0] || m->enabler[0] || m->nvram[0] || m->gpu >= 0 ||
	    m->g4 >= 0 || m->old_world >= 0 || m->swap_option_command >= 0 || m->keyboard || m->throttle_mhz ||
	    m->fast_start >= 0 || m->idle_sleep >= 0 || m->jit >= 0 || m->fast_memory >= 0 || m->loop_optimisation >= 0) {
		PUT("\n[machine]\n"
		    "# The machine's name; RAM in MB (8 to 1024); a ROM file to start from, instead of the\n"
		    "# startup disk's; a file to keep the Mac's NVRAM in; whether the 3D engine draws with your GPU\n");
		if (m->name[0])
			PUT("name = %s\n", m->name);
		if (m->ram_mb)
			PUT("ram = %u\n", m->ram_mb);
		if (m->g4 >= 0)
			PUT("cpu = %s\n", m->g4 ? "g4" : "g3");
		if (m->fast_start >= 0)
			PUT("fast-start = %s\n", m->fast_start ? "on" : "off");
		if (m->idle_sleep >= 0)
			PUT("idle-sleep = %s\n", m->idle_sleep ? "on" : "off");
		if (m->jit >= 0)
			PUT("jit = %s\n", m->jit ? "on" : "off");
		if (m->fast_memory >= 0)
			PUT("fast-memory = %s\n", m->fast_memory ? "on" : "off");
		if (m->loop_optimisation >= 0)
			PUT("loop-optimisation = %s\n", m->loop_optimisation ? "on" : "off");
		if (m->rom[0])
			PUT("rom = %s\n", m->rom);
		if (m->old_world >= 0)
			PUT("old-world = %s\n", m->old_world ? "on" : "off");
		if (m->enabler[0])
			PUT("enabler = %s\n", m->enabler);
		if (m->nvram[0])
			PUT("nvram = %s\n", m->nvram);
		if (m->gpu >= 0)
			PUT("gpu = %s\n", m->gpu ? "on" : "off");
		if (m->throttle_mhz)
			PUT("cpu-throttle = %u\n", m->throttle_mhz);
		if (m->keyboard)
			PUT("keyboard = %s\n", keyboard_kinds[keyboard_index(m->keyboard)].name);
		if (m->swap_option_command >= 0)
			PUT("swap-option-command = %s\n", m->swap_option_command ? "on" : "off");
	}
	if (m->drives || m->floppies || m->share[0] || m->boot_floppy) {
		PUT("\n[drives]\n"
		    "# The Mac's drives, in order (the first with a Mac OS to start from is the startup\n"
		    "# disk, unless NVRAM says otherwise): disk images, and CD-ROM drives with an image\n"
		    "# in them, or empty (\"cdrom =\"); floppy images, which go in the floppy drive one\n"
		    "# after another as Mac OS ejects them; a folder shown to Mac OS as a volume\n");
		for (unsigned k = 0; k < m->drives; k++)
			PUT("%s =%s%s\n", m->drive[k].cdrom ? "cdrom" : "disk", m->drive[k].path[0] ? " " : "",
			    m->drive[k].path);
		if (m->boot_floppy)
			PUT("boot-floppy = on\n");
		for (unsigned k = 0; k < m->floppies; k++)
			PUT("floppy = %s\n", m->floppy[k]);
		if (m->share[0])
			PUT("share = %s\n", m->share);
	}
	if (m->scale >= 0 || m->integer_scale >= 0 || m->status_bar >= 0 || m->seamless >= 0) {
		PUT("\n[display]\n"
		    "# The window's scale (Auto, or 1 to 4 pixels of your display to each of the Mac's);\n"
		    "# whole-number scaling only, when the window scales a screen that isn't its own\n"
		    "# size; the status bar below the screen; seamless mode (Mac OS's windows over your\n"
		    "# desktop)\n");
		if (m->scale == 0)
			PUT("scale = auto\n");
		else if (m->scale > 0)
			PUT("scale = %d\n", m->scale);
		if (m->integer_scale >= 0)
			PUT("integer-scale = %s\n", m->integer_scale ? "on" : "off");
		if (m->status_bar >= 0)
			PUT("status-bar = %s\n", m->status_bar ? "on" : "off");
		if (m->seamless >= 0)
			PUT("seamless = %s\n", m->seamless ? "on" : "off");
	}
	if (m->net >= 0 || m->modem >= 0 || m->phonebook[0] || m->modem_listen[0] || m->forwards) {
		PUT("\n[network]\n"
		    "# The network behind the Mac's Ethernet; its internal modem (calls go over the\n"
		    "# internet); a file of numbers the modem dials, lines of \"NUMBER HOST:PORT\"; a port\n"
		    "# calls come in on, \"[ADDRESS:]PORT\"; ports of your computer forwarded to the Mac, so\n"
		    "# that it can serve: \"forward = tcp 8080 80\" (tcp or udp, your computer's port, the\n"
		    "# Mac's; only this computer can connect, unless it says ADDRESS:PORT, as 0.0.0.0:8080)\n");
		if (m->net >= 0)
			PUT("net = %s\n", m->net ? "on" : "off");
		if (m->modem >= 0)
			PUT("modem = %s\n", m->modem ? "on" : "off");
		if (m->phonebook[0])
			PUT("modem-phonebook = %s\n", m->phonebook);
		if (m->modem_listen[0])
			PUT("modem-listen = %s\n", m->modem_listen);
		for (unsigned k = 0; k < m->forwards; k++) {
			char f[100];
			settings_forward_format(&m->forward[k], f, sizeof f);
			PUT("forward = %s\n", f);
		}
	}
	if (m->serial[0])
		PUT("\n[serial]\n"
		    "# The host serial device the Mac's serial port is on (in real time), as /dev/cu.usbserial-1410\n"
		    "# or /dev/ttyUSB0; or \"pty\", a pseudo-terminal Blue makes for other programs to open\n"
		    "port = %s\n", m->serial);
	if (m->usbs) {
		PUT("\n[usb]\n"
		    "# The host's USB devices the Mac connects at startup (in real time): VID:PID, in hex, as\n"
		    "# lsusb says, or where it's plugged in (1-2.3), then, if you like, what it's called\n");
		for (unsigned k = 0; k < m->usbs; k++)
			PUT("device = %s%s%s\n", m->usb[k].spec, m->usb[k].name[0] ? " " : "", m->usb[k].name);
	}
	PUT("\n[sound]\n"
	    "# Sound input from your computer's microphone (opened only while Mac OS\n"
	    "# records), or off: Mac OS records silence\n"
	    "microphone = %s\n", s->mic_off ? "off" : "on");
	if (m->sound >= 0)
		PUT("# Mac OS's sound, played on your computer, or off: it plays to nowhere\n"
		    "output = %s\n", m->sound ? "on" : "off");
	PUT("\n[mouse]\n"
	    "# The right mouse button (or a trackpad's two-finger click) as a Control-click, for\n"
	    "# contextual menus, or off: it's the Mac's second button, as a USB mouse's, for games\n"
	    "right-click = %s\n", s->right_click_off ? "off" : "on");
	PUT("\n[launcher]\n"
	    "# Start the Mac chosen as soon as Blue opens, without the launcher (if it can start: else the launcher\n"
	    "# says why), or off: the launcher first\n"
	    "skip = %s\n", s->skip_launcher ? "on" : "off");
	bool recent = false;
	for (unsigned k = 0; k < SETTINGS_RECENTS; k++)
		recent |= s->recents[k] != 0;
	if (recent) {
		static const char *const kinds[SETTINGS_RECENTS] = { "disk", "cdrom", "floppy", "folder" };
		PUT("\n[recent]\n"
		    "# Disk images, CD images, floppy images and folders shared lately, the newest of each\n"
		    "# first: offered as Recent when one is chosen\n");
		for (unsigned k = 0; k < SETTINGS_RECENTS; k++)
			for (unsigned j = 0; j < s->recents[k]; j++)
				PUT("%s = %s\n", kinds[k], s->recent[k][j]);
	}
	for (unsigned k = 0; k < s->spares; k++) {
		const struct settings_machine *sp = &s->spare[k];
		if (!k)
			PUT("\n# The machines that aren't the one above, each with all of its lines in a section of its own\n");
		PUT("\n[machine %s]\n", settings_machine_label(sp));
		if (sp->ram_mb)
			PUT("ram = %u\n", sp->ram_mb);
		if (sp->g4 >= 0)
			PUT("cpu = %s\n", sp->g4 ? "g4" : "g3");
		if (sp->fast_start >= 0)
			PUT("fast-start = %s\n", sp->fast_start ? "on" : "off");
		if (sp->idle_sleep >= 0)
			PUT("idle-sleep = %s\n", sp->idle_sleep ? "on" : "off");
		if (sp->jit >= 0)
			PUT("jit = %s\n", sp->jit ? "on" : "off");
		if (sp->fast_memory >= 0)
			PUT("fast-memory = %s\n", sp->fast_memory ? "on" : "off");
		if (sp->loop_optimisation >= 0)
			PUT("loop-optimisation = %s\n", sp->loop_optimisation ? "on" : "off");
		if (sp->rom[0])
			PUT("rom = %s\n", sp->rom);
		if (sp->old_world >= 0)
			PUT("old-world = %s\n", sp->old_world ? "on" : "off");
		if (sp->enabler[0])
			PUT("enabler = %s\n", sp->enabler);
		if (sp->nvram[0])
			PUT("nvram = %s\n", sp->nvram);
		if (sp->gpu >= 0)
			PUT("gpu = %s\n", sp->gpu ? "on" : "off");
		if (sp->throttle_mhz)
			PUT("cpu-throttle = %u\n", sp->throttle_mhz);
		if (sp->keyboard)
			PUT("keyboard = %s\n", keyboard_kinds[keyboard_index(sp->keyboard)].name);
		if (sp->swap_option_command >= 0)
			PUT("swap-option-command = %s\n", sp->swap_option_command ? "on" : "off");
		for (unsigned j = 0; j < sp->drives; j++)
			PUT("%s =%s%s\n", sp->drive[j].cdrom ? "cdrom" : "disk", sp->drive[j].path[0] ? " " : "", sp->drive[j].path);
		if (sp->boot_floppy)
			PUT("boot-floppy = on\n");
		for (unsigned j = 0; j < sp->floppies; j++)
			PUT("floppy = %s\n", sp->floppy[j]);
		if (sp->share[0])
			PUT("share = %s\n", sp->share);
		if (sp->scale == 0)
			PUT("scale = auto\n");
		else if (sp->scale > 0)
			PUT("scale = %d\n", sp->scale);
		if (sp->integer_scale >= 0)
			PUT("integer-scale = %s\n", sp->integer_scale ? "on" : "off");
		if (sp->status_bar >= 0)
			PUT("status-bar = %s\n", sp->status_bar ? "on" : "off");
		if (sp->seamless >= 0)
			PUT("seamless = %s\n", sp->seamless ? "on" : "off");
		if (sp->net >= 0)
			PUT("net = %s\n", sp->net ? "on" : "off");
		if (sp->modem >= 0)
			PUT("modem = %s\n", sp->modem ? "on" : "off");
		if (sp->phonebook[0])
			PUT("modem-phonebook = %s\n", sp->phonebook);
		if (sp->modem_listen[0])
			PUT("modem-listen = %s\n", sp->modem_listen);
		if (sp->serial[0])
			PUT("serial-port = %s\n", sp->serial);
		for (unsigned j = 0; j < sp->forwards; j++) {
			char f[100];
			settings_forward_format(&sp->forward[j], f, sizeof f);
			PUT("forward = %s\n", f);
		}
		for (unsigned j = 0; j < sp->usbs; j++)
			PUT("device = %s%s%s\n", sp->usb[j].spec, sp->usb[j].name[0] ? " " : "", sp->usb[j].name);
		if (sp->sound >= 0)
			PUT("sound = %s\n", sp->sound ? "on" : "off");
	}
	PUT("\n[" SECTION "]\n"
	    "# Game controllers as the keyboard and mouse: what each button, stick and\n"
	    "# trigger does, for all controllers without a mapping of their own below\n");
	n += format_map(&s->all, out + (n < size ? n : size), n < size ? size - n : 0);
	for (unsigned k = 0; k < s->pads; k++) {
		PUT("\n[" SECTION " %s]\n", s->pad[k].id);
		if (s->pad[k].name[0])
			PUT("name = %s\n", s->pad[k].name);
		n += format_map(&s->pad[k].map, out + (n < size ? n : size), n < size ? size - n : 0);
	}
#undef PUT
	if (size)
		out[n < size ? n : size - 1] = '\0';
	return n;
}

int settings_load(struct settings *s, const char *path, char *err, size_t err_size)
{
	settings_init(s);
	if (err && err_size)
		err[0] = '\0';
	FILE *f = fopen(path, "rb");
	if (!f) {
		if (errno == ENOENT)
			return 0;
		snprintf(err, err_size, "%s: %s", path, strerror(errno));
		return -1;
	}
	size_t cap = 64u << 10, len = 0;
	char *text = malloc(cap + 1);
	size_t got;
	while (text && (got = fread(text + len, 1, cap - len, f)) > 0) {
		len += got;
		if (len == cap) {
			char *more = cap < (4u << 20) ? realloc(text, 2 * cap + 1) : NULL;
			if (!more) {
				free(text);
				text = NULL;
				break;
			}
			text = more;
			cap *= 2;
		}
	}
	bool bad = ferror(f) || !text;
	fclose(f);
	if (bad) {
		free(text);
		snprintf(err, err_size, "%s: cannot read it", path);
		return -1;
	}
	text[len] = '\0';
	char warn[160];
	settings_parse(s, text, warn, sizeof warn);
	free(text);
	if (warn[0])
		snprintf(err, err_size, "%s, %s (left out)", path, warn);
	return 0;
}

/* The folders above `path`, made if need be */
static int make_folders(const char *path)
{
	char dir[4096];
	if (snprintf(dir, sizeof dir, "%s", path) >= (int)sizeof dir)
		return -1;
	char *slash = strrchr(dir, '/');
	if (!slash || slash == dir)
		return 0;
	*slash = '\0';
	for (char *p = dir + 1; ; p++) {
		if (*p == '/' || !*p) {
			char c = *p;
			*p = '\0';
			if (mkdir(dir, 0755) && errno != EEXIST)
				return -1;
			*p = c;
			if (!c)
				break;
		}
	}
	return 0;
}

int settings_save(const struct settings *s, const char *path, char *err, size_t err_size)
{
	size_t len = settings_format(s, NULL, 0);
	char *text = malloc(len + 1), tmp[4096];
	if (!text) {
		snprintf(err, err_size, "%s: no memory", path);
		return -1;
	}
	settings_format(s, text, len + 1);
	int fd = -1;
	if (make_folders(path) || snprintf(tmp, sizeof tmp, "%s.XXXXXX", path) >= (int)sizeof tmp ||
	    (fd = mkstemp(tmp)) < 0) {
		snprintf(err, err_size, "%s: %s", path, strerror(errno));
		free(text);
		return -1;
	}
	bool ok = true;
	for (size_t at = 0; ok && at < len;) {
		ssize_t w = write(fd, text + at, len - at);
		if (w < 0 && errno == EINTR)
			continue;
		ok = w > 0;
		at += w > 0 ? (size_t)w : 0;
	}
	int why = errno;
	ok = ok && fchmod(fd, 0644) == 0 && fsync(fd) == 0;
	why = ok ? 0 : why ? why : errno;
	if (close(fd) && ok) {
		ok = false;
		why = errno;
	}
	free(text);
	if (ok && rename(tmp, path)) {
		ok = false;
		why = errno;
	}
	if (!ok) {
		unlink(tmp);
		snprintf(err, err_size, "%s: %s", path, strerror(why ? why : EIO));
		return -1;
	}
	return 0;
}

const struct pad_map *settings_pad_map(const struct settings *s, const char *guid, const char *name, bool *own)
{
	const struct settings_pad *p = NULL;
	for (unsigned pass = 0; pass < 2 && !p; pass++) {
		const char *id = pass ? name : guid;
		for (unsigned k = 0; id && id[0] && k < s->pads && !p; k++)
			if (!strcasecmp(s->pad[k].id, id))
				p = &s->pad[k];
	}
	if (own)
		*own = p != NULL;
	return p ? &p->map : &s->all;
}

bool settings_set_pad_map(struct settings *s, const char *guid, const char *name, const struct pad_map *map)
{
	const char *id = guid && guid[0] ? guid : name ? name : "";
	if (!map) {
		/* (by either: a name's entry, say, made before SDL gave a GUID) */
		for (unsigned pass = 0; pass < 2; pass++) {
			const char *by = pass ? name : guid;
			struct settings_pad *p;
			while (by && by[0] && (p = pad_entry(s, by, false)))
				*p = s->pad[--s->pads];
		}
		return true;
	}
	struct settings_pad *p = pad_entry(s, id, true);
	if (!p)
		return false;
	if (name && name[0])
		snprintf(p->name, sizeof p->name, "%s", name);
	p->map = *map;
	return true;
}
