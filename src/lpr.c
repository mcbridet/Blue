#include "lpr.h"

#include <stdlib.h>
#include <string.h>

#include "say.h"

/* Command and sub-command codes (RFC 1179 sections 5 and 6) */
enum { CMD_PRINT_WAITING = 1, CMD_RECEIVE_JOB = 2, CMD_STATE_SHORT = 3, CMD_STATE_LONG = 4, CMD_REMOVE = 5 };
enum { SUB_ABORT = 1, SUB_CONTROL = 2, SUB_DATA = 3 };

void lpr_init(struct lpr *l, const struct lpr_sink *sink)
{
	memset(l, 0, sizeof *l);
	l->sink = *sink;
}

/* Back to waiting for a connection's first command; `abandon`: what was in hand is told to the sink as given up */
static void reset(struct lpr *l, bool abandon)
{
	const bool mid_job = l->in_job || l->data_open || l->control_done || l->data_files;
	if (abandon && mid_job) {
		l->aborted++;
		if (l->sink.abort)
			l->sink.abort(l->sink.ctx);
	}
	l->state = LPR_COMMAND;
	l->in_job = false;
	l->line_len = 0;
	l->line_long = false;
	l->remaining = 0;
	l->control_len = 0;
	l->control_done = false;
	l->data_open = false;
	l->data_files = 0;
}

static void answer(uint8_t *reply, size_t size, size_t *n, uint8_t v)
{
	if (*n < size)
		reply[(*n)++] = v;
}

/* The commands of the control file that name a file to print (f, l, o, p, t, v... : RFC 1179 section 6.2) */
static bool prints(char c)
{
	return c && strchr("flpotcdgnvr", c) != NULL;
}

static bool has_name(char names[][LPR_NAME], unsigned count, const char *name)
{
	for (unsigned k = 0; k < count; k++)
		if (!strcmp(names[k], name))
			return true;
	return false;
}

/* Reads the control file into `job`: who, what it's called, and the files it prints, in order, each once */
static void read_control(const struct lpr *l, struct lpr_job *job)
{
	memset(job, 0, sizeof *job);
	say(job->queue, sizeof job->queue, "%s", l->queue);
	size_t at = 0;
	while (at < l->control_len) {
		size_t end = at;
		while (end < l->control_len && l->control_file[end] != '\n')
			end++;
		if (end > at) {
			const char c = (char)l->control_file[at];
			char text[LPR_NAME];
			const size_t n = end - at - 1 < sizeof text - 1 ? end - at - 1 : sizeof text - 1;
			memcpy(text, l->control_file + at + 1, n);
			text[n] = '\0';
			if (c == 'H')
				say(job->host, sizeof job->host, "%s", text);
			else if (c == 'P')
				say(job->user, sizeof job->user, "%s", text);
			else if (c == 'J')
				say(job->title, sizeof job->title, "%s", text);
			else if (prints(c) && text[0] && job->files < LPR_FILES && !has_name(job->file, job->files, text))
				say(job->file[job->files++], LPR_NAME, "%s", text);
		}
		at = end + 1;
	}
}

/* The job is whole if its control file has come and every file it prints has */
static void try_finish(struct lpr *l)
{
	if (!l->control_done)
		return;
	struct lpr_job job;
	read_control(l, &job);
	if (!job.files) {                       /* (a control file that names none: what came is what's printed) */
		if (!l->data_files)
			return;
		for (unsigned k = 0; k < l->data_files; k++)
			say(job.file[job.files++], LPR_NAME, "%s", l->data_name[k]);
	} else {
		for (unsigned k = 0; k < job.files; k++)
			if (!has_name(l->data_name, l->data_files, job.file[k]))
				return;
	}
	l->jobs++;
	if (l->sink.job)
		l->sink.job(l->sink.ctx, &job);
	reset(l, false);
}

/* A header line is whole: a command (before a job is accepted) or a sub-command (once it has been) */
static void header(struct lpr *l, uint8_t *reply, size_t size, size_t *n)
{
	l->state = LPR_COMMAND;
	if (!l->in_job) {
		switch (l->code) {
		case CMD_RECEIVE_JOB:
			if (l->line_long || !l->line[0]) {
				l->refused++;
				answer(reply, size, n, 1);
				break;
			}
			say(l->queue, sizeof l->queue, "%s", l->line);
			l->in_job = true;
			answer(reply, size, n, 0);
			break;
		case CMD_REMOVE:
			answer(reply, size, n, 0);
			break;
		case CMD_PRINT_WAITING:
		case CMD_STATE_SHORT:
		case CMD_STATE_LONG:            /* (nothing to print and nothing to tell: the client is left waiting) */
			break;
		default:
			l->refused++;
			answer(reply, size, n, 1);
			break;
		}
		return;
	}
	if (l->code == SUB_ABORT) {
		reset(l, true);
		answer(reply, size, n, 0);
		return;
	}
	if (l->code != SUB_CONTROL && l->code != SUB_DATA) {
		l->refused++;
		answer(reply, size, n, 1);
		return;
	}
	/* "COUNT NAME" */
	char *end = NULL;
	const unsigned long long count = strtoull(l->line, &end, 10);
	const bool data = l->code == SUB_DATA;
	if (l->line_long || end == l->line || *end != ' ' || !end[1] || (data && (count > LPR_FILE_MAX || l->data_files >= LPR_FILES ||
									   l->data_open))) {
		l->refused++;
		answer(reply, size, n, 1);
		return;
	}
	answer(reply, size, n, 0);
	say(l->name, sizeof l->name, "%s", end + 1);
	l->control = !data;
	l->remaining = count;
	if (data) {
		l->data_open = true;
		say(l->data_name[l->data_files], LPR_NAME, "%s", l->name);
		if (l->sink.file_begin)
			l->sink.file_begin(l->sink.ctx, l->name, count);
	} else {
		l->control_len = 0;
		l->control_done = false;
	}
	l->state = count ? LPR_FILE : LPR_END;
}

/* A file's last byte (the zero after it) has come */
static void file_done(struct lpr *l, uint8_t *reply, size_t size, size_t *n)
{
	l->state = LPR_COMMAND;
	if (l->control) {
		l->control_done = true;
	} else {
		if (l->sink.file_end)
			l->sink.file_end(l->sink.ctx);
		l->data_open = false;
		l->data_files++;
	}
	answer(reply, size, n, 0);
	try_finish(l);
}

size_t lpr_feed(struct lpr *l, const uint8_t *data, size_t len, uint64_t now_ms, uint8_t *reply, size_t reply_size)
{
	size_t n = 0;
	if ((l->state != LPR_COMMAND || l->in_job) && now_ms - l->last_ms > LPR_STALE_MS)
		reset(l, true);                 /* (what's coming is a new connection's) */
	l->last_ms = now_ms;
	size_t i = 0;
	while (i < len) {
		switch (l->state) {
		case LPR_COMMAND:
			l->code = data[i++];
			l->line_len = 0;
			l->line_long = false;
			l->state = LPR_LINE;
			break;
		case LPR_LINE: {
			const uint8_t b = data[i++];
			if (b != '\n') {
				if (l->line_len < sizeof l->line - 1)
					l->line[l->line_len++] = (char)b;
				else
					l->line_long = true;
				break;
			}
			l->line[l->line_len] = '\0';
			header(l, reply, reply_size, &n);
			break;
		}
		case LPR_FILE: {
			size_t take = len - i;
			if (take > l->remaining)
				take = (size_t)l->remaining;
			if (l->control) {
				size_t keep = LPR_CONTROL_MAX - l->control_len;
				if (keep > take)
					keep = take;
				memcpy(l->control_file + l->control_len, data + i, keep);
				l->control_len += keep;
			} else if (l->sink.file_data) {
				l->sink.file_data(l->sink.ctx, data + i, take);
			}
			l->remaining -= take;
			i += take;
			if (!l->remaining)
				l->state = LPR_END;
			break;
		}
		case LPR_END:
			i++;                    /* (the zero that ends a file; whatever it is, the file is done) */
			file_done(l, reply, reply_size, &n);
			break;
		}
	}
	return n;
}
