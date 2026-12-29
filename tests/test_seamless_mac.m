#import <AppKit/AppKit.h>
#include <dlfcn.h>
#include <string.h>

#include "../src/hostlib.h"
#include "../src/seamless_host.h"
#include "test.h"

/* A closed launcher may still be in NSApp.windows when the Mac starts.
 * Keep two SDL windows around on purpose and target each in turn, so
 * the test doesn't depend on the order AppKit happens to return them in. */
void test_seamless_mac(void)
{
	@autoreleasepool {
		void *lib = hostlib_open(HOSTLIB_SDL2);
		if (!lib)
			return;
		int (*init)(uint32_t) = dlsym(lib, "SDL_Init");
		void (*quit)(void) = dlsym(lib, "SDL_Quit");
		const char *(*driver)(void) = dlsym(lib, "SDL_GetCurrentVideoDriver");
		void *(*create)(const char *, int, int, int, int, uint32_t) = dlsym(lib, "SDL_CreateWindow");
		void (*destroy)(void *) = dlsym(lib, "SDL_DestroyWindow");
		enum { VIDEO = 0x20, HIDDEN = 8 };
		if (!init || !quit || !driver || !create || !destroy || init(VIDEO)) {
			dlclose(lib);
			return;
		}
		if (driver() && !strcmp(driver(), "cocoa")) {
			NSString *names[] = { @"Blue launcher test", @"Blue guest test" };
			void *windows[2];
			NSWindow *native[2] = { nil, nil };
			for (int i = 0; i < 2; i++) {
				windows[i] = create(names[i].UTF8String, 0, 0, 160, 100, HIDDEN);
				for (NSWindow *w in NSApp.windows)
					if ([w.title isEqualToString:names[i]])
						native[i] = w;
				CHECK(windows[i] && native[i] && seamless_host_available(lib, windows[i]));
			}
			for (int i = 0; i < 2 && native[0] && native[1]; i++) {
				CHECK(seamless_host_enable(lib, windows[i], true, NULL, NULL));
				seamless_host_refresh(lib, windows[i]);
				CHECK(!native[i].opaque && native[1-i].opaque);
				CHECK(native[i].ignoresMouseEvents && !native[1-i].ignoresMouseEvents);
				CHECK(seamless_host_enable(lib, windows[i], false, NULL, NULL));
				CHECK(native[i].opaque && !native[i].ignoresMouseEvents);
			}
			seamless_host_shutdown();
			for (int i = 0; i < 2; i++)
				if (windows[i])
					destroy(windows[i]);
		}
		quit();
		dlclose(lib);
	}
}
