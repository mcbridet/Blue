#include "usbmouse.h"

#include <stdlib.h>
#include <string.h>

#define EP_IN 0x81u
#define MPS 8u
#define BUTTON_QUEUE 32

/* HID descriptor types and class requests (USB HID 1.11) */
enum { HID_DT_HID = 0x21, HID_DT_REPORT = 0x22 };
enum {
	HID_REQ_GET_REPORT = 0x01,
	HID_REQ_GET_IDLE = 0x02,
	HID_REQ_GET_PROTOCOL = 0x03,
	HID_REQ_SET_REPORT = 0x09,
	HID_REQ_SET_IDLE = 0x0A,
	HID_REQ_SET_PROTOCOL = 0x0B,
};

struct usbmouse {
	struct usb_device dev;
	uint8_t config;
	uint8_t protocol;               /* 0: boot protocol (3 bytes), 1: report protocol (4 bytes, with wheel) */
	uint8_t idle;
	bool halt_in;
	bool polled;                    /* Mac OS has submitted at least one interrupt IN transfer */
	uint8_t buttons;                /* latest queued state: bit 0 left, bit 1 right, bit 2 middle */
	uint8_t reported_buttons;       /* last reported state */
	uint8_t btn_queue[BUTTON_QUEUE];
	unsigned btn_count;
	int dx, dy, wheel;
	struct usb_xfer *pending;       /* interrupt IN transfer waiting for movement/click/wheel */
};

/*
 * Standard 3-button + scroll wheel HID report descriptor (52 bytes):
 *   byte 0: buttons 1..3 (bits 0..2), 5 bits padding
 *   byte 1: X (-127..127)
 *   byte 2: Y (-127..127)
 *   byte 3: Wheel (-127..127)
 * Bytes 0..2 match the USB HID Boot Mouse report layout byte-for-byte.
 */
static const uint8_t report_descriptor[52] = {
	0x05, 0x01,             /* Usage Page (Generic Desktop) */
	0x09, 0x02,             /* Usage (Mouse) */
	0xA1, 0x01,             /* Collection (Application) */
	0x09, 0x01,             /*   Usage (Pointer) */
	0xA1, 0x00,             /*   Collection (Physical) */
	0x05, 0x09,             /*     Usage Page (Button) */
	0x19, 0x01,             /*     Usage Minimum (Button 1) */
	0x29, 0x03,             /*     Usage Maximum (Button 3) */
	0x15, 0x00,             /*     Logical Minimum (0) */
	0x25, 0x01,             /*     Logical Maximum (1) */
	0x95, 0x03,             /*     Report Count (3) */
	0x75, 0x01,             /*     Report Size (1) */
	0x81, 0x02,             /*     Input (Data, Variable, Absolute) */
	0x95, 0x01,             /*     Report Count (1) */
	0x75, 0x05,             /*     Report Size (5) */
	0x81, 0x01,             /*     Input (Constant) */
	0x05, 0x01,             /*     Usage Page (Generic Desktop) */
	0x09, 0x30,             /*     Usage (X) */
	0x09, 0x31,             /*     Usage (Y) */
	0x09, 0x38,             /*     Usage (Wheel) */
	0x15, 0x81,             /*     Logical Minimum (-127) */
	0x25, 0x7F,             /*     Logical Maximum (127) */
	0x75, 0x08,             /*     Report Size (8) */
	0x95, 0x03,             /*     Report Count (3) */
	0x81, 0x06,             /*     Input (Data, Variable, Relative) */
	0xC0,                   /*   End Collection */
	0xC0,                   /* End Collection */
};

static const uint8_t device_descriptor[18] = {
	18, USB_DT_DEVICE, 0x10, 0x01,  /* USB 1.1 */
	0, 0, 0, MPS,                   /* class in the interface; 8-byte endpoint 0 packets */
	USBMOUSE_VENDOR & 0xFF, USBMOUSE_VENDOR >> 8,
	USBMOUSE_PRODUCT & 0xFF, USBMOUSE_PRODUCT >> 8,
	0x00, 0x01,                     /* release 1.00 */
	1, 2, 0,                        /* manufacturer, product, no serial */
	1,                              /* 1 configuration */
};

static const uint8_t config_descriptor[34] = {
	9, USB_DT_CONFIG, 34, 0, 1, 1, 0, 0xA0, 50,     /* bus powered, remote wakeup, 100 mA */
	9, USB_DT_INTERFACE, 0, 0, 1, 0x03, 0x01, 0x02, 0,      /* HID, Boot Interface, Mouse */
	9, HID_DT_HID, 0x11, 0x01, 0, 1, HID_DT_REPORT, sizeof report_descriptor, 0,
	7, USB_DT_ENDPOINT, EP_IN, USB_INTERRUPT, MPS, 0, 2,    /* 2 ms polling */
};

static const char *const strings[] = { NULL, "Blue", "Blue USB Mouse" };

static const struct usb_device_ops mouse_ops;

static struct usbmouse *mouse_of(struct usb_device *d)
{
	return (struct usbmouse *)d;
}

static int clamp8(int v)
{
	return v < -127 ? -127 : v > 127 ? 127 : v;
}

static bool has_event(const struct usbmouse *m)
{
	return m->btn_count > 0 || m->dx != 0 || m->dy != 0 || m->wheel != 0;
}

static uint32_t fill_report(struct usbmouse *m, uint8_t *out, uint32_t room, bool consume)
{
	uint8_t btns = m->reported_buttons;
	int dx = 0, dy = 0, wheel = 0;
	if (consume) {
		if (m->btn_count > 0) {
			btns = m->btn_queue[0];
			memmove(m->btn_queue, m->btn_queue + 1, --m->btn_count);
			m->reported_buttons = btns;
		}
		dx = clamp8(m->dx);
		dy = clamp8(m->dy);
		m->dx -= dx;
		m->dy -= dy;
		wheel = clamp8(m->wheel);
		m->wheel -= wheel;
	}
	uint8_t rep[4] = { btns, (uint8_t)(int8_t)dx, (uint8_t)(int8_t)dy, (uint8_t)(int8_t)wheel };
	uint32_t len = 4u;
	if (len > room)
		len = room;
	if (len)
		memcpy(out, rep, len);
	return len;
}

static bool flush_pending(struct usbmouse *m)
{
	struct usb_xfer *x = m->pending;
	if (!x || !has_event(m))
		return false;
	m->pending = NULL;
	x->actual = fill_report(m, x->data, x->len, true);
	x->status = USB_OK;
	atomic_store_explicit(&x->done, true, memory_order_release);
	return true;
}

static uint32_t string_descriptor(unsigned idx, uint8_t *out, uint32_t room)
{
	uint8_t b[64];
	if (idx == 0) {
		b[0] = 4;
		b[1] = USB_DT_STRING;
		b[2] = 0x09;
		b[3] = 0x04;
	} else {
		const char *s = strings[idx];
		unsigned n = (unsigned)strlen(s);
		b[0] = (uint8_t)(2 + 2 * n);
		b[1] = USB_DT_STRING;
		for (unsigned k = 0; k < n; k++) {
			b[2 + 2 * k] = (uint8_t)s[k];
			b[3 + 2 * k] = 0;
		}
	}
	uint32_t len = b[0] < room ? b[0] : room;
	memcpy(out, b, len);
	return len;
}

static int control_transfer(struct usbmouse *m, struct usb_xfer *x)
{
	uint8_t rt = x->setup[0], req = x->setup[1];
	uint16_t val = usb_w16(x->setup + 2), idx = usb_w16(x->setup + 4), len = usb_w16(x->setup + 6);
	x->actual = 0;

	if (rt == 0x80 && req == USB_REQ_GET_STATUS) {
		if (len < 2)
			return USB_STALL;
		x->data[0] = x->data[1] = 0;
		x->actual = 2;
		return USB_OK;
	}
	if (rt == 0x81 && req == USB_REQ_GET_STATUS && idx == 0) {
		if (len < 2)
			return USB_STALL;
		x->data[0] = x->data[1] = 0;
		x->actual = 2;
		return USB_OK;
	}
	if (rt == 0x82 && req == USB_REQ_GET_STATUS && idx == EP_IN) {
		if (len < 2)
			return USB_STALL;
		x->data[0] = m->halt_in ? 1 : 0;
		x->data[1] = 0;
		x->actual = 2;
		return USB_OK;
	}
	if (rt == 0x02 && (req == USB_REQ_CLEAR_FEATURE || req == USB_REQ_SET_FEATURE) && val == 0 && idx == EP_IN) {
		m->halt_in = req == USB_REQ_SET_FEATURE;
		return USB_OK;
	}
	if (rt == 0x00 && (req == USB_REQ_CLEAR_FEATURE || req == USB_REQ_SET_FEATURE) && val == 1)
		return USB_OK;          /* DEVICE_REMOTE_WAKEUP */
	if (rt == 0x80 && req == USB_REQ_GET_DESCRIPTOR) {
		uint8_t type = (uint8_t)(val >> 8), di = (uint8_t)val;
		if (type == USB_DT_DEVICE && di == 0) {
			x->actual = sizeof device_descriptor < len ? (uint32_t)sizeof device_descriptor : len;
			memcpy(x->data, device_descriptor, x->actual);
			return USB_OK;
		}
		if (type == USB_DT_CONFIG && di == 0) {
			x->actual = sizeof config_descriptor < len ? (uint32_t)sizeof config_descriptor : len;
			memcpy(x->data, config_descriptor, x->actual);
			return USB_OK;
		}
		if (type == USB_DT_STRING && di < sizeof strings / sizeof strings[0]) {
			x->actual = string_descriptor(di, x->data, len);
			return USB_OK;
		}
		return USB_STALL;
	}
	if (rt == 0x81 && req == USB_REQ_GET_DESCRIPTOR && idx == 0) {
		uint8_t type = (uint8_t)(val >> 8);
		if (type == HID_DT_HID) {
			x->actual = 9u < len ? 9u : len;
			memcpy(x->data, config_descriptor + 18, x->actual);
			return USB_OK;
		}
		if (type == HID_DT_REPORT) {
			x->actual = sizeof report_descriptor < len ? (uint32_t)sizeof report_descriptor : len;
			memcpy(x->data, report_descriptor, x->actual);
			return USB_OK;
		}
		return USB_STALL;
	}
	if (rt == 0x80 && req == USB_REQ_GET_CONFIGURATION) {
		if (len < 1)
			return USB_STALL;
		x->data[0] = m->config;
		x->actual = 1;
		return USB_OK;
	}
	if (rt == 0x00 && req == USB_REQ_SET_CONFIGURATION && (val == 0 || val == 1)) {
		m->config = (uint8_t)val;
		m->protocol = 1;        /* HID 1.11: initialized to Report Protocol */
		m->halt_in = false;
		m->pending = NULL;
		return USB_OK;
	}
	if (rt == 0x81 && req == USB_REQ_GET_INTERFACE && m->config && idx == 0) {
		if (len < 1)
			return USB_STALL;
		x->data[0] = 0;
		x->actual = 1;
		return USB_OK;
	}
	if (rt == 0x01 && req == USB_REQ_SET_INTERFACE && m->config && idx == 0 && val == 0)
		return USB_OK;

	/* HID class-specific requests on interface 0 */
	if (rt == 0xA1 && idx == 0) {
		if (req == HID_REQ_GET_REPORT) {
			x->actual = fill_report(m, x->data, len, false);
			return USB_OK;
		}
		if (req == HID_REQ_GET_IDLE && len >= 1) {
			x->data[0] = m->idle;
			x->actual = 1;
			return USB_OK;
		}
		if (req == HID_REQ_GET_PROTOCOL && len >= 1) {
			x->data[0] = m->protocol;
			x->actual = 1;
			return USB_OK;
		}
	}
	if (rt == 0x21 && idx == 0) {
		if (req == HID_REQ_SET_REPORT) {
			x->actual = len;
			return USB_OK;
		}
		if (req == HID_REQ_SET_IDLE) {
			m->idle = (uint8_t)(val >> 8);
			return USB_OK;
		}
		if (req == HID_REQ_SET_PROTOCOL && (val == 0 || val == 1)) {
			m->protocol = (uint8_t)val;
			return USB_OK;
		}
	}
	return USB_STALL;
}

static int mouse_submit(struct usb_device *d, struct usb_xfer *x)
{
	struct usbmouse *m = mouse_of(d);
	if (x->type == USB_CONTROL)
		return control_transfer(m, x);
	if (!m->config || x->type != USB_INTERRUPT || x->ep != EP_IN || m->halt_in)
		return USB_STALL;
	m->polled = true;
	if (has_event(m)) {
		x->actual = fill_report(m, x->data, x->len, true);
		return USB_OK;
	}
	m->pending = x;
	return USB_PENDING;
}

static void mouse_cancel(struct usb_device *d, struct usb_xfer *x)
{
	struct usbmouse *m = mouse_of(d);
	if (m->pending == x)
		m->pending = NULL;
}

static void mouse_reset(struct usb_device *d)
{
	struct usbmouse *m = mouse_of(d);
	m->config = 0;
	m->protocol = 1;
	m->idle = 0;
	m->halt_in = false;
	m->polled = false;
	m->pending = NULL;
	m->btn_count = 0;
	m->buttons = m->reported_buttons = 0;
	m->dx = m->dy = m->wheel = 0;
}

static void mouse_destroy(struct usb_device *d)
{
	free(d);
}

static const struct usb_device_ops mouse_ops = {
	mouse_submit, mouse_cancel, mouse_reset, mouse_destroy,
};

struct usb_device *usbmouse_open(void)
{
	struct usbmouse *m = calloc(1, sizeof *m);
	if (!m)
		return NULL;
	usb_device_init(&m->dev, &mouse_ops, USB_SPEED_FULL, "Blue USB Mouse");
	m->protocol = 1;
	return &m->dev;
}

bool usbmouse_is(const struct usb_device *d)
{
	return d && d->ops == &mouse_ops;
}

bool usbmouse_active(const struct usb_device *d)
{
	if (!usbmouse_is(d))
		return false;
	const struct usbmouse *m = (const struct usbmouse *)d;
	return m->config != 0 && m->polled;
}

uint8_t usbmouse_buttons(const struct usb_device *d)
{
	return usbmouse_is(d) ? ((const struct usbmouse *)d)->buttons : 0;
}

bool usbmouse_move(struct usb_device *d, int dx, int dy)
{
	if (!usbmouse_is(d) || (!dx && !dy))
		return false;
	struct usbmouse *m = mouse_of(d);
	m->dx += dx;
	m->dy += dy;
	return flush_pending(m);
}

bool usbmouse_button(struct usb_device *d, unsigned button, bool down)
{
	if (!usbmouse_is(d) || button >= 3)
		return false;
	struct usbmouse *m = mouse_of(d);
	uint8_t bit = (uint8_t)(1u << button);
	uint8_t next = down ? (uint8_t)(m->buttons | bit) : (uint8_t)(m->buttons & ~bit);
	if (next == m->buttons)
		return false;
	m->buttons = next;
	if (m->btn_count < BUTTON_QUEUE)
		m->btn_queue[m->btn_count++] = next;
	else
		m->btn_queue[BUTTON_QUEUE - 1] = next;
	return flush_pending(m);
}

bool usbmouse_wheel(struct usb_device *d, int ticks)
{
	if (!usbmouse_is(d) || !ticks)
		return false;
	struct usbmouse *m = mouse_of(d);
	m->wheel += ticks;
	return flush_pending(m);
}
