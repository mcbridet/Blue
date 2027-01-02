/*
 * Apple Desktop Bus with a keyboard (address 2), a mouse (address 3) and the
 * Apple Adjustable Keyboard's sound keys (address 7: volume up and down and
 * mute, which Mac OS has handled itself since System 7.1), as the Cuda sees
 * them. Input comes from the host; the Cuda turns pending data into autopoll
 * packets.
 */
#ifndef BLUE_ADB_H
#define BLUE_ADB_H

#include <stdbool.h>
#include <stdint.h>

#define ADB_KEY_QUEUE 64
#define ADB_KEY_C 0x08u                 /* the C key's code: held as the Mac starts, it starts up from a CD */
/* The sound keys, as Apple's later keyboards number them: adb_key() sends them to the sound keys' device */
#define ADB_KEY_VOLUME_UP 0x48u
#define ADB_KEY_VOLUME_DOWN 0x49u
#define ADB_KEY_MUTE 0x4Au

struct adb_device {
	uint8_t addr, handler;
	uint8_t default_addr, default_handler;
	const uint8_t *handlers;        /* handler IDs the device accepts, 0-terminated */
};

struct adb_bus {
	struct adb_device kbd, mouse, sound;
	bool shared_sides;              /* the right shift, option and control keys send the left ones' codes until handler 3 */
	uint8_t keys[ADB_KEY_QUEUE];    /* ADB key codes, bit 7 set for key up */
	unsigned key_head, key_count;
	uint8_t sound_keys[16];         /* the sound keys' device's codes (3 up, 2 down, 1 mute), bit 7 for key up */
	unsigned sound_head, sound_count;
	uint8_t held[16];               /* the keys down now (bit n of the 128), whether or not the guest has been told */
	int mouse_dx, mouse_dy;
	bool buttons[8];                /* button state changes not yet reported */
	unsigned button_count;
	bool button;                    /* last reported state */
	unsigned long commands;
};

void adb_init(struct adb_bus *b);

/* Makes the keyboard another of keyboard.h's (after adb_init(), before the guest runs). */
void adb_keyboard(struct adb_bus *b, uint8_t handler);

/*
 * Executes the ADB command byte `cmd` (with Listen data); returns the number
 * of reply bytes in `reply`, or -1 if no device answered (timeout).
 */
int adb_command(struct adb_bus *b, uint8_t cmd, const uint8_t *data, unsigned len, uint8_t reply[8]);

/* Returns the address of a device in `mask` (bit n = address n) with data to send, or -1. */
int adb_pending(const struct adb_bus *b, uint16_t mask);

void adb_key(struct adb_bus *b, uint8_t code, bool down);
bool adb_key_held(const struct adb_bus *b, uint8_t code);
void adb_power_key(struct adb_bus *b, bool down);       /* the keyboard's power key (Mac OS asks to shut down) */
void adb_mouse_move(struct adb_bus *b, int dx, int dy);
void adb_mouse_button(struct adb_bus *b, bool down);

#endif
