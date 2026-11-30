/* The host's file chooser on macOS (see chooser.h): an NSOpenPanel or NSSavePanel, shown without waiting for it */
#import <AppKit/AppKit.h>

#include <stdlib.h>
#include <string.h>

#include "chooser.h"

struct chooser *chooser_open(const struct chooser_request *rq, void (*wake)(void *), void *arg)
{
	if (![NSThread isMainThread] || !NSApp)
		return NULL;
	NSSavePanel *panel = rq->kind == CHOOSER_SAVE ? [NSSavePanel savePanel] : [NSOpenPanel openPanel];
	struct chooser *c = panel ? chooser_new(wake, arg, (__bridge void *)panel) : NULL;
	if (!c)
		return NULL;
	if (rq->kind != CHOOSER_SAVE) {
		NSOpenPanel *open = (NSOpenPanel *)panel;
		open.canChooseFiles = rq->kind == CHOOSER_FILE;
		open.canChooseDirectories = rq->kind == CHOOSER_FOLDER;
		open.allowsMultipleSelection = NO;
	} else {
		panel.canCreateDirectories = YES;
		if (rq->name)
			panel.nameFieldStringValue = [NSString stringWithUTF8String:rq->name] ?: @"";
	}
	panel.message = [NSString stringWithUTF8String:rq->message] ?: @"";
	if (rq->button)
		panel.prompt = [NSString stringWithUTF8String:rq->button] ?: @"Choose";
	/* (the window's thread goes on; SDL's event loop, which it runs, runs the panel's too) */
	[panel beginWithCompletionHandler:^(NSModalResponse response) {
		NSURL *url = response == NSModalResponseOK ? panel.URL : nil;
		char *path = url.isFileURL ? strdup(url.fileSystemRepresentation) : NULL;
		chooser_done(c, path ? CHOOSER_CHOSEN : CHOOSER_CANCELLED, path);
	}];
	return c;
}

void chooser_cancel_panel(void *panel)
{
	[(__bridge NSSavePanel *)panel cancel:nil];
}
