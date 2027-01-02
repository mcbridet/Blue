/* The Blue Audio output component and built-in sound input for System 7.
 * See tools/sound7.s and tools/sound7input.s for the guest code. */
#ifndef BLUE_SOUND7_H
#define BLUE_SOUND7_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SOUND7_NAME "Blue Audio"
#define SOUND7_FORK_SIZE 2048u
#define SOUND7_BASE 0x800u             /* within the sound cell */
#define SOUND7_SOURCES 8u

struct burgundy;

struct sound7_source {
	bool used, paused, complete;
	uint32_t volume, pb, data, count, stride;
	unsigned channels, bits;
	bool raw;
	uint64_t pos, step;             /* 16 fractional bits */
};

struct sound7 {
	bool enabled, mute;
	uint32_t globals, info_result, source_result, buffer, volume;
	uint64_t playing_until;
	uint32_t input_storage, input_task;     /* installed input driver's globals, active while its timer runs */
	uint64_t input_since, input_until;      /* sustained reads, excluding level metering and pause */
	struct sound7_source source[SOUND7_SOURCES];
};

static inline bool sound7_supported(unsigned version)
{
	return version == 0x712 || version == 0x753 || version == 0x755;
}

size_t sound7_fork(uint8_t *out, size_t size);
bool sound7_recording(const struct burgundy *a);
uint32_t sound7_read(struct burgundy *a, unsigned offset);
void sound7_write(struct burgundy *a, unsigned offset, uint32_t value);

#endif
