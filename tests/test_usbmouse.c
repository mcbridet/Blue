/*
 * Blue's built-in USB mouse: its descriptors, being configured and polled, and the reports (buttons, motion,
 * wheel) a poll gets, at once if something happened since the last, or when it does.
 */
#include <string.h>

#include "../src/usb.h"
#include "../src/usbmouse.h"
#include "test.h"

#define EP_IN 0x81u

/* A control request; its answer's status, and the data in `out` */
static int control(struct usb_device *d, uint8_t rt, uint8_t req, uint16_t val, uint16_t idx, uint16_t len,
		   uint8_t *out, uint32_t *actual)
{
	uint8_t buf[128] = { 0 };
	struct usb_xfer x = { .type = USB_CONTROL, .data = buf, .len = len };
	x.setup[0] = rt;
	x.setup[1] = req;
	x.setup[2] = (uint8_t)val;
	x.setup[3] = (uint8_t)(val >> 8);
	x.setup[4] = (uint8_t)idx;
	x.setup[5] = (uint8_t)(idx >> 8);
	x.setup[6] = (uint8_t)len;
	x.setup[7] = (uint8_t)(len >> 8);
	int status = d->ops->submit(d, &x);
	if (out)
		memcpy(out, buf, x.actual < sizeof buf ? x.actual : sizeof buf);
	if (actual)
		*actual = x.actual;
	return status;
}

/* An interrupt IN poll into `x` (its buffer `buf`, 8 bytes' room) */
static int poll(struct usb_device *d, struct usb_xfer *x, uint8_t *buf)
{
	memset(x, 0, sizeof *x);
	x->type = USB_INTERRUPT;
	x->ep = EP_IN;
	x->data = buf;
	x->len = 8;
	return d->ops->submit(d, x);
}

void test_usbmouse(void)
{
	struct usb_device *d = usbmouse_open();
	uint8_t b[128], rep[8];
	uint32_t n;
	struct usb_xfer x;

	CHECK(d && usbmouse_is(d));
	if (!d)
		return;
	CHECK(!usbmouse_active(d));

	/* the descriptors: a HID boot-interface mouse with three buttons and a wheel */
	CHECK_EQ(control(d, 0x80, USB_REQ_GET_DESCRIPTOR, USB_DT_DEVICE << 8, 0, 18, b, &n), USB_OK);
	CHECK(n == 18 && b[0] == 18 && b[1] == USB_DT_DEVICE && usb_w16(b + 8) == USBMOUSE_VENDOR &&
	      usb_w16(b + 10) == USBMOUSE_PRODUCT);
	CHECK_EQ(control(d, 0x80, USB_REQ_GET_DESCRIPTOR, USB_DT_CONFIG << 8, 0, 64, b, &n), USB_OK);
	CHECK(n == 34 && b[9 + 5] == 0x03 && b[9 + 6] == 0x01 && b[9 + 7] == 0x02);      /* (HID, boot, mouse) */
	CHECK(b[28] == USB_DT_ENDPOINT && b[29] == EP_IN && b[30] == USB_INTERRUPT);
	CHECK_EQ(control(d, 0x81, USB_REQ_GET_DESCRIPTOR, 0x2200, 0, 128, b, &n), USB_OK);
	CHECK(n == 52 && b[0] == 0x05 && b[1] == 0x01 && b[3] == 0x02);
	CHECK_EQ(control(d, 0x80, USB_REQ_GET_DESCRIPTOR, USB_DT_STRING << 8 | 2, 0x0409, 64, b, &n), USB_OK);
	CHECK(n == 2 + 2 * strlen("Blue USB Mouse") && b[2] == 'B');

	/* not configured: nothing to poll */
	CHECK_EQ(poll(d, &x, rep), USB_STALL);
	CHECK(!usbmouse_active(d));
	CHECK_EQ(control(d, 0x00, USB_REQ_SET_CONFIGURATION, 1, 0, 0, NULL, NULL), USB_OK);
	CHECK_EQ(control(d, 0xA1, 0x03, 0, 0, 1, b, &n), USB_OK);               /* GET_PROTOCOL: report */
	CHECK(n == 1 && b[0] == 1);
	CHECK_EQ(control(d, 0x21, 0x0B, 0, 0, 0, NULL, NULL), USB_OK);          /* SET_PROTOCOL: boot */
	CHECK_EQ(control(d, 0xA1, 0x03, 0, 0, 1, b, &n), USB_OK);
	CHECK(b[0] == 0);
	CHECK_EQ(control(d, 0x21, 0x0B, 1, 0, 0, NULL, NULL), USB_OK);

	/* a poll with nothing to say waits; a button then answers it, with the button's bit */
	CHECK_EQ(poll(d, &x, rep), USB_PENDING);
	CHECK(usbmouse_active(d));
	CHECK(!usbmouse_button(d, 1, false));           /* (it wasn't down) */
	CHECK(usbmouse_button(d, 1, true));             /* (right: bit 1) */
	CHECK(x.status == USB_OK && x.actual == 4 && atomic_load(&x.done));
	CHECK(rep[0] == 2 && rep[1] == 0 && rep[2] == 0 && rep[3] == 0);
	CHECK_EQ(usbmouse_buttons(d), 2);

	/* with nothing waiting, changes are kept in order: a press and its release are two reports */
	CHECK(!usbmouse_button(d, 0, true));
	CHECK(!usbmouse_button(d, 0, false));
	CHECK_EQ(poll(d, &x, rep), USB_OK);
	CHECK(x.actual == 4 && rep[0] == 3);            /* (left pressed, right still down) */
	CHECK_EQ(poll(d, &x, rep), USB_OK);
	CHECK(rep[0] == 2);
	CHECK_EQ(poll(d, &x, rep), USB_PENDING);        /* (nothing more) */
	CHECK(usbmouse_button(d, 1, false));
	CHECK(rep[0] == 0);
	CHECK(!usbmouse_button(d, 3, true));            /* (a fourth button: there is none) */

	/* motion in a report is at most 127: the rest comes in the next */
	CHECK_EQ(poll(d, &x, rep), USB_PENDING);
	CHECK(!usbmouse_move(d, 0, 0));
	CHECK(usbmouse_move(d, 300, -20));
	CHECK(rep[1] == 127 && (int8_t)rep[2] == -20);
	CHECK_EQ(poll(d, &x, rep), USB_OK);
	CHECK(rep[1] == 127 && rep[2] == 0);
	CHECK_EQ(poll(d, &x, rep), USB_OK);
	CHECK(rep[1] == 46);
	CHECK_EQ(poll(d, &x, rep), USB_PENDING);

	/* the wheel: ticks up are positive */
	CHECK(usbmouse_wheel(d, -3));
	CHECK((int8_t)rep[3] == -3);
	CHECK_EQ(poll(d, &x, rep), USB_PENDING);
	CHECK(usbmouse_wheel(d, 2));
	CHECK((int8_t)rep[3] == 2);

	/* GET_REPORT is the state, without taking it; a poll given a cancelled transfer isn't answered */
	CHECK_EQ(poll(d, &x, rep), USB_PENDING);
	d->ops->cancel(d, &x);
	CHECK(!usbmouse_move(d, 1, 1) || x.actual == 0);
	CHECK_EQ(poll(d, &x, rep), USB_OK);             /* (the motion's waiting) */

	/* a bus reset: unconfigured, nothing kept */
	CHECK(usbmouse_button(d, 0, true) || usbmouse_buttons(d) == 1);
	d->ops->reset(d);
	CHECK(!usbmouse_active(d) && usbmouse_buttons(d) == 0);
	CHECK_EQ(poll(d, &x, rep), USB_STALL);

	d->ops->destroy(d);
}
