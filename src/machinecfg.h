/*
 * The machine `blue boot` starts, as the options on its command line give it
 * and as the settings file keeps it (settings.h's struct settings_machine):
 * what the command line says is made into a machine of that kind, the file's
 * goes under it (settings_machine_overlay()), and the whole is put back into
 * the options. `blue boot --save` writes it to the file.
 */
#ifndef BLUE_MACHINECFG_H
#define BLUE_MACHINECFG_H

#include <stdbool.h>

#include "nk.h"
#include "settings.h"

#define MACHINECFG_DEFAULT_RAM_MB 128   /* (what --ram is without it) */

/* A forwarded port as the settings keep it, and as the network has it; false if it isn't an IPv4 address */
bool machinecfg_forward_net(const struct settings_forward *f, struct net_forward *out);
void machinecfg_forward_settings(const struct net_forward *f, struct settings_forward *out);

/*
 * What the command line's options say: `rom` and `share` are the paths given
 * to --rom and --share (or NULL), and `ram` and `scale` say whether --ram
 * and --scale were (their options have values without them). G4 is recorded
 * here; the caller records an explicit --cpu g3 before overlaying. A switch that
 * only turns something off (--no-net) is off here or not given. False if a
 * path is too long for the file: the options then stand alone.
 */
bool machinecfg_from_options(struct settings_machine *m, const struct nk_boot_options *opt, const char *rom,
			     const char *share, bool ram, bool scale);

/*
 * Puts what `m` gives into the options, and into `rom` and `share` (the
 * paths for --rom and --share). Their paths are `m`'s own, which has to
 * stay while the options are used.
 */
void machinecfg_apply(const struct settings_machine *m, struct nk_boot_options *opt, const char **rom,
		      const char **share);

/*
 * Takes back the options machinecfg_apply() sets (the drives, floppies, shared folder, CPU, memory, NVRAM,
 * the window's scale, whole-number scaling, status bar, and the network, modem, sound and GPU switches,
 * and where the ROM came from; the forwarded ports, the modem's address and the USB devices) to what they are without it, for a machine that's to be applied to
 * options that had another's.
 */
void machinecfg_reset(struct nk_boot_options *opt);

/*
 * Whether the Mac can start up from the drives of `m`: true, with what from in `what`
 * (the startup disk's ROM file, as `boot` finds it, with the NVRAM file's boot-device), or
 * false, with why not. Reports the detected Old World startup version, or zero.
 * It opens the images, so it needn't be quick.
 */
bool machinecfg_check(const struct settings_machine *m, char *what, size_t size, unsigned *early_version, void *arg);

/*
 * Whether `wanted` differs from `running` in what only a restart changes: the CPU, memory, drives
 * and floppies, the shared folder, the ROM file and NVRAM, the network, modem, sound and GPU
 * and the modem's address (not the window's scale, whole-number scaling or status bar, which change as it
 * runs, nor the forwarded ports or USB devices, which change at once too). A
 * setting not given is what it is without the file, so is the same as that.
 */
bool machinecfg_restart_needed(const struct settings_machine *running, const struct settings_machine *wanted);

#endif
