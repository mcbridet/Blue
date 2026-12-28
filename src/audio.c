#include "audio.h"

#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "be.h"
#include "hostlib.h"

/* The parts of the SDL2 audio ABI we use (stable across SDL 2.x). */
#define SDL_INIT_AUDIO 0x00000010u
#define AUDIO_S16MSB 0x9010u
#define AUDIO_S16LSB 0x8010u
#define SDL_AUDIO_ALLOW_FREQUENCY_CHANGE 0x1
#define SDL_AUDIO_ALLOW_CHANNELS_CHANGE 0x4

typedef struct {
	int freq;
	uint16_t format;
	uint8_t channels, silence;
	uint16_t samples, padding;
	uint32_t size;
	void (*callback)(void *, uint8_t *, int);
	void *userdata;
} SDL_AudioSpec;

struct sdl_audio {
	void *lib;
	int (*InitSubSystem)(uint32_t);
	void (*QuitSubSystem)(uint32_t);
	const char *(*GetError)(void);
	uint32_t (*OpenAudioDevice)(const char *, int, const SDL_AudioSpec *, SDL_AudioSpec *, int);
	void (*CloseAudioDevice)(uint32_t);
	void (*PauseAudioDevice)(uint32_t, int);
	int (*QueueAudio)(uint32_t, const void *, uint32_t);
	uint32_t (*GetQueuedAudioSize)(uint32_t);
	uint32_t (*DequeueAudio)(uint32_t, void *, uint32_t);   /* (SDL 2.0.5 and later: for sound input) */
};

#define FRAME_BYTES 4u
#define CHUNK_FRAMES 256u               /* frames gathered before they're queued */
#define PACED_FRAMES (CHUNK_FRAMES + CHUNK_FRAMES / 128 + 2)    /* ... and at most, as they're paced */
#define TARGET_MS 60u                   /* queue kept at least this full ... */
#define MAX_MS 250u                     /* ... and at most this */

/*
 * The guest's frames come at the pace of guest time, which in real time is
 * the host clock's, and the device plays them by its own clock, which may
 * differ by a fraction of a percent; a stall of the host (a sleep that
 * overran, the window being dragged) also leaves the queue fuller once the
 * guest has caught up, if it ran dry meanwhile. Either way the queue would
 * drift from its target until it ran dry or overflowed, which is heard. So
 * frames are resampled to play up to 0.5% faster or slower as the queue,
 * smoothed, is fuller or emptier than its goal: its target plus half the
 * device's buffer (the queue's level saws by that much as the device takes
 * its buffers). A 10 ms difference plays at 0.1%, so it's made up in about
 * 10 s; drifts of up to 0.5% stay within 50 ms of the goal.
 */
#define MAX_SKEW 0.005
#define SKEW_PER_SECOND 0.1             /* skew per second of difference from the goal */
#define LEVEL_CHUNKS 32u                /* the level is smoothed over about this many chunks */

struct audio {
	struct sdl_audio sdl;
	uint32_t dev;
	unsigned rate;                  /* of the open device (0: none) */
	unsigned device_frames;         /* ... and its buffer */
	uint8_t chunk[CHUNK_FRAMES * FRAME_BYTES];
	unsigned frames;                /* in chunk */
	struct audio_pace pace;
	uint8_t paced[PACED_FRAMES * FRAME_BYTES];
	unsigned crossover_hz;          /* two 2-way speakers, split here (BLUE_AUDIO_CROSSOVER), or 0 */
	unsigned out_bytes;             /* a frame queued: 4 bytes, or 8 for those 4 channels */
	struct audio_crossover crossover;
	uint8_t split[PACED_FRAMES * 8];
	unsigned long dropped, padded;
	struct audio_stats stats;
};

static bool load(struct sdl_audio *s)
{
	s->lib = hostlib_open(HOSTLIB_SDL2);
	if (!s->lib)
		return false;
#define SYM(field, name) \
	do { \
		*(void **)&s->field = dlsym(s->lib, name); \
		if (!s->field) \
			return false; \
	} while (0)
	SYM(InitSubSystem, "SDL_InitSubSystem");
	SYM(QuitSubSystem, "SDL_QuitSubSystem");
	SYM(GetError, "SDL_GetError");
	SYM(OpenAudioDevice, "SDL_OpenAudioDevice");
	SYM(CloseAudioDevice, "SDL_CloseAudioDevice");
	SYM(PauseAudioDevice, "SDL_PauseAudioDevice");
	SYM(QueueAudio, "SDL_QueueAudio");
	SYM(GetQueuedAudioSize, "SDL_GetQueuedAudioSize");
#undef SYM
	*(void **)&s->DequeueAudio = dlsym(s->lib, "SDL_DequeueAudio");
	return true;
}

struct audio *audio_open(void)
{
	struct audio *a = calloc(1, sizeof *a);
	if (!a)
		return NULL;
	if (!load(&a->sdl)) {
		fprintf(stderr, "audio: SDL2 is not available; running without sound\n");
		goto fail;
	}
	if (a->sdl.InitSubSystem(SDL_INIT_AUDIO) != 0) {
		fprintf(stderr, "audio: %s; running without sound\n", a->sdl.GetError());
		goto fail;
	}
	a->out_bytes = FRAME_BYTES;
	const char *hz = getenv("BLUE_AUDIO_CROSSOVER");
	if (hz && atoi(hz) > 0) {
		a->crossover_hz = (unsigned)atoi(hz);
		a->out_bytes = 8;
		printf("audio: two 2-way speakers, on 4 channels (treble and bass, left then right), split at %u Hz\n",
		       a->crossover_hz);
	}
	return a;
fail:
	if (a->sdl.lib)
		dlclose(a->sdl.lib);
	free(a);
	return NULL;
}

void audio_close(struct audio *a)
{
	if (!a)
		return;
	if (a->dev)
		a->sdl.CloseAudioDevice(a->dev);
	a->sdl.QuitSubSystem(SDL_INIT_AUDIO);
	dlclose(a->sdl.lib);
	free(a);
}

/* A device at `rate` (SDL converts to what the hardware takes); false if there is none. */
static bool device_at(struct audio *a, unsigned rate)
{
	if (a->dev && a->rate == rate)
		return true;
	if (a->dev)
		a->sdl.CloseAudioDevice(a->dev);
	a->rate = rate;
	SDL_AudioSpec want = { .freq = (int)rate, .format = AUDIO_S16MSB, .channels = a->crossover_hz ? 4 : 2,
			       .samples = 1024 }, have;
	a->dev = a->sdl.OpenAudioDevice(NULL, 0, &want, &have, 0);
	if (!a->dev) {
		fprintf(stderr, "audio: %s\n", a->sdl.GetError());
		return false;
	}
	if (a->crossover_hz)
		audio_crossover_start(&a->crossover, a->crossover_hz, rate);
	a->sdl.PauseAudioDevice(a->dev, 0);
	a->device_frames = have.samples ? have.samples : want.samples;
	audio_pace_start(&a->pace, rate * TARGET_MS / 1000 + a->device_frames / 2);
	return true;
}

void audio_pace_start(struct audio_pace *p, unsigned goal)
{
	memset(p, 0, sizeof *p);
	p->goal = p->level = goal;
	p->step = 1ull << 32;
}

static int sample_at(const struct audio_pace *p, const uint8_t *in, uint64_t k, unsigned c)
{
	return k ? (int16_t)be16(in + (k - 1) * FRAME_BYTES + 2 * c) : p->last[c];
}

unsigned audio_pace(struct audio_pace *p, unsigned queued, unsigned rate, const uint8_t *in, unsigned count,
		    uint8_t *out)
{
	if (!count)
		return 0;
	p->level += ((double)queued - p->level) / LEVEL_CHUNKS;
	double skew = (p->level - p->goal) / rate * SKEW_PER_SECOND;
	skew = skew > MAX_SKEW ? MAX_SKEW : skew < -MAX_SKEW ? -MAX_SKEW : skew;
	p->step = (uint64_t)((1 + skew) * (double)(1ull << 32) + 0.5);
	/* frame k is `last` for 0, in[k - 1] after; a frame out between k and k + 1 is weighted by `at`'s fraction */
	unsigned n = 0;
	for (; p->at < (uint64_t)count << 32; p->at += p->step, n++) {
		uint64_t k = p->at >> 32, w = p->at & 0xFFFFFFFFu;
		for (unsigned c = 0; c < 2; c++) {
			int64_t a = sample_at(p, in, k, c), b = sample_at(p, in, k + 1, c);
			put_be16(out + n * FRAME_BYTES + 2 * c, (uint16_t)(a + ((b - a) * (int64_t)w >> 32)));
		}
	}
	p->at -= (uint64_t)count << 32;
	for (unsigned c = 0; c < 2; c++)
		p->last[c] = (int16_t)be16(in + (count - 1) * FRAME_BYTES + 2 * c);
	return n;
}

/* One of a band's two biquads (transposed direct form II) */
static double biquad(const double b[3], const double a[2], double z[2], double x)
{
	double y = b[0] * x + z[0];
	z[0] = b[1] * x - a[0] * y + z[1];
	z[1] = b[2] * x - a[1] * y;
	return y;
}

void audio_crossover_start(struct audio_crossover *x, unsigned hz, unsigned rate)
{
	memset(x, 0, sizeof *x);
	/* (Butterworth: Q 1/sqrt(2); two in a row are Linkwitz-Riley's 4th order) */
	double w = 2 * M_PI * hz / rate, c = cos(w), alpha = sin(w) / (2 * M_SQRT1_2), a0 = 1 + alpha;
	x->low[0] = x->low[2] = (1 - c) / 2 / a0;
	x->low[1] = (1 - c) / a0;
	x->high[0] = x->high[2] = (1 + c) / 2 / a0;
	x->high[1] = -(1 + c) / a0;
	x->a[0] = -2 * c / a0;
	x->a[1] = (1 - alpha) / a0;
}

void audio_crossover(struct audio_crossover *x, const uint8_t *in, unsigned count, uint8_t *out)
{
	for (unsigned k = 0; k < count; k++)
		for (unsigned c = 0; c < 2; c++) {
			double s = (int16_t)be16(in + k * FRAME_BYTES + 2 * c);
			for (unsigned band = 0; band < 2; band++) {
				const double *b = band ? x->low : x->high;
				double y = biquad(b, x->a, x->z[c][band][1], biquad(b, x->a, x->z[c][band][0], s));
				long v = lround(y);
				v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
				put_be16(out + k * 8 + 4 * c + 2 * band, (uint16_t)(int16_t)v);
			}
		}
}

static void flush(struct audio *a)
{
	if (!a->frames)
		return;
	uint32_t queued = a->sdl.GetQueuedAudioSize(a->dev) / a->out_bytes;
	uint32_t target = a->rate * TARGET_MS / 1000, max = a->rate * MAX_MS / 1000;
	struct audio_stats *s = &a->stats;
	if (!s->flushes || queued < s->queued_min)
		s->queued_min = queued;
	if (queued > s->queued_max)
		s->queued_max = queued;
	if (queued == 0) {
		/* (re)starting, or the guest fell behind: start again with some slack */
		static const uint8_t silence[CHUNK_FRAMES * 8];
		for (; queued < target; queued += CHUNK_FRAMES)
			a->sdl.QueueAudio(a->dev, silence, CHUNK_FRAMES * a->out_bytes);
		a->padded += queued;
		s->pads++;
		audio_pace_start(&a->pace, target + a->device_frames / 2);
	}
	unsigned n = audio_pace(&a->pace, queued, a->rate, a->chunk, a->frames, a->paced);
	if (queued + n > max) {
		a->dropped += a->frames;        /* far ahead of the device (not running in real time) */
		s->drops++;
	} else if (a->crossover_hz) {
		audio_crossover(&a->crossover, a->paced, n, a->split);
		a->sdl.QueueAudio(a->dev, a->split, n * 8);
	} else {
		a->sdl.QueueAudio(a->dev, a->paced, n * FRAME_BYTES);
	}
	int skew = (int)(((int64_t)a->pace.step - (1ll << 32)) * 1000000 >> 32);       /* (ppm) */
	if (!s->flushes || skew < s->skew_min)
		s->skew_min = skew;
	if (!s->flushes || skew > s->skew_max)
		s->skew_max = skew;
	s->flushes++;
	a->frames = 0;
}

void audio_play(struct audio *a, const uint8_t *frames, unsigned count, unsigned rate)
{
	if (rate != a->rate) {
		if (a->dev)
			flush(a);
		if (!device_at(a, rate))
			return;
	}
	if (!a->dev)
		return;
	while (count) {
		unsigned n = CHUNK_FRAMES - a->frames < count ? CHUNK_FRAMES - a->frames : count;
		memcpy(a->chunk + a->frames * FRAME_BYTES, frames, n * FRAME_BYTES);
		a->frames += n;
		frames += n * FRAME_BYTES;
		count -= n;
		if (a->frames == CHUNK_FRAMES)
			flush(a);
	}
}

unsigned long audio_dropped(const struct audio *a)
{
	return a->dropped;
}

unsigned long audio_padded(const struct audio *a)
{
	return a->padded;
}

void audio_take_stats(struct audio *a, struct audio_stats *s)
{
	*s = a->stats;
	s->rate = a->rate;
	memset(&a->stats, 0, sizeof a->stats);
}

#ifndef __APPLE__
int audio_mic_permission(void)
{
	return 1;               /* (no system asks: the device is the user's to set up) */
}
#endif

struct audio_capture {
	struct sdl_audio sdl;
	uint32_t dev;
	unsigned channels;
};

/* Says why there's no sound input, once for each reason in a row (1: no SDL2, 2: no device, 3: asking, 4: not allowed; 0: there is) */
static void capture_note(int why, const char *detail)
{
	static int said;
	if (said == why)
		return;
	said = why;
	switch (why) {
	case 0:
		break;
	case 1:
		fprintf(stderr, "mic: SDL2 (2.0.5 or later) is not available; Mac OS records silence\n");
		break;
	case 2:
		fprintf(stderr, "mic: no sound input (%s); Mac OS records silence\n", detail);
		break;
	case 3:
		fprintf(stderr, "mic: macOS asks whether Blue may use the microphone; Mac OS records silence until it "
			"may\n");
		break;
	default:
		fprintf(stderr, "mic: macOS doesn't let Blue use the microphone (System Settings, Privacy & Security, "
			"Microphone); Mac OS records silence\n");
		break;
	}
}

struct audio_capture *audio_capture_open(unsigned *rate, unsigned *channels)
{
	int allowed = audio_mic_permission();
	if (allowed <= 0) {
		capture_note(allowed < 0 ? 3 : 4, NULL);
		return NULL;
	}
	struct audio_capture *c = calloc(1, sizeof *c);
	if (!c)
		return NULL;
	if (!load(&c->sdl) || !c->sdl.DequeueAudio) {
		capture_note(1, NULL);
		goto fail;
	}
	if (c->sdl.InitSubSystem(SDL_INIT_AUDIO) != 0) {
		capture_note(2, c->sdl.GetError());
		goto fail;
	}
	/* (the device's own rate and channels, 16-bit: mic.c makes them stereo at the codec's rate) */
	SDL_AudioSpec want = { .freq = 48000, .format = AUDIO_S16LSB, .channels = 2, .samples = 512 }, have;
	c->dev = c->sdl.OpenAudioDevice(NULL, 1, &want, &have,
					SDL_AUDIO_ALLOW_FREQUENCY_CHANGE | SDL_AUDIO_ALLOW_CHANNELS_CHANGE);
	if (!c->dev || have.freq <= 0 || !have.channels) {
		capture_note(2, c->dev ? "an unusable format" : c->sdl.GetError());
		if (c->dev)
			c->sdl.CloseAudioDevice(c->dev);
		c->sdl.QuitSubSystem(SDL_INIT_AUDIO);
		goto fail;
	}
	c->channels = have.channels;
	c->sdl.PauseAudioDevice(c->dev, 0);
	*rate = (unsigned)have.freq;
	*channels = c->channels;
	capture_note(0, NULL);
	return c;
fail:
	if (c->sdl.lib)
		dlclose(c->sdl.lib);
	free(c);
	return NULL;
}

void audio_capture_close(struct audio_capture *c)
{
	if (!c)
		return;
	c->sdl.CloseAudioDevice(c->dev);
	c->sdl.QuitSubSystem(SDL_INIT_AUDIO);
	dlclose(c->sdl.lib);
	free(c);
}

unsigned audio_capture_read(struct audio_capture *c, int16_t *samples, unsigned max_frames)
{
	uint32_t frame = 2 * c->channels;
	return c->sdl.DequeueAudio(c->dev, samples, max_frames * frame) / frame;
}
