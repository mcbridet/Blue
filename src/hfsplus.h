/*
 * HFS+ volumes (Mac OS Extended; Technical Note TN1150), as Mac OS 8.1 and
 * later use them: making an empty one, laid out as Mac OS's own (the
 * volume header, the allocation file, the extents overflow and catalog
 * B-trees, the alternate volume header at the end), and making one bigger
 * once the disk beneath it is.
 */
#ifndef BLUE_HFSPLUS_H
#define BLUE_HFSPLUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HFSPLUS_MIN_SIZE (8u << 20)     /* the smallest volume hfsplus_format() makes */

/*
 * Formats `size` bytes of the open file `fd` from `offset` (a wrapper's
 * HFS+ volume: see hfs.h), at least HFSPLUS_MIN_SIZE: an empty volume
 * called `name` (UTF-8: 1-27 characters of Mac OS Roman, no colons), made
 * at `unix_time`. Returns 0 on success.
 */
int hfsplus_format(int fd, uint64_t offset, uint64_t size, const char *name, int64_t unix_time);

/*
 * Makes the HFS+ volume at `offset` in `fd`, `old_size` bytes (it ends
 * where its disk or partition does), fill `new_size` bytes instead: its
 * allocation file covers the new blocks (it's made longer, in the new room,
 * if need be), they're free, and the alternate volume header moves to the
 * new end. Only a volume put away cleanly, not journaled, grows. With
 * `check_only`, nothing is written: whether it would grow. Returns 0, or
 * -1 with why not in `why` (a clause: "its volume ...").
 */
int hfsplus_grow(int fd, uint64_t offset, uint64_t old_size, uint64_t new_size, bool check_only, int64_t unix_time,
		 char *why, size_t len);

#endif
