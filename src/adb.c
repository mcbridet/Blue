#include "adb.h"

#include <string.h>

#define ADB_CMD_RESET 0x00
#define ADB_CMD_FLUSH 0x01
#define ADB_CMD_LISTEN 0x08
#define ADB_CMD_TALK 0x0C

/* Listen R3 special handler values */
#define HANDLER_SELF_TEST 0xFF
#define HANDLER_MOVE_IF_NO_COLLISION 0xFE
#define HANDLER_MOVE_IF_ACTIVATED 0xFD
#define HANDLER_MOVE_AND_FLAGS 0x00

static const uint8_t keyboard_handlers[] = { 1, 2, 3, 0 };      /* standard, extended, extended+right mods */
static const uint8_t standard_handlers[] = { 1, 0 };            /* (standard keyboards can't tell the right mods) */
static const uint8_t standard_iso_handlers[] = { 4, 0 };
static const uint8_t extended_iso_handlers[] = { 3, 5, 0 };
static const uint8_t mouse_handlers[] = { 1, 2, 0 };            /* 100 and 200 cpi */
static const uint8_t sound_handlers[] = { 2, 0 };

static void reset_device(struct adb_device *d)
{
	d->addr = d->default_addr;
	d->handler = d->default_handler;
}

void adb_init(struct adb_bus *b)
{
	memset(b, 0, sizeof *b);
	b->kbd = (struct adb_device){ 2, 2, 2, 2, keyboard_handlers };
	b->mouse = (struct adb_device){ 3, 1, 3, 1, mouse_handlers };
	b->sound = (struct adb_device){ 7, 2, 7, 2, sound_handlers };
}

void adb_keyboard(struct adb_bus *b, uint8_t handler)
{
	b->kbd.handler = b->kbd.default_handler = handler;
	b->kbd.handlers = handler == 1 ? standard_handlers : handler == 4 ? standard_iso_handlers :
			  handler == 5 ? extended_iso_handlers : keyboard_handlers;
}

static struct adb_device *device_at(struct adb_bus *b, unsigned addr)
{
	if (b->kbd.addr == addr)
		return &b->kbd;
	if (b->mouse.addr == addr)
		return &b->mouse;
	if (b->sound.addr == addr)
		return &b->sound;
	return NULL;
}

static bool accepts_handler(const struct adb_device *d, uint8_t handler)
{
	for (const uint8_t *h = d->handlers; *h; h++)
		if (*h == handler)
			return true;
	return false;
}

static int clamp7(int v)
{
	return v < -64 ? -64 : v > 63 ? 63 : v;
}

/* Two codes from a queue (0xFF the second if there's no other), or -1 if it's empty */
static int two_codes(const uint8_t *queue, unsigned size, unsigned *head, unsigned *count, uint8_t reply[8])
{
	if (!*count)
		return -1;
	for (unsigned k = 0; k < 2; k++) {
		reply[k] = 0xFF;
		if (*count) {
			reply[k] = queue[*head];
			*head = (*head + 1) % size;
			--*count;
		}
	}
	return 2;
}

static int talk_register0(struct adb_bus *b, struct adb_device *d, uint8_t reply[8])
{
	if (d == &b->sound)
		return two_codes(b->sound_keys, sizeof b->sound_keys, &b->sound_head, &b->sound_count, reply);
	if (d == &b->kbd)
		return two_codes(b->keys, ADB_KEY_QUEUE, &b->key_head, &b->key_count, reply);
	if (!b->mouse_dx && !b->mouse_dy && !b->button_count)
		return -1;
	int dx = clamp7(b->mouse_dx), dy = clamp7(b->mouse_dy);
	b->mouse_dx -= dx;
	b->mouse_dy -= dy;
	if (b->button_count) {
		b->button = b->buttons[0];
		memmove(b->buttons, b->buttons + 1, --b->button_count * sizeof b->buttons[0]);
	}
	reply[0] = (uint8_t)((b->button ? 0x00 : 0x80) | (dy & 0x7F));
	reply[1] = (uint8_t)(0x80 | (dx & 0x7F));
	return 2;
}

int adb_command(struct adb_bus *b, uint8_t cmd, const uint8_t *data, unsigned len, uint8_t reply[8])
{
	b->commands++;
	if ((cmd & 0x0F) == ADB_CMD_RESET) {
		reset_device(&b->kbd);
		reset_device(&b->mouse);
		reset_device(&b->sound);
		b->key_count = b->sound_count = 0;
		b->mouse_dx = b->mouse_dy = 0;
		return 0;
	}

	struct adb_device *d = device_at(b, cmd >> 4);
	unsigned reg = cmd & 3;
	if (!d)
		return -1;

	switch (cmd & 0x0C) {
	case ADB_CMD_TALK:
		switch (reg) {
		case 0:
			return talk_register0(b, d, reply);
		case 2:
			if (d != &b->kbd)
				return -1;
			reply[0] = reply[1] = 0xFF;     /* no modifiers or LEDs (active low) */
			return 2;
		case 3:
			reply[0] = (uint8_t)(0x60 | d->addr);   /* SRQ enabled */
			reply[1] = d->handler;
			return 2;
		default:
			return -1;
		}
	case ADB_CMD_LISTEN:
		if (reg == 3 && len >= 2) {
			switch (data[1]) {
			case HANDLER_SELF_TEST:
			case HANDLER_MOVE_IF_ACTIVATED:
				break;
			case HANDLER_MOVE_IF_NO_COLLISION:
			case HANDLER_MOVE_AND_FLAGS:
				d->addr = data[0] & 0x0F;
				break;
			default:
				if (accepts_handler(d, data[1]))
					d->handler = data[1];
				break;
			}
		}
		return 0;
	default:        /* flush */
		if (d == &b->kbd)
			b->key_count = 0;
		if (d == &b->sound)
			b->sound_count = 0;
		return 0;
	}
}

int adb_pending(const struct adb_bus *b, uint16_t mask)
{
	if (b->key_count && (mask >> b->kbd.addr & 1))
		return b->kbd.addr;
	if ((b->mouse_dx || b->mouse_dy || b->button_count) && (mask >> b->mouse.addr & 1))
		return b->mouse.addr;
	if (b->sound_count && (mask >> b->sound.addr & 1))
		return b->sound.addr;
	return -1;
}

void adb_key(struct adb_bus *b, uint8_t code, bool down)
{
	const uint8_t bit = (uint8_t)(1u << (code & 7));
	if (down)
		b->held[(code & 0x7F) >> 3] |= bit;
	else
		b->held[(code & 0x7F) >> 3] &= (uint8_t)~bit;
	/*
	 * An Apple keyboard only tells the right shift, option and control keys from the left ones with handler 3.
	 * System 7 needs that; later systems take the right keys' own codes with handler 2 too, and games use them.
	 * Shared, both sides are one key, which is up when neither is held.
	 */
	if (b->shared_sides && b->kbd.handler != 3) {
		static const uint8_t sides[3][2] = { { 0x38, 0x7B }, { 0x3A, 0x7C }, { 0x36, 0x7D } };
		for (unsigned k = 0; k < 3; k++) {
			if (code != sides[k][0] && code != sides[k][1])
				continue;
			if (adb_key_held(b, sides[k][code == sides[k][0]]))
				return;
			code = sides[k][0];
			break;
		}
	}
	unsigned volume = (code & 0x7F) - ADB_KEY_VOLUME_UP;
	if (volume < 3) {
		if (b->sound_count < sizeof b->sound_keys)
			b->sound_keys[(b->sound_head + b->sound_count++) % sizeof b->sound_keys] =
				(uint8_t)((3 - volume) | (down ? 0 : 0x80));
		return;
	}
	if (b->key_count >= ADB_KEY_QUEUE)
		return;
	b->keys[(b->key_head + b->key_count) % ADB_KEY_QUEUE] = (uint8_t)((code & 0x7F) | (down ? 0 : 0x80));
	b->key_count++;
}

bool adb_key_held(const struct adb_bus *b, uint8_t code)
{
	return b->held[(code & 0x7F) >> 3] >> (code & 7) & 1;
}

void adb_power_key(struct adb_bus *b, bool down)
{
	/* both bytes of one register 0: 7F 7F pressed, FF FF released (an odd key before it gets FF, "none") */
	unsigned pad = b->key_count % 2;
	if (b->key_count + pad + 2 > ADB_KEY_QUEUE)
		return;
	for (unsigned k = 0; k < pad + 2; k++)
		b->keys[(b->key_head + b->key_count++) % ADB_KEY_QUEUE] = k < pad || !down ? 0xFF : 0x7F;
}

void adb_mouse_move(struct adb_bus *b, int dx, int dy)
{
	b->mouse_dx += dx;
	b->mouse_dy += dy;
}

void adb_mouse_button(struct adb_bus *b, bool down)
{
	bool last = b->button_count ? b->buttons[b->button_count - 1] : b->button;
	if (down != last && b->button_count < sizeof b->buttons / sizeof b->buttons[0])
		b->buttons[b->button_count++] = down;
}
