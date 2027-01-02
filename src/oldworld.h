/* Early System Folders on Blue's New World iMac. All Apple files come from
 * the user's media. The launcher's check never creates or changes a disk. */
#ifndef BLUE_OLDWORLD_H
#define BLUE_OLDWORLD_H

#include "disk.h"
#include "nk.h"

struct hfsread_file;
struct hfsread_volume;
struct startup;

/* Folders in the System Folder, by their Folder Manager types */
#define OLDWORLD_EXTENSIONS 0x6578746Eu         /* 'extn' */
#define OLDWORLD_EXTENSIONS_OFF 0x65787444u     /* 'extD': Extensions (Disabled) */
#define OLDWORLD_CONTROL_PANELS 0x6374726Cu     /* 'ctrl' */

/* The folder of one of these types on a volume with a System Folder. Its name
 * depends on the system's language: the System file has it ('fld#' 0).
 * Without that, the English name is looked for. */
bool oldworld_folder(const struct hfsread_volume *v, uint32_t type, struct hfsread_file *folder);

/* Check the startup System Folder even when it has no ROM file, or the
 * user supplied --rom. An explicit boot-device or C selection takes
 * precedence over drive order. Never prepare or write an image here. */
bool oldworld_required(const struct nk_boot_options *opt, const struct startup *selected, char *why, size_t len);

int oldworld_rom(const char *path, struct rom *rom, char *why, size_t len);

/* Advice for the System Enabler picker, based on the startup System file. */
void oldworld_enabler_hint(unsigned version, bool installed, char *out, size_t size);

/* Move a selected startup floppy from the queue to drive zero before
 * oldworld_start(). Apply once to the runtime copy of the options only. */
bool oldworld_floppy(struct nk_boot_options *opt, bool share, char *why, size_t len);

struct oldworld_startup {
	unsigned drive;
	unsigned version;       /* System release, e.g. 0x0753 for System 7.5.3 */
};

/* Unknown startup media in Old World Mode must not claim host devices. */
static inline bool oldworld_usb(bool old_world, unsigned version)
{
	return !old_world || version == 0x810;
}

static inline bool oldworld_rave(bool old_world, unsigned version)
{
	return !old_world || version >= 0x712;
}

/* Whether to offer the hardware cursor in a real-time window. */
bool oldworld_cursor(const struct nk_boot_options *opt, const struct oldworld_startup *start, bool modem);

/* First bootable System Folder, in drive order. With out == NULL, just
 * check the inputs. Otherwise open the prepared drive at out[start->drive].
 * Report the detected version even if the ROM or enabler is still missing.
 * Returns 1 on success, -1 with a diagnostic on failure. */
int oldworld_start(const struct nk_boot_options *opt, struct oldworld_startup *start, struct disk *out,
		   struct mem *mem, char *why, size_t len);

#endif
