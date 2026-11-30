/*
 * The line printer daemon's side of RFC 1179 (lpr.c), fed a Mac OS desktop printer's job as the stream the guest's
 * connection gives it: a job whole or in pieces, the control file before or after the data, several data files, jobs
 * one after another, a job that's abandoned or cut off, and what's refused.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../src/lpr.h"
#include "test.h"

static struct {
	unsigned begun, ended, jobs, aborts;
	char name[LPR_FILES][LPR_NAME];
	uint64_t size[LPR_FILES];
	uint8_t data[LPR_FILES][4096];
	size_t len[LPR_FILES];
	struct lpr_job job;
	unsigned current;
} got;

static void file_begin(void *ctx, const char *name, uint64_t size)
{
	(void)ctx;
	if (got.begun < LPR_FILES) {
		snprintf(got.name[got.begun], LPR_NAME, "%s", name);
		got.size[got.begun] = size;
		got.len[got.begun] = 0;
	}
	got.current = got.begun++;
}

static void file_data(void *ctx, const uint8_t *bytes, size_t len)
{
	(void)ctx;
	if (got.current < LPR_FILES && got.len[got.current] + len <= sizeof got.data[0]) {
		memcpy(got.data[got.current] + got.len[got.current], bytes, len);
		got.len[got.current] += len;
	}
}

static void file_end(void *ctx)
{
	(void)ctx;
	got.ended++;
}

static void job_done(void *ctx, const struct lpr_job *job)
{
	(void)ctx;
	got.jobs++;
	got.job = *job;
}

static void job_abort(void *ctx)
{
	(void)ctx;
	got.aborts++;
}

static void fresh(struct lpr *l)
{
	memset(&got, 0, sizeof got);
	lpr_init(l, &(struct lpr_sink){ file_begin, file_data, file_end, job_done, job_abort, NULL });
}

/* Appends printf-style text to a stream; its new length */
static size_t put(uint8_t *out, size_t at, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf((char *)out + at, 1024, fmt, ap);
	va_end(ap);
	return at + (size_t)n;
}

static size_t put_bytes(uint8_t *out, size_t at, const void *p, size_t len)
{
	memcpy(out + at, p, len);
	return at + len;
}

/* A control file, as BSD's lpr writes one */
static size_t control_file(char *out, size_t size, const char *title, const char *file1, const char *file2)
{
	int n = snprintf(out, size, "Hmac\nPtmcbride\nJ%s\nCmac\nLtmcbride\n", title);
	n += snprintf(out + n, size - (size_t)n, "f%s\nU%s\nN%s\n", file1, file1, file1);
	if (file2)
		n += snprintf(out + n, size - (size_t)n, "f%s\nU%s\nN%s\n", file2, file2, file2);
	return (size_t)n;
}

/* One job's stream: the receive-job command, then a control file and a data file in the order asked */
static size_t job_stream(uint8_t *out, bool control_first, const char *queue, const char *title, const void *ps, size_t ps_len)
{
	char control[512];
	const size_t clen = control_file(control, sizeof control, title, "dfA001mac", NULL);
	size_t at = put(out, 0, "\002%s\n", queue);
	for (int pass = 0; pass < 2; pass++) {
		if ((pass == 0) == control_first) {
			at = put(out, at, "\002%zu cfA001mac\n", clen);
			at = put_bytes(out, at, control, clen);
		} else {
			at = put(out, at, "\003%zu dfA001mac\n", ps_len);
			at = put_bytes(out, at, ps, ps_len);
		}
		out[at++] = 0;
	}
	return at;
}

/* The stream, fed in pieces of `piece` bytes; how many answers there were, and whether every one was yes */
static size_t feed(struct lpr *l, const uint8_t *stream, size_t len, size_t piece, uint64_t now, bool *all_yes)
{
	size_t answers = 0;
	*all_yes = true;
	for (size_t at = 0; at < len; at += piece) {
		uint8_t reply[16];
		const size_t n = lpr_feed(l, stream + at, len - at < piece ? len - at : piece, now, reply, sizeof reply);
		for (size_t k = 0; k < n; k++)
			*all_yes &= reply[k] == 0;
		answers += n;
	}
	return answers;
}

static const char ps_page[] = "%!PS-Adobe-3.0\n%%Title: Test Page\n/Helvetica findfont 24 scalefont setfont\n72 700 moveto (Hello) show\nshowpage\n";

static void check_job(const char *title)
{
	CHECK_EQ(got.jobs, 1);
	CHECK_EQ(got.begun, 1);
	CHECK_EQ(got.ended, 1);
	CHECK(!strcmp(got.name[0], "dfA001mac"));
	CHECK_EQ(got.size[0], sizeof ps_page - 1);
	CHECK(got.len[0] == sizeof ps_page - 1 && !memcmp(got.data[0], ps_page, got.len[0]));
	CHECK(!strcmp(got.job.queue, "blue") && !strcmp(got.job.user, "tmcbride") && !strcmp(got.job.host, "mac") &&
	      !strcmp(got.job.title, title));
	CHECK(got.job.files == 1 && !strcmp(got.job.file[0], "dfA001mac"));
}

static void test_jobs(void)
{
	static struct lpr l;
	static uint8_t stream[8192];
	bool yes;
	/* a job, control file first (as BSD's lpr sends): five answers, all yes, however the stream is cut */
	const size_t pieces[] = { 4096, 1, 3, 7, 64 };
	for (unsigned k = 0; k < sizeof pieces / sizeof pieces[0]; k++) {
		fresh(&l);
		size_t len = job_stream(stream, true, "blue", "Test Page", ps_page, sizeof ps_page - 1);
		CHECK_EQ(feed(&l, stream, len, pieces[k], 1000, &yes), 5);
		CHECK(yes);
		check_job("Test Page");
		CHECK_EQ(l.jobs, 1);
	}
	/* the data file first: the job's whole when the control file is */
	fresh(&l);
	size_t len = job_stream(stream, false, "blue", "Data First", ps_page, sizeof ps_page - 1);
	CHECK_EQ(feed(&l, stream, len, 5, 1000, &yes), 5);
	CHECK(yes);
	check_job("Data First");
	/* and it's not whole before: the control file alone, or the data alone, isn't a job */
	fresh(&l);
	len = job_stream(stream, true, "blue", "Half", ps_page, sizeof ps_page - 1);
	CHECK_EQ(feed(&l, stream, len - 20, 1024, 1000, &yes), 4);      /* (short of the data file's last bytes) */
	CHECK_EQ(got.jobs, 0);
	/* one job after another on the stream (a connection after a connection) */
	fresh(&l);
	len = job_stream(stream, true, "blue", "One", ps_page, sizeof ps_page - 1);
	CHECK_EQ(feed(&l, stream, len, 1024, 1000, &yes), 5);
	CHECK_EQ(got.jobs, 1);
	len = job_stream(stream, false, "blue", "Two", ps_page, sizeof ps_page - 1);
	got.begun = got.ended = 0;
	CHECK_EQ(feed(&l, stream, len, 1024, 2000, &yes), 5);
	CHECK(yes);
	CHECK_EQ(got.jobs, 2);
	CHECK(!strcmp(got.job.title, "Two"));
	CHECK_EQ(l.jobs, 2);
	/* an empty data file is a file */
	fresh(&l);
	len = job_stream(stream, true, "blue", "Empty", "", 0);
	CHECK_EQ(feed(&l, stream, len, 1024, 1000, &yes), 5);
	CHECK(yes && got.jobs == 1 && got.len[0] == 0 && got.size[0] == 0);
}

static void test_files(void)
{
	static struct lpr l;
	static uint8_t stream[8192];
	bool yes;
	/* two data files named by the control file: whole only when both have come, whichever comes last */
	char control[512];
	const size_t clen = control_file(control, sizeof control, "Two Files", "dfA001mac", "dfB001mac");
	fresh(&l);
	size_t at = put(stream, 0, "\002blue\n");
	at = put(stream, at, "\002%zu cfA001mac\n", clen);
	at = put_bytes(stream, at, control, clen);
	stream[at++] = 0;
	at = put(stream, at, "\003%zu dfA001mac\n", (size_t)5);
	at = put_bytes(stream, at, "first", 5);
	stream[at++] = 0;
	CHECK_EQ(feed(&l, stream, at, 1024, 1000, &yes), 5);
	CHECK(yes && got.jobs == 0 && got.ended == 1);
	at = put(stream, 0, "\003%zu dfB001mac\n", (size_t)6);
	at = put_bytes(stream, at, "second", 6);
	stream[at++] = 0;
	CHECK_EQ(feed(&l, stream, at, 1024, 1001, &yes), 2);
	CHECK(yes && got.jobs == 1 && got.ended == 2);
	CHECK(got.job.files == 2 && !strcmp(got.job.file[0], "dfA001mac") && !strcmp(got.job.file[1], "dfB001mac"));
	CHECK(!strcmp(got.name[0], "dfA001mac") && !memcmp(got.data[0], "first", 5));
	CHECK(!strcmp(got.name[1], "dfB001mac") && !memcmp(got.data[1], "second", 6));

	/* a control file that names no file: what came is what's printed; "l" is a file to print too */
	fresh(&l);
	static const char bare[] = "Hmac\nPme\nJBare\nldfA9mac\n";
	at = put(stream, 0, "\002blue\n");
	at = put(stream, at, "\003%zu dfA9mac\n", (size_t)3);
	at = put_bytes(stream, at, "abc", 3);
	stream[at++] = 0;
	at = put(stream, at, "\002%zu cfA9mac\n", sizeof bare - 1);
	at = put_bytes(stream, at, bare, sizeof bare - 1);
	stream[at++] = 0;
	CHECK_EQ(feed(&l, stream, at, 1024, 1000, &yes), 5);
	CHECK(yes && got.jobs == 1 && !strcmp(got.job.title, "Bare") && got.job.files == 1 && !strcmp(got.job.file[0], "dfA9mac"));
	fresh(&l);
	static const char none[] = "Hmac\nPme\nJNone\n";
	at = put(stream, 0, "\002blue\n");
	at = put(stream, at, "\003%zu dfA8mac\n", (size_t)1);
	at = put_bytes(stream, at, "x", 1);
	stream[at++] = 0;
	at = put(stream, at, "\002%zu cfA8mac\n", sizeof none - 1);
	at = put_bytes(stream, at, none, sizeof none - 1);
	stream[at++] = 0;
	CHECK_EQ(feed(&l, stream, at, 1024, 1000, &yes), 5);
	CHECK(got.jobs == 1 && got.job.files == 1 && !strcmp(got.job.file[0], "dfA8mac"));
}

static void test_refusals(void)
{
	static struct lpr l;
	uint8_t reply[16];
	/* an unknown command is refused, and what follows is a command again */
	fresh(&l);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\011what\n", 6, 1000, reply, sizeof reply), 1);
	CHECK_EQ(reply[0], 1);
	CHECK_EQ(l.refused, 1);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\002blue\n", 6, 1000, reply, sizeof reply), 1);
	CHECK_EQ(reply[0], 0);
	/* a receive-job command with no queue, and a queue name too long to keep */
	fresh(&l);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\002\n", 2, 1000, reply, sizeof reply), 1);
	CHECK_EQ(reply[0], 1);
	uint8_t longq[400] = { 2 };
	memset(longq + 1, 'q', 390);
	longq[391] = '\n';
	CHECK_EQ(lpr_feed(&l, longq, 392, 1000, reply, sizeof reply), 1);
	CHECK_EQ(reply[0], 1);
	/* queue state requests get no answer (the client's left waiting: there's no way to close the connection), as do jobs to print */
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\003blue\n", 6, 1000, reply, sizeof reply), 0);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\004blue\n", 6, 1000, reply, sizeof reply), 0);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\001blue\n", 6, 1000, reply, sizeof reply), 0);
	/* the queue is accepted; then a sub-command that isn't one, a size that isn't, a name that isn't there, a file too big */
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\002blue\n", 6, 1000, reply, sizeof reply), 1);
	CHECK_EQ(reply[0], 0);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\007 1 x\n", 7, 1000, reply, sizeof reply), 1);
	CHECK_EQ(reply[0], 1);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\003many df\n", 10, 1000, reply, sizeof reply), 1);
	CHECK_EQ(reply[0], 1);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\003 12\n", 6, 1000, reply, sizeof reply), 1);
	CHECK_EQ(reply[0], 1);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\0034000000000 dfA\n", 17, 1000, reply, sizeof reply), 1);
	CHECK_EQ(reply[0], 1);
	CHECK_EQ(got.begun, 0);
}

static void test_abandoned(void)
{
	static struct lpr l;
	static uint8_t stream[8192];
	uint8_t reply[16];
	bool yes;
	/* the client says so: its files are given up, and the next command starts afresh */
	fresh(&l);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\002blue\n\003 10 dfA1\n12345", 21, 1000, reply, sizeof reply), 2);
	CHECK(got.begun == 1 && got.ended == 0);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"67890", 5, 1001, reply, sizeof reply), 0);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\000", 1, 1001, reply, sizeof reply), 1);
	CHECK_EQ(got.ended, 1);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\001\n", 2, 1002, reply, sizeof reply), 1);
	CHECK(reply[0] == 0 && got.aborts == 1 && l.aborted == 1 && got.jobs == 0);
	size_t len = job_stream(stream, true, "blue", "After", ps_page, sizeof ps_page - 1);
	got.begun = got.ended = 0;
	CHECK_EQ(feed(&l, stream, len, 1024, 1003, &yes), 5);
	CHECK(yes && got.jobs == 1);

	/* a connection cut off in the middle of a file: the stream goes quiet, and the next bytes are a new connection's */
	fresh(&l);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\002blue\n\003 1000 dfA1\nhalf of it", 28, 1000, reply, sizeof reply), 2);
	CHECK_EQ(got.aborts, 0);
	len = job_stream(stream, true, "blue", "Fresh", ps_page, sizeof ps_page - 1);
	got.begun = got.ended = 0;
	CHECK_EQ(feed(&l, stream, len, 1024, 1000 + LPR_STALE_MS + 1, &yes), 5);
	CHECK(yes);
	CHECK_EQ(got.aborts, 1);
	check_job("Fresh");
	/* one that isn't quiet that long is the same connection's */
	fresh(&l);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"\002blue\n\003 4 dfA1\nab", 18, 1000, reply, sizeof reply), 2);
	CHECK_EQ(lpr_feed(&l, (const uint8_t *)"cd\000", 3, 1000 + LPR_STALE_MS, reply, sizeof reply), 1);
	CHECK(got.aborts == 0 && got.ended == 1 && got.len[0] == 4);
}

void test_lpr(void)
{
	test_jobs();
	test_files();
	test_refusals();
	test_abandoned();
}
