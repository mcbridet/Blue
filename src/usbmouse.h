/*
 * Blue's built-in USB HID mouse: a three-button (left, right, middle) mouse
 * with a scroll wheel on the OHCI controller's internal port, as an iMac's
 * mouse is on USB. Mac OS's ROM USB mouse shim (USBHIDMouseModule) drives the
 * cursor and clicks in the Finder and classic applications, while Carbon,
 * InputSprocket (InputSprocket HID / Mouse) and USB mouse utilities see all
 * three buttons and the wheel directly without guest extensions.
 */
#ifndef BLUE_USBMOUSE_H
#define BLUE_USBMOUSE_H

#include <stdbool.h>
#include <stdint.h>

#include "usb.h"

#define USBMOUSE_VENDOR 0x1209u         /* pid.codes' test ID (beside usbmsd.h) */
#define USBMOUSE_PRODUCT 0x0002u

struct usb_device *usbmouse_open(void);
bool usbmouse_is(const struct usb_device *d);

/* True once Mac OS has configured the mouse and begun polling its interrupt endpoint */
bool usbmouse_active(const struct usb_device *d);

/* Current button bitmask: bit 0 left, bit 1 right, bit 2 middle */
uint8_t usbmouse_buttons(const struct usb_device *d);

/*
 * Feeds relative motion, a button transition (0 left, 1 right, 2 middle) or
 * wheel ticks (+ up, - down). Returns true when a waiting interrupt transfer
 * was completed right away so the caller can wake the OHCI controller.
 */
bool usbmouse_move(struct usb_device *d, int dx, int dy);
bool usbmouse_button(struct usb_device *d, unsigned button, bool down);
bool usbmouse_wheel(struct usb_device *d, int ticks);

#endif
