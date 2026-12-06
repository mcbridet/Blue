/*
 * The host's right mouse button on the Mac's one-button mouse: a
 * Control-click (Control pressed, the button, Control let go: Mac OS 8's
 * contextual menus), or, when it's turned off (--no-right-click, F12's menu,
 * `right-click = off` in [mouse] of the settings file), nothing.
 */
#ifndef BLUE_MOUSE_H
#define BLUE_MOUSE_H

#include <stdbool.h>

/*
 * Whether the right button's event is to be acted on: `off` (it does
 * nothing), `held` (its press was passed on as a Control-click and it hasn't
 * come up), `down` (the event is a press), `captured` (a game has the
 * mouse: a press is nobody's then). A press that's passed on is always
 * matched by its release, even if the button was turned off in between, so
 * the Mac's Control never stays down; a press or release that doesn't fit
 * (a second press, a release that wasn't pressed) is dropped.
 */
static inline bool right_click_acts(bool off, bool held, bool down, bool captured)
{
	if (off && !held)
		return false;
	return down != held && !(down && captured);
}

#endif
