#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "hostwin_host.h"

#define OP_QUEUE_CAP 64
#define POLL_INTERVAL_MS 100

struct queued_op {
	enum hostwin_op_kind kind;
	uint64_t id;
	int x, y, w, h;
};

struct tracked_meta {
	uint64_t id;
	pid_t pid;
	int x, y, w, h;
};

typedef AXError (*ax_get_window_fn)(AXUIElementRef, CGWindowID *);

static struct {
	pthread_mutex_t lock;
	pthread_cond_t cond;
	bool initialized;
	bool running;
	bool stop;
	bool prompted_ax;
	bool trusted;
	pthread_t thread;
	pid_t self_pid;
	ax_get_window_fn get_window_id;

	void (*wake_fn)(void *);
	void *wake_arg;

	struct hostwin_info list[HOSTWIN_MAX];
	struct tracked_meta meta[HOSTWIN_MAX];
	unsigned count;
	uint64_t gen;

	struct queued_op ops[OP_QUEUE_CAP];
	unsigned op_head, op_count;
} hw;

static void ensure_init(void)
{
	if (hw.initialized)
		return;
	pthread_mutex_init(&hw.lock, NULL);
	pthread_cond_init(&hw.cond, NULL);
	hw.self_pid = getpid();
	*(void **)&hw.get_window_id = dlsym(RTLD_DEFAULT, "_AXUIElementGetWindow");
	hw.initialized = true;
}

static bool is_system_owner(NSString *owner)
{
	if (!owner || owner.length == 0)
		return true;
	static NSSet *skip;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		skip = [NSSet setWithObjects:
			@"Window Server", @"Dock", @"Control Center", @"Notification Center",
			@"SystemUIServer", @"Spotlight", @"Wallpaper", @"ScreenSaverEngine",
			@"loginwindow", @"WindowManager", @"CursorUIViewService", @"AutoFill",
			@"TextInputMenuAgent", @"CoreServicesUIAgent", @"UniversalControl",
			@"OSDUIHelper", @"screencaptureui", nil];
	});
	return [skip containsObject:owner];
}

/* Finds the AXUIElementRef for `wid` in application `pid`, matching by window ID or bounds. */
static AXUIElementRef find_ax_window(pid_t pid, CGWindowID wid, int bx, int by, int bw, int bh)
{
	if (pid <= 0 || !AXIsProcessTrusted())
		return NULL;
	AXUIElementRef app = AXUIElementCreateApplication(pid);
	if (!app)
		return NULL;
	AXUIElementSetMessagingTimeout(app, 0.15f);
	CFTypeRef wins_ref = NULL;
	AXError err = AXUIElementCopyAttributeValue(app, kAXWindowsAttribute, &wins_ref);
	CFRelease(app);
	if (err != kAXErrorSuccess || !wins_ref || CFGetTypeID(wins_ref) != CFArrayGetTypeID()) {
		if (wins_ref)
			CFRelease(wins_ref);
		return NULL;
	}
	CFArrayRef wins = (CFArrayRef)wins_ref;
	CFIndex n = CFArrayGetCount(wins);
	AXUIElementRef fallback = NULL;
	for (CFIndex i = 0; i < n; i++) {
		AXUIElementRef w = (AXUIElementRef)CFArrayGetValueAtIndex(wins, i);
		if (!w)
			continue;
		if (hw.get_window_id) {
			CGWindowID got = 0;
			if (hw.get_window_id(w, &got) == kAXErrorSuccess && got == wid) {
				CFRetain(w);
				if (fallback)
					CFRelease(fallback);
				CFRelease(wins);
				return w;
			}
		}
		if (!fallback && bw > 0 && bh > 0) {
			CFTypeRef pos_ref = NULL, size_ref = NULL;
			CGPoint p = CGPointZero;
			CGSize s = CGSizeZero;
			bool ok = AXUIElementCopyAttributeValue(w, kAXPositionAttribute, &pos_ref) == kAXErrorSuccess &&
				  AXUIElementCopyAttributeValue(w, kAXSizeAttribute, &size_ref) == kAXErrorSuccess &&
				  pos_ref && size_ref &&
				  AXValueGetValue((AXValueRef)pos_ref, kAXValueTypeCGPoint, &p) &&
				  AXValueGetValue((AXValueRef)size_ref, kAXValueTypeCGSize, &s);
			if (pos_ref)
				CFRelease(pos_ref);
			if (size_ref)
				CFRelease(size_ref);
			if (ok && abs((int)p.x - bx) <= 4 && abs((int)p.y - by) <= 4 &&
			    abs((int)s.width - bw) <= 4 && abs((int)s.height - bh) <= 4) {
				CFRetain(w);
				fallback = w;
			}
		}
	}
	CFRelease(wins);
	return fallback;
}

static bool lookup_meta(uint64_t id, struct tracked_meta *out)
{
	bool found = false;
	pthread_mutex_lock(&hw.lock);
	for (unsigned k = 0; k < hw.count; k++) {
		if (hw.meta[k].id == id) {
			*out = hw.meta[k];
			found = true;
			break;
		}
	}
	pthread_mutex_unlock(&hw.lock);
	return found;
}

static void apply_op(const struct queued_op *op)
{
	struct tracked_meta m;
	if (!lookup_meta(op->id, &m) || !AXIsProcessTrusted())
		return;
	AXUIElementRef win = find_ax_window(m.pid, (CGWindowID)op->id, m.x, m.y, m.w, m.h);
	if (!win)
		return;
	AXUIElementSetMessagingTimeout(win, 0.15f);
	switch (op->kind) {
	case HOSTWIN_OP_SET_BOUNDS: {
		CGPoint pt = CGPointMake(op->x, op->y);
		CGSize sz = CGSizeMake(op->w, op->h);
		AXValueRef pv = AXValueCreate(kAXValueTypeCGPoint, &pt);
		AXValueRef sv = AXValueCreate(kAXValueTypeCGSize, &sz);
		if (pv) {
			AXUIElementSetAttributeValue(win, kAXPositionAttribute, pv);
			CFRelease(pv);
		}
		if (sv) {
			AXUIElementSetAttributeValue(win, kAXSizeAttribute, sv);
			CFRelease(sv);
		}
		pthread_mutex_lock(&hw.lock);
		for (unsigned k = 0; k < hw.count; k++) {
			if (hw.meta[k].id == op->id) {
				hw.meta[k].x = op->x;
				hw.meta[k].y = op->y;
				hw.meta[k].w = op->w;
				hw.meta[k].h = op->h;
				break;
			}
		}
		pthread_mutex_unlock(&hw.lock);
		break;
	}
	case HOSTWIN_OP_RAISE: {
		AXUIElementRef app = AXUIElementCreateApplication(m.pid);
		if (app) {
			AXUIElementSetMessagingTimeout(app, 0.15f);
			AXUIElementSetAttributeValue(app, kAXFrontmostAttribute, kCFBooleanTrue);
			CFRelease(app);
		}
		AXUIElementSetAttributeValue(win, kAXMainAttribute, kCFBooleanTrue);
		AXUIElementPerformAction(win, kAXRaiseAction);
		break;
	}
	case HOSTWIN_OP_CLOSE: {
		CFTypeRef btn = NULL;
		if (AXUIElementCopyAttributeValue(win, kAXCloseButtonAttribute, &btn) == kAXErrorSuccess && btn) {
			AXUIElementPerformAction((AXUIElementRef)btn, kAXPressAction);
			CFRelease(btn);
		}
		break;
	}
	}
	CFRelease(win);
}

/* Queries AX titles for windows whose CGWindowName was empty (e.g. without Screen Recording). */
static void fill_ax_title(pid_t pid, CGWindowID wid, int bx, int by, int bw, int bh, char *dst, size_t dst_len)
{
	AXUIElementRef win = find_ax_window(pid, wid, bx, by, bw, bh);
	if (!win)
		return;
	CFTypeRef title_ref = NULL;
	if (AXUIElementCopyAttributeValue(win, kAXTitleAttribute, &title_ref) == kAXErrorSuccess && title_ref) {
		if (CFGetTypeID(title_ref) == CFStringGetTypeID()) {
			const char *s = [(__bridge NSString *)title_ref UTF8String];
			if (s && s[0])
				snprintf(dst, dst_len, "%s", s);
		}
		CFRelease(title_ref);
	}
	CFRelease(win);
}

static void poll_windows(void)
{
	@autoreleasepool {
		bool trusted = AXIsProcessTrusted();
		CFArrayRef arr = CGWindowListCopyWindowInfo(
			kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
		if (!arr)
			return;

		NSRunningApplication *front = [NSWorkspace sharedWorkspace].frontmostApplication;
		pid_t front_pid = front ? front.processIdentifier : 0;
		bool front_is_host = front_pid > 0 && front_pid != hw.self_pid;
		bool marked_focus = false;

		struct hostwin_info list[HOSTWIN_MAX];
		struct tracked_meta meta[HOSTWIN_MAX];
		unsigned n = 0;

		CFIndex total = CFArrayGetCount(arr);
		for (CFIndex i = 0; i < total && n < HOSTWIN_MAX; i++) {
			NSDictionary *d = (__bridge NSDictionary *)CFArrayGetValueAtIndex(arr, i);
			if (![d isKindOfClass:[NSDictionary class]])
				continue;
			pid_t pid = (pid_t)[d[(id)kCGWindowOwnerPID] intValue];
			if (pid <= 0 || pid == hw.self_pid)
				continue;
			int layer = [d[(id)kCGWindowLayer] intValue];
			if (layer != 0)
				continue;
			double alpha = d[(id)kCGWindowAlpha] ? [d[(id)kCGWindowAlpha] doubleValue] : 1.0;
			if (alpha <= 0.01)
				continue;
			NSString *owner = d[(id)kCGWindowOwnerName];
			if (is_system_owner(owner))
				continue;
			NSDictionary *bdict = d[(id)kCGWindowBounds];
			CGRect bounds = CGRectZero;
			if (!bdict || !CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)bdict, &bounds))
				continue;
			int x = (int)llround(bounds.origin.x);
			int y = (int)llround(bounds.origin.y);
			int w = (int)llround(bounds.size.width);
			int h = (int)llround(bounds.size.height);
			if (w < 48 || h < 48)
				continue;
			uint32_t wid = [d[(id)kCGWindowNumber] unsignedIntValue];
			if (!wid)
				continue;

			struct hostwin_info *info = &list[n];
			memset(info, 0, sizeof *info);
			info->id = wid;
			info->x = x;
			info->y = y;
			info->w = w;
			info->h = h;

			NSString *wname = d[(id)kCGWindowName];
			if (wname && wname.length > 0) {
				snprintf(info->title, sizeof info->title, "%s", [wname UTF8String]);
			} else {
				if (trusted)
					fill_ax_title(pid, wid, x, y, w, h, info->title, sizeof info->title);
				if (!info->title[0] && owner)
					snprintf(info->title, sizeof info->title, "%s", [owner UTF8String]);
			}

			if (front_is_host && !marked_focus && pid == front_pid) {
				info->focused = true;
				marked_focus = true;
			}
			meta[n] = (struct tracked_meta){ wid, pid, x, y, w, h };
			n++;
		}
		CFRelease(arr);

		bool changed = false;
		void (*wake_fn)(void *) = NULL;
		void *wake_arg = NULL;
		pthread_mutex_lock(&hw.lock);
		bool trust_changed = hw.trusted != trusted;
		hw.trusted = trusted;
		if (trust_changed || n != hw.count || (n > 0 && memcmp(list, hw.list, n * sizeof *list) != 0)) {
			if (n) {
				memcpy(hw.list, list, n * sizeof *list);
				memcpy(hw.meta, meta, n * sizeof *meta);
			}
			hw.count = n;
			hw.gen++;
			changed = true;
			wake_fn = hw.wake_fn;
			wake_arg = hw.wake_arg;
		}
		pthread_mutex_unlock(&hw.lock);
		if (changed && wake_fn)
			wake_fn(wake_arg);
	}
}

static void *worker_main(void *arg)
{
	(void)arg;
	for (;;) {
		struct queued_op batch[OP_QUEUE_CAP];
		unsigned nops = 0;

		pthread_mutex_lock(&hw.lock);
		if (hw.stop) {
			pthread_mutex_unlock(&hw.lock);
			break;
		}
		while (hw.op_count > 0 && nops < OP_QUEUE_CAP) {
			batch[nops++] = hw.ops[hw.op_head];
			hw.op_head = (hw.op_head + 1) % OP_QUEUE_CAP;
			hw.op_count--;
		}
		pthread_mutex_unlock(&hw.lock);

		for (unsigned k = 0; k < nops; k++)
			apply_op(&batch[k]);
		poll_windows();

		struct timespec ts;
		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_nsec += POLL_INTERVAL_MS * 1000000L;
		if (ts.tv_nsec >= 1000000000L) {
			ts.tv_sec += 1;
			ts.tv_nsec -= 1000000000L;
		}
		pthread_mutex_lock(&hw.lock);
		if (!hw.stop && hw.op_count == 0)
			pthread_cond_timedwait(&hw.cond, &hw.lock, &ts);
		pthread_mutex_unlock(&hw.lock);
	}
	return NULL;
}

bool hostwin_host_available(void *sdl_lib, void *sdl_window, char *why_not, size_t why_len)
{
	(void)sdl_lib;
	(void)sdl_window;
	if (![NSThread isMainThread] || !NSApp) {
		if (why_not && why_len)
			snprintf(why_not, why_len, "Reverse seamless mode needs a window");
		return false;
	}
	if (why_not && why_len)
		why_not[0] = '\0';
	return true;
}

bool hostwin_host_enable(void *sdl_lib, void *sdl_window, bool on, void (*wake_fn)(void *), void *wake_arg,
			 char *why_not, size_t why_len)
{
	(void)sdl_lib;
	(void)sdl_window;
	ensure_init();
	if (why_not && why_len)
		why_not[0] = '\0';

	if (!on) {
		pthread_mutex_lock(&hw.lock);
		if (hw.running) {
			hw.stop = true;
			pthread_cond_signal(&hw.cond);
			pthread_mutex_unlock(&hw.lock);
			pthread_join(hw.thread, NULL);
			pthread_mutex_lock(&hw.lock);
			hw.running = false;
			hw.stop = false;
		}
		hw.count = 0;
		hw.op_head = hw.op_count = 0;
		hw.gen++;
		hw.wake_fn = NULL;
		hw.wake_arg = NULL;
		pthread_mutex_unlock(&hw.lock);
		return true;
	}

	bool trusted = AXIsProcessTrusted();
	if (!trusted && !hw.prompted_ax) {
		hw.prompted_ax = true;
		NSDictionary *opts = @{ (__bridge id)kAXTrustedCheckOptionPrompt: @YES };
		trusted = AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
	}
	pthread_mutex_lock(&hw.lock);
	hw.trusted = trusted;
	hw.wake_fn = wake_fn;
	hw.wake_arg = wake_arg;
	if (!hw.running) {
		hw.stop = false;
		if (pthread_create(&hw.thread, NULL, worker_main, NULL) == 0) {
			hw.running = true;
		} else {
			pthread_mutex_unlock(&hw.lock);
			if (why_not && why_len)
				snprintf(why_not, why_len, "Could not start the host window thread");
			return false;
		}
	}
	pthread_mutex_unlock(&hw.lock);
	if (!trusted && why_not && why_len)
		snprintf(why_not, why_len,
			 "Grant Accessibility access to Blue in System Settings > Privacy & Security > Accessibility "
			 "to move, resize and close host windows");
	return true;
}

bool hostwin_host_trusted(void)
{
	if (!hw.initialized)
		return AXIsProcessTrusted();
	pthread_mutex_lock(&hw.lock);
	bool running = hw.running;
	bool t = hw.trusted;
	pthread_mutex_unlock(&hw.lock);
	return running ? t : AXIsProcessTrusted();
}

bool hostwin_host_request_permission(void)
{
	@autoreleasepool {
		ensure_init();
		hw.prompted_ax = true;
		NSDictionary *opts = @{ (__bridge id)kAXTrustedCheckOptionPrompt: @YES };
		bool trusted = AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
		pthread_mutex_lock(&hw.lock);
		hw.trusted = trusted;
		pthread_mutex_unlock(&hw.lock);
		if (!trusted) {
			NSURL *url = [NSURL URLWithString:
				@"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"];
			if (url)
				[[NSWorkspace sharedWorkspace] openURL:url];
		}
		return trusted;
	}
}

unsigned hostwin_host_snapshot(struct hostwin_info *out, unsigned max, uint64_t *gen)
{
	if (!hw.initialized) {
		if (gen)
			*gen = 0;
		return 0;
	}
	pthread_mutex_lock(&hw.lock);
	unsigned n = hw.count < max ? hw.count : max;
	if (n && out)
		memcpy(out, hw.list, n * sizeof *out);
	if (gen)
		*gen = hw.gen;
	pthread_mutex_unlock(&hw.lock);
	return n;
}

void hostwin_host_op(enum hostwin_op_kind kind, uint64_t id, int x, int y, int w, int h)
{
	if (!hw.initialized || !id)
		return;
	pthread_mutex_lock(&hw.lock);
	if (hw.running) {
		/* Coalesce consecutive SET_BOUNDS for the same window */
		if (kind == HOSTWIN_OP_SET_BOUNDS && hw.op_count > 0) {
			unsigned last = (hw.op_head + hw.op_count - 1) % OP_QUEUE_CAP;
			if (hw.ops[last].kind == HOSTWIN_OP_SET_BOUNDS && hw.ops[last].id == id) {
				hw.ops[last].x = x;
				hw.ops[last].y = y;
				hw.ops[last].w = w;
				hw.ops[last].h = h;
				pthread_cond_signal(&hw.cond);
				pthread_mutex_unlock(&hw.lock);
				return;
			}
		}
		if (hw.op_count < OP_QUEUE_CAP) {
			unsigned idx = (hw.op_head + hw.op_count++) % OP_QUEUE_CAP;
			hw.ops[idx] = (struct queued_op){ kind, id, x, y, w, h };
			pthread_cond_signal(&hw.cond);
		}
	}
	pthread_mutex_unlock(&hw.lock);
}

void hostwin_host_shutdown(void)
{
	if (!hw.initialized)
		return;
	hostwin_host_enable(NULL, NULL, false, NULL, NULL, NULL, 0);
}
