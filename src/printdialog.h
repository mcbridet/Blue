/*
 * The host's own print dialog, for a PDF the virtual printer has made (printer.h): on macOS AppKit's print panel
 * (PDFKit's print operation: the printers the host knows, copies and pages, Save as PDF, Preview), as a sheet on
 * Blue's window (printdialog_mac.m); elsewhere there is none (printdialog.c), and the PDF is opened in the host's
 * viewer instead. Both are the window's thread's, and neither it nor the machine waits for the dialog.
 */
#ifndef BLUE_PRINTDIALOG_H
#define BLUE_PRINTDIALOG_H

#include <stdbool.h>

/* Whether the host has a print dialog to show */
bool printdialog_available(void);

/*
 * Shows the dialog for the PDF `pdf`, named `title`; `done(arg)` is called, on the window's thread, once it's over
 * (printed or cancelled). False if it can't be shown (no dialog, or the file isn't a PDF): `done` isn't called then.
 */
bool printdialog_show(const char *pdf, const char *title, void (*done)(void *), void *arg);

/*
 * An alert with `text` (an OK button), as a sheet on the window, for what the user would otherwise not see (a job that
 * couldn't be made into a PDF); `done(arg)` once it's closed. False if it can't be shown.
 */
bool printdialog_notice(const char *text, void (*done)(void *), void *arg);

#endif
