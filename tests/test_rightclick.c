/*
 * The host's right mouse button as a Control-click, or nothing when it's off
 * (see mouse.h).
 */
#include "../src/mouse.h"
#include "test.h"

void test_rightclick(void)
{
	/* on: a press is a Control-click once, and its release ends it */
	CHECK(right_click_acts(false, false, true, false));     /* press */
	CHECK(!right_click_acts(false, true, true, false));     /* (a second press: dropped) */
	CHECK(right_click_acts(false, true, false, false));     /* release */
	CHECK(!right_click_acts(false, false, false, false));   /* (a release that wasn't pressed: dropped) */
	/* ... but a game that has the mouse gets no press from it (its release isn't there to drop) */
	CHECK(!right_click_acts(false, false, true, true));
	CHECK(right_click_acts(false, true, false, true));      /* (one pressed before the game took the mouse comes up) */

	/* off: nothing is a Control-click */
	CHECK(!right_click_acts(true, false, true, false));
	CHECK(!right_click_acts(true, false, false, false));
	CHECK(!right_click_acts(true, false, true, true));
	CHECK(!right_click_acts(true, false, false, true));
	/* ... except the release of one that was pressed before it was turned off: Control mustn't stay down */
	CHECK(right_click_acts(true, true, false, false));
	CHECK(right_click_acts(true, true, false, true));
	CHECK(!right_click_acts(true, true, true, false));      /* (and no second press) */
}
