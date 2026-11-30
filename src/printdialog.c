#include "printdialog.h"

#ifndef __APPLE__
bool printdialog_available(void)
{
	return false;
}

bool printdialog_show(const char *pdf, const char *title, void (*done)(void *), void *arg)
{
	(void)pdf;
	(void)title;
	(void)done;
	(void)arg;
	return false;
}

bool printdialog_notice(const char *text, void (*done)(void *), void *arg)
{
	(void)text;
	(void)done;
	(void)arg;
	return false;
}
#endif
