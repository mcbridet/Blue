/*
 * Blue Pippin Library: Blue's own PippinPPC, the shared library of the
 * Bandai Pippin's system software (its "Pippin" enabler's 'nlib' 777), with
 * Apple's exports, for Pippin titles that link to it. Its code is the
 * library's own and calls Mac OS through InterfaceLib (and optional AppearanceLib);
 * its only host calls tell Blue of the title's AppleJack (below).
 *
 * On a Pippin each call is a selector of the enabler's trap $AA6F (Pippin.h,
 * Pippin SDK 1.1); here they map onto System 7.5.3 and later:
 *
 *   PippinFindFolder          finds (or makes) the title's folder: on a
 *                             Pippin at the root of its 120 KB of flash or of
 *                             a floppy, here in a folder "Pippin" in the
 *                             Preferences folder; named as the Pippin names it,
 *                             by the title's 'pipn' 1 resource (a Pascal
 *                             string at offset 12), else the application's name
 *   PippinStandardGetFile     StandardGetFile, PippinStandardPutFile
 *   PippinStandardPutFile     StandardPutFile, starting in the title's folder;
 *                             the reply's vRefNum a working directory for the
 *                             file's folder (Standard File's, 'ERIK'), so that
 *                             titles that ignore its parID (Marathon's
 *                             vRefNum and directory 0) find the file there
 *   PippinStandardDeleteFile  a file chosen with StandardGetFile (from the
 *                             title's folder), deleted once a caution alert
 *                             has been answered Delete; the space it took in
 *                             *bytesRequested. Cancelled without AppearanceLib.
 *   MakeWritesPermanent       FlushVol of the Preferences folder's volume, and
 *                             of where PippinStandardPutFile's last file went
 *   GetDriveRefNum            the Preferences folder's volume (kPippinStorage-
 *                             Device), 0 for the floppy (there's no dock)
 *   HasFloppyDock, HasMountedFloppy                       false
 *   InvokeSoftKeyboard, SavePRAMtoFlash, WriteNVExtraPRAM nothing (noErr)
 *   ReadNVExtraPRAM           zeros
 *
 * While a title that links to it runs (from the library's initialization to
 * its termination), Gestalt answers 'pipn' (gestaltPippinAttr, 0): titles
 * check it, and some won't run without it ("this game is only for the
 * Pippin"). And the title's own patch of _ShutDown makes ShutDwnPower and
 * ShutDwnStart return at once: a Pippin turns off when its title quits,
 * which here would shut Mac OS down. (An application's patches are its own:
 * the Process Manager swaps them in and out with it.)
 *
 * And the title has AppleJacks, the Pippin's controllers, for Blue's game
 * controllers (pad.h): two of the AppleJack driver's data (AJGlobalData,
 * whose mapping of its switches to keys and clicks titles change), one
 * after the other, each filled in with the title's first 'pipp' resource
 * (as a Pippin loads one as a title starts; else with the driver's own
 * mapping), found as titles find an AppleJack's: CountADBs counts as many
 * more ADB devices than there are as there are AppleJacks now (a word after
 * the two AJGlobalData: one, or two while two pads are plugged in, Blue's
 * to change), and GetIndADB gives those as AppleJacks (original address 3,
 * now 15 and 14; each data area a cursor device record whose refCon points
 * at its AJGlobalData; these patches the title's too). The library tells
 * Blue where the first is, and the title's process, with host calls
 * (PIPPIN_ENTRY_ATTACH, and _DETACH as the title quits): Blue maps the pads
 * by each one's mapping there, and keeps their switchStates as the pads
 * have them.
 */
#ifndef BLUE_PIPPIN_H
#define BLUE_PIPPIN_H

#include <stddef.h>
#include <stdint.h>

#include "ndrv.h"

#define PIPPIN_EXPORTS 12
#define PIPPIN_FOLDER "Pippin"          /* in the Preferences folder: the titles' folders */
#define PIPPIN_LIBRARY_MAX (16u << 10)

/* Apple's exports, in its order; export k is entry PIPPIN_FIRST_EXPORT + k */
extern const char *const pippin_exports[PIPPIN_EXPORTS];
#define PIPPIN_FIRST_EXPORT 2           /* (entries 0 and 1: initialization and termination) */

/* The host calls (entries after the exports): r3 the AJGlobalData, r4 (attaching) the title's process */
#define PIPPIN_ENTRY_ATTACH (PIPPIN_FIRST_EXPORT + PIPPIN_EXPORTS)
#define PIPPIN_ENTRY_DETACH (PIPPIN_ENTRY_ATTACH + 1)
#define PIPPIN_ADB_ADDRESS 15           /* (the first AppleJack's, as GetIndADB gives it; the second's 14) */
#define PIPPIN_APPLEJACKS 2
#define PIPPIN_AJ_COUNT 184             /* (where the count is, from the first AJGlobalData) */

/* The library's imports (InterfaceLib's, then AppearanceLib's), in its order */
enum {
	PIPPIN_FIND_FOLDER, PIPPIN_PB_GET_CAT_INFO_SYNC, PIPPIN_DIR_CREATE, PIPPIN_FLUSH_VOL, PIPPIN_STANDARD_GET_FILE,
	PIPPIN_STANDARD_PUT_FILE, PIPPIN_FSP_DELETE, PIPPIN_GET_RESOURCE, PIPPIN_RELEASE_RESOURCE, PIPPIN_BLOCK_MOVE,
	PIPPIN_BLOCK_MOVE_DATA, PIPPIN_NEW_GESTALT_VALUE, PIPPIN_DELETE_GESTALT_VALUE, PIPPIN_NGET_TRAP_ADDRESS,
	PIPPIN_NSET_TRAP_ADDRESS, PIPPIN_OPEN_WD, PIPPIN_CUR_RES_FILE, PIPPIN_USE_RES_FILE, PIPPIN_GET1_IND_RESOURCE,
	PIPPIN_GET_HANDLE_SIZE, PIPPIN_GET_CURRENT_PROCESS, PIPPIN_STANDARD_ALERT, PIPPIN_IMPORTS
};
extern const struct ndrv_import pippin_imports[PIPPIN_IMPORTS];

/* The fragment; returns its size (0 if `size` is too small) */
size_t pippin_build(uint8_t *out, size_t size, struct ndrv_layout *layout);

#endif
