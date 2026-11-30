/*
 * The line printer daemon protocol (RFC 1179), the server's side: what a Mac OS desktop printer of type LPR (Desktop
 * Printer Utility) sends a printer, as a stream of bytes, and what answers it. No I/O: the bytes come in with
 * lpr_feed(), the answers go out of it, and what's been received goes to a sink.
 *
 * The client opens a connection, asks to send a job to a queue ("\002QUEUE\n"), then sends the job's files, each with
 * a header ("\002" for the control file, "\003" for a data file, then the size in bytes, a space, the file's
 * name and a newline), the file, and a zero byte; the server says 0 to each header and each zero byte. The
 * control file says who sent the job and what it's called ("J"), and names the data files to print ("f", "l",
 * "o"...). The data file is what the program printed: for LaserWriter 8, PostScript.
 *
 * It's one stream, as the guest's service has it (net.h): a connection's bytes follow the last's, with nothing to say
 * where one ends, so a job is done when its control file's and its data files have all come (in either order), and
 * a stream that's gone quiet in the middle of one for LPR_STALE_MS is taken to have been cut off: what comes next is a new connection's.
 */
#ifndef BLUE_LPR_H
#define BLUE_LPR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LPR_NAME 128                    /* a queue's, user's, host's, job's or file's name, with its end */
#define LPR_FILES 8                     /* data files in one job */
#define LPR_CONTROL_MAX 16384u          /* a control file's size (more isn't kept) */
#define LPR_FILE_MAX (1u << 30)         /* a file's: more is refused */
#define LPR_STALE_MS 30000u

/* What a finished job says of itself */
struct lpr_job {
	char queue[LPR_NAME];
	char user[LPR_NAME];            /* P */
	char host[LPR_NAME];            /* H */
	char title[LPR_NAME];           /* J ("": it didn't say) */
	unsigned files;                 /* data files, in the order they're printed */
	char file[LPR_FILES][LPR_NAME]; /* ... by the names they were sent with */
};

struct lpr_sink {
	/* A data file begins (with the name and size its header gave), has these bytes, ends */
	void (*file_begin)(void *ctx, const char *name, uint64_t size);
	void (*file_data)(void *ctx, const uint8_t *bytes, size_t len);
	void (*file_end)(void *ctx);
	/* The job is whole: its control file and all the data files it names have come */
	void (*job)(void *ctx, const struct lpr_job *job);
	/* The job was abandoned (the client said so, or the stream was cut off): the files so far are no use */
	void (*abort)(void *ctx);
	void *ctx;
};

enum lpr_state { LPR_COMMAND, LPR_LINE, LPR_FILE, LPR_END };

struct lpr {
	struct lpr_sink sink;
	enum lpr_state state;
	bool in_job;                    /* a job was accepted: sub-commands are what comes */
	uint8_t code;                   /* the command or sub-command whose line is coming */
	char line[LPR_NAME + 32];
	size_t line_len;
	bool line_long;                 /* the line was too long to keep */
	char queue[LPR_NAME];
	/* the file coming */
	bool control;
	uint64_t remaining;
	char name[LPR_NAME];
	uint8_t control_file[LPR_CONTROL_MAX];
	size_t control_len;
	bool control_done;
	bool data_open;                 /* a data file has begun, and isn't ended */
	unsigned data_files;
	char data_name[LPR_FILES][LPR_NAME];
	uint64_t last_ms;
	unsigned long jobs, aborted, refused;
};

void lpr_init(struct lpr *l, const struct lpr_sink *sink);

/*
 * Feeds what the client sent (at host time `now_ms`); the answers (a byte each: 0 is yes) are put into `reply`, up to
 * `reply_size`; returns how many.
 */
size_t lpr_feed(struct lpr *l, const uint8_t *data, size_t len, uint64_t now_ms, uint8_t *reply, size_t reply_size);

#endif
