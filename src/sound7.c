#include "sound7.h"

#include <stdio.h>
#include <string.h>

#include "be.h"
#include "bootinfo.h"
#include "burgundy.h"
#include "mem.h"
#include "rsrc.h"

enum {
	INFO = SOUND7_BASE, GLOBALS = 0x804, PCM = 0x808, ID = 0x80C,
	SOURCE = 0x810, MIX = 0x814, BUFFER = 0x818, RESUME = 0x81C,
	INPUT_STATE = 0x820, INPUT_BLOCK = 0x824, INPUT_FRAMES = 512,
	RATE = 44100, FRAMES = 512,
	ADD = 0x101, REMOVE, GET_INFO, SET_INFO, START, STOP, PAUSE, PLAY,
	PARAM_ERR = -50, NO_MEMORY = -108, BAD_FORMAT = -206
};
#define UNKNOWN 0x80008002u             /* badComponentSelector */
#define UNITY 0x01000100u               /* stereo, 8.8 per side */

/* An Extensions folder 'thng' file. Sound Manager looks for subtype
 * Gestalt('snhw') and manufacturer 'appl'. The Sound Out list needs
 * both a name and an ICON to make a cell it can subsequently dispose. */
size_t sound7_fork(uint8_t *out, size_t size)
{
	static const uint8_t code[] = {
#include "sound7.inc"
	};
	static const uint8_t name[] = "\012" SOUND7_NAME;
	uint8_t thng[58] = { 0 }, icon[128] = { 0 };
	memcpy(thng, "sdevawgcappl", 12);
	put_be32(thng + 12, 0x8000000C);       /* register message, 16-bit stereo */
	const char *types[] = { "sift", "STR ", "STR ", "ICON" };
	for (unsigned i = 0; i < 4; i++) {
		memcpy(thng + 20 + i * 6, types[i], 4);
		put_be16(thng + 24 + i * 6, 128);
	}
	put_be32(thng + 44, 0x00030003);
	put_be32(thng + 48, 1);
	/* Speaker cone and two wave fronts, mirrored about the middle. */
	static const uint32_t top[] = {
		0, 0, 0, 0, 0x00000040, 0x00010020, 0x00030010, 0x00070008,
		0x000F0408, 0x001F0204, 0x003F0104, 0x3FFF0104,
		0x3FFF0082, 0x3FFF0082, 0x3FFF0082, 0x3FFF0082
	};
	for (unsigned y = 0; y < 32; y++)
		put_be32(icon + 4 * y, top[y < 16 ? y : 31 - y]);
	const struct rsrc resources[] = {
		{ 0x74686E67, 128, thng, sizeof thng }, { 0x73696674, 128, code, sizeof code },
		{ 0x53545220, 128, name, sizeof name - 1 }, { 0x49434F4E, 128, icon, sizeof icon }
	};
	size_t len = rsrc_build(resources, 4, out, size);
	if (len)
		rsrc_set_attributes(out, 1, 0x40);      /* keep the component in the system heap */
	return len;
}

static unsigned level(unsigned v)
{
	return v > 256 ? 256 : v;
}

static uint32_t volume(uint32_t v)
{
	return level(v >> 16) << 16 | level(v & 0xFFFF);
}

/* SoundComponentGetInfo / SetInfo: device-wide controls. The component
 * delegates everything else (including per-source controls) to the mixer. */
static uint32_t info(struct burgundy *a, struct mem *m, uint32_t cp)
{
	struct sound7 *s = &a->s7;
	if (!cp || !mem_ok(m, cp, 16, MEM_R) || mem_r8(m, cp + 1) != 12)
		return PARAM_ERR;
	uint32_t arg = mem_r32(m, cp + 4), key = mem_r32(m, cp + 8);
	if (mem_r16(m, cp + 2) == SET_INFO) {
		switch (key) {
		case 0x686D7574: case 0x736D7574: s->mute = arg != 0; return 0; /* hmut, smut */
		case 0x68766F6C: case 0x73766F6C: s->volume = volume(arg); return 0; /* hvol, svol */
		case 0x73726174: return arg == (uint32_t)RATE << 16 ? 0 : -225;
		case 0x7373697A: return arg == 16 ? 0 : -226;
		case 0x6368616E: return arg == 2 ? 0 : -205;
		default: return UNKNOWN;
		}
	}
	if (mem_r16(m, cp + 2) != GET_INFO)
		return UNKNOWN;
	uint32_t result, len = 2;
	switch (key) {
	case 0x686D7574: case 0x736D7574: result = s->mute; break;
	case 0x68766F6C: case 0x73766F6C: result = s->volume; len = 4; break;
	/* Volumes multiplies hstp by the 8.8 volume in a 16-bit word. */
	case 0x68737470: result = 16; break;
	case 0x68776273: result = s->playing_until > a->time; break; /* hwbs */
	case 0x73726174: result = (uint32_t)RATE << 16; len = 4; break; /* srat */
	case 0x7373697A: result = 16; break;                      /* ssiz */
	case 0x6368616E: result = 2; break;                       /* chan */
	case 0x6877666D:                                         /* hwfm */
		if (!arg || !mem_ok_w(m, arg, 28))
			return PARAM_ERR;
		memset(mem_ptr(m, arg), 0, 28);
		mem_w32(m, arg + 4, 0x74776F73);
		mem_w32(m, arg + 8, 0x00020010);
		mem_w32(m, arg + 12, (uint32_t)RATE << 16);
		mem_w32(m, arg + 16, FRAMES);
		return 0;
	default: return UNKNOWN;
	}
	if (!arg || !mem_ok_w(m, arg, len))
		return PARAM_ERR;
	if (len == 2)
		mem_w16(m, arg, (uint16_t)result);
	else
		mem_w32(m, arg, result);
	return 0;
}

static void output(struct burgundy *a, const uint8_t *data, unsigned n)
{
	if (!n)
		return;
	a->s7.playing_until = a->time + a->time_hz / 25;
	a->frames_played += n;
	if (a->sink)
		a->sink(a->sink_ctx, data, n, RATE);
}

/* The System's own mixer (7.5.3) has already converted and mixed the
 * sources into a SoundComponentData buffer in the requested format. */
static void stream(struct burgundy *a, struct mem *m, uint32_t desc)
{
	if (!desc || !mem_ok(m, desc, 28, MEM_R) || mem_r32(m, desc + 4) != 0x74776F73 ||
	    mem_r32(m, desc + 8) != 0x00020010 || mem_r32(m, desc + 12) != (uint32_t)RATE << 16)
		return;
	uint32_t n = mem_r32(m, desc + 16), data = mem_r32(m, desc + 20);
	if (n && n <= FRAMES && data && mem_ok(m, data, n * 4, MEM_R))
		output(a, mem_ptr(m, data), n);
}

/* 7.1.2 has the Sound Manager but no mixr/mixw component. Accept PCM
 * SoundParamBlocks directly. Keep guest addresses, never host pointers,
 * and check each sample at the time it's read. */
static uint32_t play(struct sound7_source *v, struct mem *m, uint32_t pb)
{
	if (!pb || !mem_ok(m, pb, 62, MEM_R) || mem_r32(m, pb) < 62)
		return PARAM_ERR;
	uint32_t fmt = mem_r32(m, pb + 8), rate = mem_r32(m, pb + 16), mult = mem_r32(m, pb + 32);
	unsigned channels = mem_r16(m, pb + 12), bits = mem_r16(m, pb + 14);
	if ((fmt != 0x72617720 && fmt != 0x74776F73) || (channels != 1 && channels != 2) ||
	    (bits != 8 && bits != 16) || (mem_r32(m, pb + 4) & 0x200))
		return BAD_FORMAT;
	uint32_t count = mem_r32(m, pb + 20), data = mem_r32(m, pb + 24), stride = channels * bits / 8;
	uint64_t step = (uint64_t)rate * (mult ? mult : 65536) / ((uint64_t)RATE << 16);
	if (!step || (count ? !data : !mem_r32(m, pb + 48)) || (uint64_t)data + (uint64_t)count * stride > (1ULL << 32))
		return PARAM_ERR;
	v->pb = pb;
	v->data = data;
	v->count = count;
	v->channels = channels;
	v->bits = bits;
	v->raw = fmt == 0x72617720;
	v->stride = stride;
	v->pos = 0;
	v->step = step;
	v->complete = false;
	return 0;
}

static struct sound7_source *source(struct sound7 *s, uint32_t id)
{
	return id && id <= SOUND7_SOURCES && s->source[id - 1].used ? &s->source[id - 1] : NULL;
}

static uint32_t dispatch(struct sound7 *s, struct mem *m, uint32_t cp)
{
	if (!cp || !mem_ok(m, cp, 8, MEM_R))
		return PARAM_ERR;
	uint32_t arg = mem_r32(m, cp + 4);
	unsigned sel = mem_r16(m, cp + 2), size = mem_r8(m, cp + 1);
	if (size < 4 || !mem_ok(m, cp, size + 4, MEM_R))
		return PARAM_ERR;
	if (sel == ADD) {
		if (!arg || !mem_ok_w(m, arg, 4))
			return PARAM_ERR;
		for (unsigned k = 0; k < SOUND7_SOURCES; k++) {
			if (s->source[k].used)
				continue;
			s->source[k] = (struct sound7_source){ .used = true, .volume = UNITY };
			mem_w32(m, arg, k + 1);
			return 0;
		}
		return NO_MEMORY;
	}
	if (sel >= START && sel <= PAUSE && size == 6) {
		unsigned n = mem_r16(m, cp + 8);
		if (!n || n > SOUND7_SOURCES || !arg || !mem_ok(m, arg, n * 4, MEM_R))
			return PARAM_ERR;
		for (unsigned k = 0; k < n; k++) {
			struct sound7_source *v = source(s, mem_r32(m, arg + k * 4));
			if (!v)
				return PARAM_ERR;
			v->paused = sel == PAUSE;
			if (sel == STOP)
				v->pb = 0;
		}
		return 0;
	}
	if (sel == REMOVE) {
		struct sound7_source *v = source(s, arg);
		if (!v)
			return PARAM_ERR;
		*v = (struct sound7_source){ 0 };
		return 0;
	}
	if (size != 12)
		return UNKNOWN;
	struct sound7_source *v = source(s, mem_r32(m, cp + 12));
	if (!v)
		return UNKNOWN;
	if (sel == PLAY)
		return play(v, m, mem_r32(m, cp + 8));
	if (mem_r32(m, cp + 8) == 0x766F6C75) { /* volu */
		if (sel == SET_INFO) {
			v->volume = volume(arg);
			return 0;
		}
		if (sel == GET_INFO && arg && mem_ok_w(m, arg, 4)) {
			mem_w32(m, arg, v->volume);
			return 0;
		}
	}
	return UNKNOWN;
}

static void mix(struct burgundy *a, struct mem *m)
{
	int sum[FRAMES * 2] = { 0 };
	unsigned n = 0;
	for (unsigned i = 0; i < SOUND7_SOURCES; i++) {
		struct sound7_source *v = &a->s7.source[i];
		if (!v->pb || v->paused || v->complete)
			continue;
		unsigned k = 0;
		for (; k < FRAMES && (v->pos >> 16) < v->count; k++, v->pos += v->step) {
			uint32_t p = v->data + (uint32_t)(v->pos >> 16) * v->stride;
			if (!mem_ok(m, p, v->stride, MEM_R)) {
				v->complete = true;
				break;
			}
			for (unsigned c = 0; c < 2; c++) {
				uint32_t at = p + (v->channels == 2 ? c * (v->bits / 8) : 0);
				unsigned raw = v->bits == 16 ? mem_r16(m, at) : (unsigned)mem_r8(m, at) << 8;
				int sample = (int16_t)(raw ^ (v->raw ? 0x8000 : 0));
				sum[2 * k + c] += sample * (int)(c ? v->volume & 0xFFFF : v->volume >> 16) / 256;
			}
		}
		if ((v->pos >> 16) >= v->count)
			v->complete = true;
		if (k > n)
			n = k;
	}
	uint8_t frames[FRAMES * 4];
	for (unsigned i = 0; i < n * 2; i++)
		put_be16(frames + i * 2, (uint16_t)(sum[i] < -32768 ? -32768 : sum[i] > 32767 ? 32767 : sum[i]));
	output(a, frames, n);
}

/* System 7 registers its built-in .AppleSoundInput driver before it loads
 * Blue Audio. The two versions here expect an Apple Sound Chip (ASC),
 * whose address in low memory on the iMac actually points into the ROM.
 * Keep the driver's Sound Manager interface, buffers, metering, timeouts
 * and callbacks. In the resident RAM copy replace just the ASC start/stop
 * routines and the interrupt handler's FIFO read. No change to the guest
 * file or to an existing Blue Audio extension is needed. */
static void attach_input(struct burgundy *a, struct mem *m)
{
	static const uint8_t task[] = {
#include "sound7input.inc"
	};
	enum { CALL = 54, REMOVE_TASK = 136 };
	_Static_assert(sizeof task <= 0xB80 - 0xAD4, "input timer must fit in the shorter start routine");
	uint32_t table = mem_r32(m, 0x11C);     /* UTableBase */
	unsigned units = mem_r16(m, 0x1D2);     /* UnitNtryCnt */
	if (!table || !units || units > 1024 || !mem_ok(m, table, units * 4, MEM_R))
		return;
	for (unsigned n = 0; n < units; n++) {
		uint32_t handle = mem_r32(m, table + 4 * n);
		if (!handle || !mem_ok(m, handle, 4, MEM_R))
			continue;
		uint32_t dce = mem_r32(m, handle);
		if (!dce || !mem_ok(m, dce, 26, MEM_R) || mem_r16(m, dce + 4) != 0x4D20)
			continue;
		uint32_t driver = mem_r32(m, dce), storage = mem_r32(m, dce + 20);
		if (!driver || !storage || !mem_ok(m, driver, 36, MEM_R) || !mem_ok(m, storage, 0x90, MEM_RW) ||
		    memcmp(mem_ptr(m, driver + 18), "\020.AppleSoundInput", 17))
			continue;
		bool first = mem_r32(m, driver + 8) == 0x002A00BE;
		if (!first && mem_r32(m, driver + 8) != 0x003A018E)
			continue;
		unsigned irq = first ? 0x892 : 0xAAE, start = first ? 0xAD4 : 0xD3C, stop = first ? 0xB80 : 0xDFC;
		if ((uint64_t)driver + stop + 8 > a->dma->ram_size || !mem_ok(m, driver, stop + 8, MEM_RW) ||
		    mem_r32(m, driver + irq) != 0x48E71F3C || mem_r32(m, driver + irq + 48) != 0x26780CC0 ||
		    mem_r32(m, driver + irq + 56) != 0x24D351C8 || mem_r32(m, driver + irq + 62) != 0x94FC0200 ||
		    mem_r32(m, driver + start) != 0x40E7007C || mem_r32(m, driver + stop) != 0x40E7007C)
			continue;
		mem_invalidate(m, driver + irq, stop + 4 - irq);
		memcpy(mem_ptr(m, driver + start), task, sizeof task);
		mem_w16(m, driver + start + CALL, (uint16_t)(irq - start - CALL));
		mem_w16(m, driver + stop, 0x6000);     /* bra.w to the timer's stop routine */
		mem_w16(m, driver + stop + 2, (uint16_t)(start + REMOVE_TASK - stop - 2));
		/* move.l a2,INPUT_BLOCK; bra.s past the FIFO loop. a2 already
		 * points at the driver's next 512-byte input buffer. */
		mem_w16(m, driver + irq + 48, 0x23CA);
		mem_w32(m, driver + irq + 50, MACIO_SOUND + INPUT_BLOCK);
		mem_w16(m, driver + irq + 54, 0x600A);
		a->s7.input_storage = storage;
		return;
	}
}

/* The meter runs for the whole recording dialog. Only a pending, unpaused
 * read may request the microphone. A missed or stopped timer must also
 * drop the request, even if the guest never closes the driver. */
bool sound7_recording(const struct burgundy *a)
{
	return a->time < a->s7.input_until && a->time - a->s7.input_since >= a->time_hz / 10;
}

static void input_block(struct burgundy *a, struct mem *m, uint32_t dest)
{
	struct sound7 *s = &a->s7;
	uint32_t g = s->input_task;
	if (!g || !mem_ok(m, g, 0x90, MEM_R) || !dest || (uint64_t)dest + INPUT_FRAMES > a->dma->ram_size ||
	    !mem_ok_w(m, dest, INPUT_FRAMES))
		return;
	uint32_t fixed = mem_r32(m, g + 0x1C);
	unsigned rate = fixed == 0x56EE8BA3 ? 22255 : fixed == 0x2B7745D1 ? 11127 : 0;
	if (!rate || !mem_r16(m, g + 0x42) || mem_r16(m, g + 0x8A)) {
		memset(mem_ptr(m, dest), 0x80, INPUT_FRAMES);
		s->input_until = 0;
		return;
	}
	if (a->time >= s->input_until)
		s->input_since = a->time;
	s->input_until = a->time + a->time_hz / 10;
	int16_t samples[INPUT_FRAMES * 2];
	bool heard = a->mic.pull && a->mic.pull(a->mic.ctx, samples, INPUT_FRAMES, rate);
	uint8_t frames[INPUT_FRAMES * 4];
	for (unsigned k = 0; k < INPUT_FRAMES; k++) {
		int mono = heard ? (samples[2 * k] + samples[2 * k + 1]) / 2 : 0;
		uint8_t sample = (uint8_t)((mono + 32768) >> 8);
		mem_w8(m, dest + k, sample);
		if (a->recorded) {
			uint16_t pcm = (uint16_t)((sample ^ 0x80) << 8);
			put_be16(frames + 4 * k, pcm);
			put_be16(frames + 4 * k + 2, pcm);
		}
	}
	if (a->recorded)
		a->recorded(a->sink_ctx, frames, INPUT_FRAMES, rate);
	a->frames_recorded += INPUT_FRAMES;
	if (heard)
		a->frames_heard += INPUT_FRAMES;
}

/* Big-endian longword registers in the unused upper half of davbus.
 * Only the guest runs its completion routines, on its Time Manager tick. */
uint32_t sound7_read(struct burgundy *a, unsigned offset)
{
	struct sound7 *s = &a->s7;
	switch (offset) {
	case ID: return 0x426C7537;
	case INPUT_STATE: return s->input_task;
	case GLOBALS: return s->globals;
	case INFO: return s->info_result;
	case SOURCE: return s->source_result;
	case BUFFER: return s->buffer;
	case MIX:
		for (unsigned k = 0; k < SOUND7_SOURCES; k++) {
			struct sound7_source *v = &s->source[k];
			if (!v->complete || !v->pb)
				continue;
			s->buffer = v->pb;
			v->pb = 0;
			v->complete = false;
			return k + 1;
		}
	}
	return 0;
}

void sound7_write(struct burgundy *a, unsigned offset, uint32_t value)
{
	struct sound7 *s = &a->s7;
	struct mem *m = a->dma->mem;
	if (a->log)
		printf("sound7: write %03x = %08x @%llu\n", offset, value, (unsigned long long)a->time);
	switch (offset) {
	case GLOBALS:
		if (value && !s->input_storage)
			attach_input(a, m);
		s->globals = value;
		if (!value)
			memset(s->source, 0, sizeof s->source);
		break;
	case INFO: s->info_result = info(a, m, value); break;
	case SOURCE: s->source_result = dispatch(s, m, value); break;
	case PCM: stream(a, m, value); break;
	case MIX: mix(a, m); break;
	case INPUT_STATE:
		s->input_task = value == s->input_storage ? value : 0;
		s->input_until = 0;
		break;
	case INPUT_BLOCK: input_block(a, m, value); break;
	case BUFFER: s->buffer = value; break;
	case RESUME: {
		struct sound7_source *v = source(s, value);
		if (v && !v->pb)
			play(v, m, s->buffer);
		break;
	}
	}
}
