/*
 * The Mac's virtual printer (printer.c) without a network: a job as the guest's LPR stream gives it, kept in a
 * folder as PostScript, made into a PDF by a converter (a stand-in script for Ghostscript), and opened by a
 * stand-in for the host's viewer. What it does without Ghostscript, with one that fails, with a job given up, and with
 * titles that aren't fit for file names.
 */
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/printer.h"
#include "test.h"

static char root[512];

static void write_file(const char *path, const char *text, bool executable)
{
	FILE *f = fopen(path, "w");
	CHECK(f != NULL);
	if (!f)
		return;
	fputs(text, f);
	fclose(f);
	if (executable)
		chmod(path, 0755);
}

static size_t put(uint8_t *out, size_t at, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf((char *)out + at, 1024, fmt, ap);
	va_end(ap);
	return at + (size_t)n;
}

static const char ps_page[] = "%!PS-Adobe-3.0\n%%Title: Hello\n/Helvetica findfont 24 scalefont setfont\n72 700 moveto (Hello) show\nshowpage\n";

/* A job as the guest's stream has it: control file first, one data file (or `files` of them) */
static size_t job_stream(uint8_t *out, const char *title, unsigned files)
{
	char control[600];
	int c = snprintf(control, sizeof control, "Hmac\nPme\nJ%s\n", title);
	for (unsigned k = 0; k < files; k++)
		c += snprintf(control + c, sizeof control - (size_t)c, "fdfA00%umac\nUdfA00%umac\n", k + 1, k + 1);
	size_t at = put(out, 0, "\002" PRINTER_QUEUE "\n");
	at = put(out, at, "\002%d cfA001mac\n", c);
	memcpy(out + at, control, (size_t)c);
	at += (size_t)c;
	out[at++] = 0;
	for (unsigned k = 0; k < files; k++) {
		at = put(out, at, "\003%zu dfA00%umac\n", sizeof ps_page - 1, k + 1);
		memcpy(out + at, ps_page, sizeof ps_page - 1);
		at += sizeof ps_page - 1;
		out[at++] = 0;
	}
	return at;
}

static void new_printer(struct printer *p, const char *sub)
{
	char folder[600];
	snprintf(folder, sizeof folder, "%s/%s", root, sub);
	mkdir(folder, 0755);
	printer_init(p);
	snprintf(p->folder, sizeof p->folder, "%s", folder);
	p->on = true;                           /* (no network: the stream is fed in by hand) */
	p->open_pdf = false;
	p->quiet = true;
}

static void send_job(struct printer *p, const char *title, unsigned files)
{
	static uint8_t stream[8192];
	size_t len = job_stream(stream, title, files);
	CHECK(printer_receive(p, stream, len) == (ssize_t)len);
}

/* The files of a folder that aren't hidden, the names that end as `suffix` do: how many, and the first's path */
static unsigned files_in(const char *folder, const char *suffix, char *first, size_t size)
{
	DIR *d = opendir(folder);
	unsigned n = 0;
	struct dirent *e;
	while (d && (e = readdir(d))) {
		size_t len = strlen(e->d_name), s = strlen(suffix);
		if (e->d_name[0] != '.' && len >= s && !strcmp(e->d_name + len - s, suffix)) {
			if (!n && first)
				snprintf(first, size, "%s/%s", folder, e->d_name);
			n++;
		}
	}
	if (d)
		closedir(d);
	return n;
}

static unsigned hidden_in(const char *folder)
{
	DIR *d = opendir(folder);
	unsigned n = 0;
	struct dirent *e;
	while (d && (e = readdir(d)))
		if (e->d_name[0] == '.' && strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
			n++;
	if (d)
		closedir(d);
	return n;
}

static void read_file(const char *path, char *out, size_t size)
{
	FILE *f = fopen(path, "r");
	size_t n = f ? fread(out, 1, size - 1, f) : 0;
	out[n] = '\0';
	if (f)
		fclose(f);
}

/* Waits for the converter that's running to be done, and looked at */
static void settle(struct printer *p)
{
	for (unsigned k = 0; k < 500; k++) {
		printer_poll(p);
		bool busy = false;
		for (unsigned j = 0; j < PRINTER_JOBS; j++)
			busy |= p->job[j].state == PJOB_CONVERTING;
		if (!busy)
			return;
		usleep(10000);
	}
}

static const struct printer_job *last(const struct printer *p)
{
	return &p->job[(p->count - 1) % PRINTER_JOBS];
}

static void test_converted(void)
{
	char script[600], opened[600], text[512], path[700];
	static struct printer p;
	snprintf(script, sizeof script, "%s/fakegs", root);
	write_file(script, "#!/bin/sh\nfor a in \"$@\"; do case \"$a\" in -sOutputFile=*) out=\"${a#-sOutputFile=}\";; esac; done\n"
			   "printf '%%PDF-1.4 stand-in\\n' > \"$out\"\n", true);
	snprintf(opened, sizeof opened, "%s/opened.txt", root);
	char viewer[600];
	snprintf(viewer, sizeof viewer, "%s/fakeopen", root);
	char body[700];
	snprintf(body, sizeof body, "#!/bin/sh\necho \"$1\" >> %s\n", opened);
	write_file(viewer, body, true);

	new_printer(&p, "converted");
	snprintf(p.converter, sizeof p.converter, "%s", script);
	snprintf(p.opener, sizeof p.opener, "%s", viewer);
	p.open_pdf = true;
	send_job(&p, "Test Page", 1);
	CHECK_EQ(p.count, 1);
	CHECK(!strcmp(last(&p)->title, "Test Page") && last(&p)->bytes == sizeof ps_page - 1);
	CHECK(last(&p)->state == PJOB_CONVERTING || last(&p)->state == PJOB_READY);
	settle(&p);
	CHECK_EQ(last(&p)->state, PJOB_READY);
	/* the PostScript is kept as it came, named by date, time and title; the PDF beside it, opened once */
	CHECK_EQ(files_in(p.folder, ".ps", path, sizeof path), 1);
	CHECK(strstr(path, " Test Page.ps") != NULL);
	read_file(path, text, sizeof text);
	CHECK(!strcmp(text, ps_page));
	CHECK(!strcmp(path, last(&p)->ps));
	CHECK_EQ(files_in(p.folder, ".pdf", path, sizeof path), 1);
	read_file(path, text, sizeof text);
	CHECK(!strncmp(text, "%PDF-1.4", 8) && !strcmp(path, last(&p)->pdf));
	CHECK_EQ(hidden_in(p.folder), 0);               /* (nothing left over from the job's coming) */
	CHECK_EQ(files_in(p.folder, ".log", NULL, 0), 0);
	for (unsigned k = 0; k < 200 && access(opened, F_OK) != 0; k++)
		usleep(10000);
	read_file(opened, text, sizeof text);
	CHECK(strstr(text, last(&p)->pdf) != NULL);
	CHECK(strstr(p.status, "10.0.2.5") && strstr(p.status, "\"blue\"") && strstr(p.status, "a PDF"));

	/* the same title in the same second doesn't write over it */
	send_job(&p, "Test Page", 1);
	settle(&p);
	CHECK_EQ(files_in(p.folder, ".ps", NULL, 0), 2);
	CHECK_EQ(files_in(p.folder, ".pdf", NULL, 0), 2);

	/* two data files are two documents */
	new_printer(&p, "two");
	snprintf(p.converter, sizeof p.converter, "%s", script);
	send_job(&p, "Pair", 2);
	settle(&p);
	CHECK_EQ(p.count, 2);
	CHECK_EQ(files_in(p.folder, ".ps", NULL, 0), 2);
	CHECK_EQ(files_in(p.folder, ".pdf", NULL, 0), 2);
	CHECK(strstr(p.job[0].ps, "Pair.ps") && strstr(p.job[1].ps, "Pair (2).ps"));
}

static struct {
	unsigned calls;
	bool take;
	char pdf[700], title[100];
} dialog;

static bool dialog_show(void *ctx, const char *pdf, const char *title)
{
	(void)ctx;
	dialog.calls++;
	snprintf(dialog.pdf, sizeof dialog.pdf, "%s", pdf);
	snprintf(dialog.title, sizeof dialog.title, "%s", title);
	return dialog.take;
}

/* The same conversion queue, with serial ImageWriter data instead of LPR. */
static void test_imagewriter(void)
{
	struct imagewriter iw = { 0 };
	/* Traffic before the driver's ID request doesn't start a job. */
	CHECK(!imagewriter_send(&iw, 0x81) && !iw.receiving && !iw.len);
	CHECK(!imagewriter_send(&iw, 27) && imagewriter_send(&iw, '?'));
	for (const char *s = "IW10F\r"; *s; s++)
		CHECK_EQ(imagewriter_recv(&iw), *s);
	CHECK_EQ(imagewriter_recv(&iw), -1);
	/* Two short synthetic forms, with ESC '?' inside a graphics block.
	 * Faster doubles the pins, Best interleaves two passes. */
	static const char stream[] = "\r\033H1584\033H1872\033O\033f\033T72\n\033T18\033r\n\033f\n"
		"\033N\033F0007\033K0\033G0004\001\200\033?\r"
		"\033T99\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\033T90\n"
		"\033T72\n\033P\033F0014\033G0002\001\200\r\033T01\n\033F0014\033G0002\200\001\r"
		"\033T99\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\033T89\n"
		"\033T24\033E\033<\033\"\033o\0 ";
	for (size_t k = 0; k < sizeof stream - 1; k++)
		CHECK(!imagewriter_send(&iw, (uint8_t)stream[k]));
	CHECK_EQ(imagewriter_recv(&iw), -1);
	static struct printer p;
	new_printer(&p, "imagewriter");
	p.on = false;   /* the serial printer works without a network */
	snprintf(p.converter, sizeof p.converter, "%s/fakegs", root);
	CHECK(printer_imagewriter(&p, &iw));
	CHECK_EQ(p.count, 1);
	settle(&p);
	if (p.count) {
		char ps[2048];
		CHECK_EQ(last(&p)->state, PJOB_READY);
		read_file(last(&p)->ps, ps, sizeof ps);
		CHECK(strstr(ps, "14 72 translate 2 1 scale 16 4 true") && strstr(ps, "c0000003"));
		CHECK(strstr(ps, "14 72 translate 1 1 scale 16 2 true") && strstr(ps, "80000002"));
		CHECK(strstr(ps, "14 73 translate 1 1 scale 16 2 true") && strstr(ps, "00028000"));
		CHECK(strstr(ps, "%%Pages: 2\n%%EOF"));
	}
	/* Don't present a partial print after an aborted job, a short band,
	 * invalid numbers, or text from Draft mode. */
	iw.len -= 3;
	CHECK(!printer_imagewriter(&p, &iw));
	static const char *const bad[] = { "\033H1584\033H1872\033N\033G0003xx", "\033H0x00", "\033q\017text" };
	for (size_t k = 0; k < sizeof bad / sizeof bad[0]; k++) {
		iw.len = 0;
		for (const char *s = bad[k]; *s; s++)
			imagewriter_send(&iw, (uint8_t)*s);
		CHECK(!printer_imagewriter(&p, &iw));
	}
	CHECK_EQ(files_in(p.folder, ".ps", NULL, 0), 1);
	CHECK_EQ(files_in(p.folder, ".pdf", NULL, 0), 1);
	imagewriter_reset(&iw);
	CHECK(!iw.bytes && !iw.len && !iw.receiving);
	printer_stop(&p);
}

/* A PDF that's made goes to the host's print dialog first; the viewer only where there's none (or it doesn't take it) */
static void test_dialog(void)
{
	static struct printer p;
	char script[600], viewer[600], opened[600], body[700];
	snprintf(script, sizeof script, "%s/fakegs", root);
	snprintf(viewer, sizeof viewer, "%s/fakeopen2", root);
	snprintf(opened, sizeof opened, "%s/opened2.txt", root);
	snprintf(body, sizeof body, "#!/bin/sh\necho \"$1\" >> %s\n", opened);
	write_file(viewer, body, true);

	new_printer(&p, "dialog");
	snprintf(p.converter, sizeof p.converter, "%s", script);
	snprintf(p.opener, sizeof p.opener, "%s", viewer);
	p.open_pdf = true;
	p.show = dialog_show;
	p.dialog = true;
	dialog.take = true;
	send_job(&p, "Hook", 1);
	settle(&p);
	CHECK_EQ(last(&p)->state, PJOB_READY);
	CHECK_EQ(dialog.calls, 1);
	CHECK(!strcmp(dialog.pdf, last(&p)->pdf) && !strcmp(dialog.title, "Hook"));
	CHECK(strstr(p.status, "print dialog") != NULL);
	usleep(300000);
	CHECK(access(opened, F_OK) != 0);               /* (the dialog took it: no viewer) */

	dialog.take = false;                            /* a host with no dialog: the viewer, as before */
	send_job(&p, "Viewer", 1);
	settle(&p);
	CHECK_EQ(dialog.calls, 2);
	for (unsigned k = 0; k < 200 && access(opened, F_OK) != 0; k++)
		usleep(10000);
	CHECK(access(opened, F_OK) == 0);

	p.show = NULL;                                  /* no hook at all */
	p.dialog = false;
	send_job(&p, "Plain", 1);
	settle(&p);
	CHECK_EQ(dialog.calls, 2);
	CHECK(strstr(p.status, "opened for you to print") != NULL);
}

static void test_without_converter(void)
{
	static struct printer p;
	new_printer(&p, "plain");
	p.converter[0] = '\0';
	send_job(&p, "No Gs", 1);
	CHECK_EQ(last(&p)->state, PJOB_RECEIVED);
	CHECK(strstr(last(&p)->why, "Ghostscript") != NULL && !last(&p)->pdf[0]);
	CHECK_EQ(files_in(p.folder, ".ps", NULL, 0), 1);
	CHECK_EQ(files_in(p.folder, ".pdf", NULL, 0), 0);
	CHECK(strstr(p.status, "PostScript files") && strstr(p.status, "ghostscript"));
	printer_poll(&p);                       /* (nothing to look at) */
	CHECK_EQ(last(&p)->state, PJOB_RECEIVED);
}

static void test_failing_converter(void)
{
	static struct printer p;
	char script[600];
	snprintf(script, sizeof script, "%s/badgs", root);
	write_file(script, "#!/bin/sh\necho 'Error: /undefined in blobs' >&2\nexit 1\n", true);
	new_printer(&p, "failing");
	snprintf(p.converter, sizeof p.converter, "%s", script);
	send_job(&p, "Broken", 1);
	settle(&p);
	CHECK_EQ(last(&p)->state, PJOB_FAILED);
	CHECK(strstr(last(&p)->why, "undefined in blobs") != NULL);
	CHECK_EQ(files_in(p.folder, ".ps", NULL, 0), 1);        /* (the PostScript is kept) */
	CHECK_EQ(files_in(p.folder, ".pdf", NULL, 0), 0);
	/* one that can't be run */
	snprintf(p.converter, sizeof p.converter, "%s/not-there", root);
	send_job(&p, "Nowhere", 1);
	CHECK_EQ(last(&p)->state, PJOB_FAILED);
	CHECK(strstr(last(&p)->why, "wouldn't start") != NULL);
}

static void test_abandoned_and_titles(void)
{
	static struct printer p;
	new_printer(&p, "abandoned");
	/* a job that's given up between its files (the client's abort): nothing is left of it */
	const uint8_t one[] = "\002blue\n\003 4 dfA1mac\nabcd";
	CHECK(printer_receive(&p, one, sizeof one - 1) == (ssize_t)sizeof one - 1);
	CHECK_EQ(hidden_in(p.folder), 1);               /* (what's come, in a hidden file) */
	const uint8_t end[] = { 0, 1, '\n' };
	printer_receive(&p, end, sizeof end);
	CHECK_EQ(hidden_in(p.folder), 0);
	CHECK_EQ(p.count, 0);
	CHECK_EQ(files_in(p.folder, ".ps", NULL, 0), 0);
	/* one cut off in the middle of a file, and the printer taken off the network: no file is left either */
	const uint8_t half[] = "\002blue\n\003 500 dfA1mac\nhalf of the page";
	CHECK(printer_receive(&p, half, sizeof half - 1) == (ssize_t)sizeof half - 1);
	CHECK_EQ(hidden_in(p.folder), 1);
	printer_stop(&p);
	CHECK_EQ(hidden_in(p.folder), 0);
	CHECK(!p.on && strstr(p.status, "isn't on"));
	new_printer(&p, "abandoned");

	/* titles that aren't fit for a file name are made fit; none is "Untitled" */
	p.converter[0] = '\0';
	send_job(&p, "Re: a/b \xE9 \x01 report", 1);
	char path[700];
	CHECK_EQ(files_in(p.folder, ".ps", path, sizeof path), 1);
	CHECK(strstr(strrchr(path, '/'), "Re_ a_b _ _ report.ps") != NULL);
	new_printer(&p, "untitled");
	p.converter[0] = '\0';
	send_job(&p, "", 1);
	CHECK(strstr(last(&p)->ps, " Untitled.ps") != NULL);
	new_printer(&p, "dots");
	p.converter[0] = '\0';
	send_job(&p, "..hidden..", 1);
	CHECK(strstr(strrchr(last(&p)->ps, '/'), " hidden.ps") != NULL && files_in(p.folder, ".ps", NULL, 0) == 1);
	CHECK_EQ(hidden_in(p.folder), 0);
}

static void test_find_converter(void)
{
	char dir[600], gs[608], found[608];
	snprintf(dir, sizeof dir, "%s/bin", root);
	mkdir(dir, 0755);
	snprintf(gs, sizeof gs, "%s/gs", dir);
	write_file(gs, "#!/bin/sh\nexit 0\n", true);
	char *saved = getenv("PATH");
	char *old = saved ? strdup(saved) : NULL;
	char path[700];
	snprintf(path, sizeof path, "/nonexistent:%s:/usr/bin", dir);
	setenv("PATH", path, 1);
	CHECK(printer_find_host_converter(found, sizeof found) && !strcmp(found, gs));
	if (old) {
		setenv("PATH", old, 1);
		free(old);
	}
}

static void make_dirs(const char *path)
{
	char dir[700];
	snprintf(dir, sizeof dir, "%s", path);
	for (char *c = dir + 1; *c; c++)
		if (*c == '/') {
			*c = '\0';
			mkdir(dir, 0755);
			*c = '/';
		}
	mkdir(dir, 0755);
}

/* The Ghostscript Blue carries is found beside its executable (Blue.app's Resources, an AppImage's libexec), and the host's after it */
static void test_bundled(void)
{
	char exe[700], gs[700], found[700], expect[PATH_MAX], real[PATH_MAX];       /* (realpath's buffers: PATH_MAX, as glibc's fortify wants) */
	/* Blue.app */
	snprintf(exe, sizeof exe, "%s/app/Contents/MacOS", root);
	make_dirs(exe);
	snprintf(gs, sizeof gs, "%s/app/Contents/Resources/ghostscript", root);
	make_dirs(gs);
	snprintf(exe, sizeof exe, "%s/app/Contents/MacOS/blue", root);
	write_file(exe, "", true);
	snprintf(gs, sizeof gs, "%s/app/Contents/Resources/ghostscript/gs", root);
	write_file(gs, "#!/bin/sh\nexit 0\n", true);
	CHECK(printer_bundled_converter(exe, found, sizeof found));
	CHECK(realpath(gs, expect) && !strcmp(found, expect));
	/* an AppImage */
	snprintf(gs, sizeof gs, "%s/ai/usr/bin", root);
	make_dirs(gs);
	snprintf(gs, sizeof gs, "%s/ai/usr/libexec/blue/ghostscript", root);
	make_dirs(gs);
	snprintf(exe, sizeof exe, "%s/ai/usr/bin/blue", root);
	write_file(exe, "", true);
	snprintf(gs, sizeof gs, "%s/ai/usr/libexec/blue/ghostscript/gs", root);
	write_file(gs, "#!/bin/sh\nexit 0\n", true);
	CHECK(printer_bundled_converter(exe, found, sizeof found));
	CHECK(realpath(gs, real) && !strcmp(found, real));
	/* a build from source's (make ghostscript): beside the executable */
	snprintf(gs, sizeof gs, "%s/dev/ghostscript", root);
	make_dirs(gs);
	snprintf(exe, sizeof exe, "%s/dev/blue", root);
	write_file(exe, "", true);
	snprintf(gs, sizeof gs, "%s/dev/ghostscript/gs", root);
	write_file(gs, "#!/bin/sh\nexit 0\n", true);
	CHECK(printer_bundled_converter(exe, found, sizeof found));
	CHECK(realpath(gs, real) && !strcmp(found, real));
	/* one that carries none, or whose gs can't be run */
	snprintf(gs, sizeof gs, "%s/none/bin", root);
	make_dirs(gs);
	snprintf(exe, sizeof exe, "%s/none/bin/blue", root);
	write_file(exe, "", true);
	CHECK(!printer_bundled_converter(exe, found, sizeof found));
	snprintf(gs, sizeof gs, "%s/ai/usr/libexec/blue/ghostscript/gs", root);
	chmod(gs, 0644);
	CHECK(!printer_bundled_converter(exe, found, sizeof found));
	snprintf(exe, sizeof exe, "%s/ai/usr/bin/blue", root);
	CHECK(!printer_bundled_converter(exe, found, sizeof found));
	CHECK(!printer_bundled_converter("blue", found, sizeof found));      /* (no directory to look beside) */
}

/* BLUE_GHOSTSCRIPT names the Ghostscript to use (or none, if it's not a program); a PostScript file made into a PDF, now; --version's line */
static void test_override(void)
{
	char script[600], bad[600], missing[600], found[700], pdf[700], ps[700], err[400], about[400], versions[600];
	snprintf(script, sizeof script, "%s/fakegs", root);
	snprintf(bad, sizeof bad, "%s/badgs", root);
	snprintf(missing, sizeof missing, "%s/not-a-gs", root);
	snprintf(versions, sizeof versions, "%s/versiongs", root);
	write_file(versions, "#!/bin/sh\nif [ \"$1\" = --version ]; then echo 10.99.1; fi\n", true);
	setenv("BLUE_GHOSTSCRIPT", script, 1);
	CHECK(printer_find_converter(found, sizeof found) && !strcmp(found, script));
	setenv("BLUE_GHOSTSCRIPT", missing, 1);
	CHECK(!printer_find_converter(found, sizeof found));            /* (named, so no other is looked for) */
	setenv("BLUE_GHOSTSCRIPT", versions, 1);
	printer_converter_about(about, sizeof about);
	CHECK(strstr(about, "Ghostscript 10.99.1: ") == about && strstr(about, "versiongs") != NULL);
	setenv("BLUE_GHOSTSCRIPT", missing, 1);
	printer_converter_about(about, sizeof about);
	CHECK(strstr(about, "not found") != NULL);
	unsetenv("BLUE_GHOSTSCRIPT");

	snprintf(ps, sizeof ps, "%s/convert-me.ps", root);
	write_file(ps, ps_page, false);
	snprintf(pdf, sizeof pdf, "%s/convert-me.pdf", root);
	CHECK(printer_convert_file(script, ps, pdf, err, sizeof err));
	CHECK(access(pdf, F_OK) == 0);
	char log[800];
	snprintf(log, sizeof log, "%s.log", pdf);
	CHECK(access(log, F_OK) != 0);                                  /* (no log left over) */
	unlink(pdf);
	CHECK(!printer_convert_file(bad, ps, pdf, err, sizeof err));
	CHECK(strstr(err, "undefined in blobs") != NULL && access(pdf, F_OK) != 0);
	CHECK(!printer_convert_file(missing, ps, pdf, err, sizeof err));
	CHECK(strstr(err, "wouldn't start") != NULL);
}

static struct {
	unsigned calls;
	char text[800];
} notice;

static void notice_hook(void *ctx, const char *text)
{
	(void)ctx;
	notice.calls++;
	snprintf(notice.text, sizeof notice.text, "%s", text);
}

/* What can't be made into a PDF is said in the host's alert: no Ghostscript once, one that fails each time; and a Ghostscript that's
 * there by the next job is used without a restart */
static void test_notice(void)
{
	static struct printer p;
	char script[600], bad[600], missing[600];
	snprintf(script, sizeof script, "%s/fakegs", root);
	snprintf(bad, sizeof bad, "%s/badgs", root);
	snprintf(missing, sizeof missing, "%s/no-gs-here", root);
	new_printer(&p, "notice");
	p.notify = notice_hook;
	memset(&notice, 0, sizeof notice);
	send_job(&p, "No Gs", 1);                       /* (BLUE_GHOSTSCRIPT names nothing: there's no Ghostscript) */
	CHECK_EQ(notice.calls, 1);
	CHECK(strstr(notice.text, "No Gs") && strstr(notice.text, "no Ghostscript") && strstr(notice.text, last(&p)->ps) &&
	      strstr(notice.text, "make ghostscript"));
	send_job(&p, "Again", 1);
	CHECK_EQ(notice.calls, 1);                      /* (once is enough) */
	CHECK_EQ(last(&p)->state, PJOB_RECEIVED);

	setenv("BLUE_GHOSTSCRIPT", script, 1);         /* installed since: found when the next job comes */
	send_job(&p, "Now", 1);
	settle(&p);
	CHECK_EQ(last(&p)->state, PJOB_READY);
	CHECK(!strcmp(p.converter, script));
	CHECK_EQ(notice.calls, 1);

	snprintf(p.converter, sizeof p.converter, "%s", bad);     /* one that fails: said each time, with what it said */
	send_job(&p, "Bad", 1);
	settle(&p);
	CHECK_EQ(notice.calls, 2);
	CHECK(strstr(notice.text, "Bad") && strstr(notice.text, "undefined in blobs") && strstr(notice.text, last(&p)->ps));
	send_job(&p, "Bad Again", 1);
	settle(&p);
	CHECK_EQ(notice.calls, 3);
	snprintf(p.converter, sizeof p.converter, "%s", missing); /* ... or can't start */
	send_job(&p, "Nowhere", 1);
	CHECK_EQ(notice.calls, 4);
	CHECK(strstr(notice.text, "wouldn't start") != NULL);

	p.notify = NULL;                                /* (no alert to show: nothing is said, and nothing breaks) */
	send_job(&p, "Quiet", 1);
	CHECK_EQ(notice.calls, 4);
	setenv("BLUE_GHOSTSCRIPT", "/nonexistent/blue-test-gs", 1);
}

/* Removes what the tests made */
static void clean(void)
{
	char cmd[700];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
	if (system(cmd))
		fprintf(stderr, "printer: couldn't remove %s\n", root);
}

void test_printer(void)
{
	const char *tmp = getenv("TMPDIR");
	snprintf(root, sizeof root, "%s/blue-printer-XXXXXX", tmp && tmp[0] ? tmp : "/tmp");
	if (!mkdtemp(root)) {
		CHECK(!"mkdtemp");
		return;
	}
	setenv("BLUE_GHOSTSCRIPT", "/nonexistent/blue-test-gs", 1);     /* (the tests don't take the host's Ghostscript) */
	test_converted();
	test_imagewriter();
	test_dialog();
	test_without_converter();
	test_failing_converter();
	test_abandoned_and_titles();
	test_find_converter();
	test_bundled();
	test_override();
	setenv("BLUE_GHOSTSCRIPT", "/nonexistent/blue-test-gs", 1);
	test_notice();
	unsetenv("BLUE_GHOSTSCRIPT");
	clean();
}
