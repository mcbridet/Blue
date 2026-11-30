/* The host's print dialog on macOS (see printdialog.h): PDFKit's print operation, as a sheet on Blue's window */
#import <AppKit/AppKit.h>
#import <PDFKit/PDFKit.h>

#include "printdialog.h"

/* What a dialog that's up remembers: its document, and whom to tell when it's over */
@interface BluePrint : NSObject
@property(strong) PDFDocument *document;
@property(strong) NSPrintOperation *operation;
@property(assign) void (*done)(void *);
@property(assign) void *arg;
- (void)finished;
@end

@implementation BluePrint
- (void)finished
{
	void (*done)(void *) = self.done;
	void *arg = self.arg;
	self.done = NULL;
	if (done)
		done(arg);
}

- (void)printOperationDidRun:(NSPrintOperation *)operation success:(BOOL)success contextInfo:(void *)context
{
	(void)operation;
	(void)success;
	BluePrint *self_again = (BluePrint *)CFBridgingRelease(context);
	[self_again finished];
}
@end

bool printdialog_available(void)
{
	return NSClassFromString(@"PDFDocument") != nil;
}

/* The window the sheet hangs from: the one Blue has in front, else any that's on the screen */
static NSWindow *front_window(void)
{
	NSWindow *w = NSApp.keyWindow ?: NSApp.mainWindow;
	if (w)
		return w;
	for (NSWindow *candidate in NSApp.windows)
		if (candidate.visible && !candidate.miniaturized)
			return candidate;
	return nil;
}

bool printdialog_show(const char *pdf, const char *title, void (*done)(void *), void *arg)
{
	if (![NSThread isMainThread] || !NSApp || !printdialog_available())
		return false;
	NSURL *url = [NSURL fileURLWithFileSystemRepresentation:pdf isDirectory:NO relativeToURL:nil];
	PDFDocument *document = url ? [[PDFDocument alloc] initWithURL:url] : nil;
	if (!document || document.pageCount == 0)
		return false;
	NSPrintInfo *info = [[NSPrintInfo sharedPrintInfo] copy];
	NSPrintOperation *operation = [document printOperationForPrintInfo:info scalingMode:kPDFPrintPageScaleDownToFit autoRotate:YES];
	if (!operation)
		return false;
	operation.jobTitle = title && title[0] ? ([NSString stringWithUTF8String:title] ?: @"Print") : @"Print";
	operation.showsPrintPanel = YES;
	operation.showsProgressPanel = YES;
	BluePrint *print = [[BluePrint alloc] init];
	print.document = document;
	print.operation = operation;
	print.done = done;
	print.arg = arg;
	if (@available(macOS 14.0, *)) {
		[NSApp activate];
	} else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
		[NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
	}
	NSWindow *window = front_window();
	if (window) {
		[operation runOperationModalForWindow:window delegate:print
					 didRunSelector:@selector(printOperationDidRun:success:contextInfo:)
					    contextInfo:(void *)CFBridgingRetain(print)];
	} else {
		/* (no window to hang it from: the panel on its own, once this call is over) */
		dispatch_async(dispatch_get_main_queue(), ^{
			[print.operation runOperation];
			[print finished];
		});
	}
	return true;
}

bool printdialog_notice(const char *text, void (*done)(void *), void *arg)
{
	if (![NSThread isMainThread] || !NSApp)
		return false;
	NSAlert *alert = [[NSAlert alloc] init];
	alert.messageText = @"Printing";
	alert.informativeText = [NSString stringWithUTF8String:text] ?: @"A job couldn't be printed.";
	[alert addButtonWithTitle:@"OK"];
	if (@available(macOS 14.0, *)) {
		[NSApp activate];
	} else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
		[NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
	}
	NSWindow *window = front_window();
	if (window) {
		[alert beginSheetModalForWindow:window completionHandler:^(NSModalResponse response) {
			(void)response;
			if (done)
				done(arg);
		}];
	} else {
		dispatch_async(dispatch_get_main_queue(), ^{
			[alert runModal];
			if (done)
				done(arg);
		});
	}
	return true;
}
