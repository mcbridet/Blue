#include "printer.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "hostlib.h"
#include "say.h"
#include "settings.h"

extern char **environ;

static uint64_t now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}

/* ---- how it stands, in a sentence ---- */

static void update_status(struct printer *p)
{
	if (!p->on) {
		say(p->status, sizeof p->status, "The printer isn't on.");
		return;
	}
	const char *how = !p->converter[0] ? "PostScript files (no Ghostscript to make PDFs: Blue.app and the AppImages carry one; a build from source needs make ghostscript, or brew install ghostscript)" :
			  p->dialog ? "PDFs, in your print dialog" : "PDFs, opened for you to print";
	char last[160] = "";
	if (p->count) {
		const struct printer_job *j = &p->job[(p->count - 1) % PRINTER_JOBS];
		say(last, sizeof last, " Last: \"%.60s\", %s.", j->title,
		    j->state == PJOB_READY ? "a PDF" : j->state == PJOB_CONVERTING ? "making a PDF" :
		    j->state == PJOB_FAILED ? "no PDF" : "kept as PostScript");
	}
	say(p->status, sizeof p->status, "Print to " PRINTER_ADDRESS_TEXT ", queue \"" PRINTER_QUEUE "\" (LPR): jobs come out as %s.%s", how, last);
}

/* ---- file names ---- */

/* A job's title as a file name: no slashes, colons or control characters (or anything that isn't ASCII: a Mac's names aren't UTF-8) */
static void clean_title(char *out, size_t size, const char *in)
{
	size_t n = 0;
	for (; *in && n + 1 < size && n < 80; in++) {
		unsigned char c = (unsigned char)*in;
		out[n++] = (c < 32 || c >= 127 || c == '/' || c == ':' || c == '\\') ? '_' : (char)c;
	}
	while (n && (out[n - 1] == ' ' || out[n - 1] == '.'))
		n--;
	out[n] = '\0';
	size_t lead = 0;
	while (out[lead] == ' ' || out[lead] == '.')
		lead++;
	if (lead)
		memmove(out, out + lead, n - lead + 1);
	if (!out[0])
		say(out, size, "Untitled");
}

/* A path in the folder, "DATE TIME TITLE.ps" (with " 2", " 3"... if that's there already) */
static void job_path(const struct printer *p, char *out, size_t size, const char *title, unsigned part)
{
	char clean[100], stamp[32], name[200];
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	strftime(stamp, sizeof stamp, "%Y-%m-%d %H.%M.%S", &tm);
	clean_title(clean, sizeof clean, title);
	if (part > 1)
		say(name, sizeof name, "%s %s (%u)", stamp, clean, part);
	else
		say(name, sizeof name, "%s %s", stamp, clean);
	for (unsigned k = 1; k < 100; k++) {
		if (k == 1)
			say(out, size, "%s/%s.ps", p->folder, name);
		else
			say(out, size, "%s/%s %u.ps", p->folder, name, k);
		if (access(out, F_OK) != 0)
			return;
	}
}

/* ---- what it does with a file that's made ---- */

static void spawn_wait(const char *const *argv)
{
	pid_t pid;
	if (posix_spawnp(&pid, argv[0], NULL, NULL, (char *const *)argv, environ) == 0)
		waitpid(pid, NULL, 0);
}

/* Opens a file with the host's viewer, which carries on by itself (sh starts it in the background and is gone at once) */
static void open_file(const struct printer *p, const char *path)
{
#ifdef __APPLE__
	const char *opener = p->opener[0] ? p->opener : "open";
#else
	const char *opener = p->opener[0] ? p->opener : "xdg-open";
#endif
	const char *argv[] = { "/bin/sh", "-c", "\"$0\" \"$1\" >/dev/null 2>&1 &", opener, path, NULL };
	spawn_wait(argv);
}

/* Starts Ghostscript on a PostScript file, to write a PDF; its messages go to `log`. 0, or why it couldn't start (errno) */
static int start_converter(const char *converter, const char *ps, const char *pdf, const char *log, pid_t *pid)
{
	char output[PRINTER_PATH + 16];
	say(output, sizeof output, "-sOutputFile=%s", pdf);
	const char *argv[] = { converter, "-q", "-dSAFER", "-dBATCH", "-dNOPAUSE", "-sDEVICE=pdfwrite", output, ps, NULL };
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&fa, 2, log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	int e = posix_spawn(pid, converter, &fa, NULL, (char *const *)argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	return e;
}

/* Says in the host's alert, if it has one, what didn't come out as a PDF (and where the PostScript is) */
static void tell(struct printer *p, const struct printer_job *j)
{
	if (!p->notify)
		return;
	char text[700];
	if (j->state == PJOB_RECEIVED) {
		if (p->no_converter_said)
			return;
		p->no_converter_said = true;
		say(text, sizeof text, "Mac OS printed \"%.60s\", but Blue has no Ghostscript to make a PDF of it with, so it's kept only as PostScript, in %s\n\n"
		    "Blue.app and the AppImages carry Ghostscript. A Blue built from source needs one: run make ghostscript, or brew install ghostscript, "
		    "or name one in BLUE_GHOSTSCRIPT; the next job it prints will be made into a PDF.", j->title, j->ps);
	} else {
		say(text, sizeof text, "Mac OS printed \"%.60s\", but Ghostscript couldn't make a PDF of it: %s\n\nThe PostScript is kept, in %s", j->title, j->why, j->ps);
	}
	p->notify(p->notify_ctx, text);
}

static void convert(struct printer *p, struct printer_job *j)
{
	char *dot = strrchr(j->ps, '.');
	size_t stem = dot ? (size_t)(dot - j->ps) : strlen(j->ps);
	say(j->pdf, sizeof j->pdf, "%.*s.pdf", (int)stem, j->ps);
	say(j->log, sizeof j->log, "%.*s.log", (int)stem, j->ps);
	if (!p->converter[0] && !printer_find_converter(p->converter, sizeof p->converter))      /* (one may be there now) */
		p->converter[0] = '\0';
	if (!p->converter[0]) {
		j->state = PJOB_RECEIVED;
		j->pdf[0] = '\0';
		say(j->why, sizeof j->why, "There's no Ghostscript to make a PDF of it (Blue.app carries one; a build from source needs make ghostscript, or brew install ghostscript).");
		return;
	}
	int e = start_converter(p->converter, j->ps, j->pdf, j->log, &j->pid);
	if (e) {
		j->state = PJOB_FAILED;
		j->pid = 0;
		say(j->why, sizeof j->why, "Ghostscript wouldn't start: %s.", strerror(e));
		return;
	}
	j->state = PJOB_CONVERTING;
}

/* ---- the line printer daemon's sink: a job's files as they come ---- */

static void drop_temps(struct printer *p)
{
	if (p->file) {
		fclose(p->file);
		p->file = NULL;
		unlink(p->temp);
	}
	for (unsigned k = 0; k < p->nfiles; k++)
		unlink(p->files[k]);
	p->nfiles = 0;
}

static void sink_begin(void *ctx, const char *name, uint64_t size)
{
	struct printer *p = ctx;
	(void)name;
	(void)size;
	if (p->file) {
		fclose(p->file);
		unlink(p->temp);
	}
	say(p->temp, sizeof p->temp, "%s/.receiving-%u.ps", p->folder, p->nfiles);
	p->file = fopen(p->temp, "wb");
	p->file_bytes = 0;
	if (!p->file)
		fprintf(stderr, "printer: can't keep the job in %s: %s\n", p->folder, strerror(errno));
}

static void sink_data(void *ctx, const uint8_t *bytes, size_t len)
{
	struct printer *p = ctx;
	if (!p->file)
		return;
	if (fwrite(bytes, 1, len, p->file) != len) {
		fprintf(stderr, "printer: can't write the job: %s\n", strerror(errno));
		fclose(p->file);
		p->file = NULL;
		unlink(p->temp);
		return;
	}
	p->file_bytes += len;
}

static void sink_end(void *ctx)
{
	struct printer *p = ctx;
	if (!p->file)
		return;
	if (fclose(p->file) == 0 && p->nfiles < LPR_FILES) {
		say(p->files[p->nfiles], sizeof p->files[0], "%s", p->temp);
		p->file_size[p->nfiles] = p->file_bytes;
		p->nfiles++;
	} else {
		unlink(p->temp);
	}
	p->file = NULL;
}

static void sink_abort(void *ctx)
{
	struct printer *p = ctx;
	drop_temps(p);
}

static void submit(struct printer *p, struct printer_job *j, const char *source)
{
	p->count++;
	if (!p->quiet)
		printf("printer: \"%s\" from %s: %llu bytes of PostScript, kept as %s\n", j->title, source,
		       (unsigned long long)j->bytes, j->ps);
	convert(p, j);
	if (j->state == PJOB_RECEIVED && !p->quiet)
		printf("printer: %s\n", j->why);
	if (j->state == PJOB_RECEIVED || j->state == PJOB_FAILED)
		tell(p, j);
	update_status(p);
}

static void sink_job(void *ctx, const struct lpr_job *lj)
{
	struct printer *p = ctx;
	const char *title = lj->title[0] ? lj->title : "Untitled";
	for (unsigned k = 0; k < p->nfiles; k++) {
		struct printer_job *j = &p->job[p->count % PRINTER_JOBS];
		memset(j, 0, sizeof *j);
		say(j->title, sizeof j->title, "%s", title);
		job_path(p, j->ps, sizeof j->ps, title, p->nfiles > 1 ? k + 1 : 1);
		j->bytes = p->file_size[k];
		if (rename(p->files[k], j->ps) != 0) {
			fprintf(stderr, "printer: can't keep \"%s\": %s\n", title, strerror(errno));
			unlink(p->files[k]);
			continue;
		}
		submit(p, j, lj->host[0] ? lj->host : "the Mac");
	}
	p->nfiles = 0;
}

/* ---- the printer ---- */

static void bind_sink(struct printer *p)
{
	lpr_init(&p->lpr, &(struct lpr_sink){ sink_begin, sink_data, sink_end, sink_job, sink_abort, p });
}

void printer_init(struct printer *p)
{
	memset(p, 0, sizeof *p);
	bind_sink(p);
	p->open_pdf = true;
	update_status(p);
}

bool printer_bundled_converter(const char *exe, char *path, size_t size)
{
	static const char *const places[] = { "../Resources/ghostscript/gs", "../libexec/blue/ghostscript/gs", "ghostscript/gs" };
	const char *slash = strrchr(exe, '/');
	if (!slash)
		return false;
	for (unsigned k = 0; k < sizeof places / sizeof places[0]; k++) {
		char candidate[PRINTER_PATH + 64], real[PATH_MAX];
		say(candidate, sizeof candidate, "%.*s/%s", (int)(slash - exe), exe, places[k]);
		if (access(candidate, X_OK) == 0 && realpath(candidate, real) && strlen(real) < size) {
			say(path, size, "%s", real);
			return true;
		}
	}
	return false;
}

bool printer_find_host_converter(char *path, size_t size)
{
	const char *list = getenv("PATH");
	char dir[PRINTER_PATH];
	while (list && *list) {
		const char *end = strchr(list, ':');
		size_t n = end ? (size_t)(end - list) : strlen(list);
		if (n && n < sizeof dir) {
			memcpy(dir, list, n);
			dir[n] = '\0';
			char candidate[PRINTER_PATH + 8];
			say(candidate, sizeof candidate, "%s/gs", dir);
			if (access(candidate, X_OK) == 0) {
				say(path, size, "%s", candidate);
				return true;
			}
		}
		list = end ? end + 1 : NULL;
	}
	static const char *const places[] = { "/opt/homebrew/bin/gs", "/usr/local/bin/gs", "/opt/local/bin/gs", "/usr/bin/gs" };
	for (unsigned k = 0; k < sizeof places / sizeof places[0]; k++)
		if (access(places[k], X_OK) == 0) {
			say(path, size, "%s", places[k]);
			return true;
		}
	return false;
}

bool printer_find_converter(char *path, size_t size)
{
	const char *forced = getenv("BLUE_GHOSTSCRIPT");
	if (forced && forced[0]) {
		if (access(forced, X_OK) != 0)
			return false;
		say(path, size, "%s", forced);
		return true;
	}
	char exe[PATH_MAX];
	if (hostlib_executable(exe, sizeof exe) && printer_bundled_converter(exe, path, size))
		return true;
	return printer_find_host_converter(path, size);
}

bool printer_convert_file(const char *converter, const char *ps, const char *pdf, char *err, size_t size)
{
	char log[PRINTER_PATH + 8];
	say(log, sizeof log, "%s.log", pdf);
	pid_t pid;
	int e = start_converter(converter, ps, pdf, log, &pid);
	if (e) {
		say(err, size, "%s wouldn't start: %s.", converter, strerror(e));
		return false;
	}
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	const bool ok = WIFEXITED(st) && WEXITSTATUS(st) == 0 && access(pdf, F_OK) == 0;
	if (!ok) {
		char first[160] = "";
		FILE *f = fopen(log, "r");
		if (f) {
			if (fgets(first, sizeof first, f))
				first[strcspn(first, "\r\n")] = '\0';
			fclose(f);
		}
		say(err, size, "Ghostscript couldn't make a PDF of it%s%s.", first[0] ? ": " : "", first);
	}
	unlink(log);
	return ok;
}

void printer_converter_about(char *out, size_t size)
{
	char gs[PRINTER_PATH];
	if (!printer_find_converter(gs, sizeof gs)) {
		say(out, size, "Ghostscript: not found (no PDFs of what Mac OS prints)");
		return;
	}
	char version[64] = "";
	int fd[2];
	if (pipe(fd) == 0) {
		posix_spawn_file_actions_t fa;
		posix_spawn_file_actions_init(&fa);
		posix_spawn_file_actions_adddup2(&fa, fd[1], 1);
		posix_spawn_file_actions_addclose(&fa, fd[0]);
		posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
		const char *argv[] = { gs, "--version", NULL };
		pid_t pid;
		if (posix_spawn(&pid, gs, &fa, NULL, (char *const *)argv, environ) == 0) {
			close(fd[1]);
			ssize_t n = read(fd[0], version, sizeof version - 1);
			version[n > 0 ? n : 0] = '\0';
			version[strcspn(version, "\r\n")] = '\0';
			while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
				;
		} else {
			close(fd[1]);
		}
		close(fd[0]);
		posix_spawn_file_actions_destroy(&fa);
	}
	say(out, size, "Ghostscript %s: %s", version[0] ? version : "(version unknown)", gs);
}

static bool prepare_folder(struct printer *p, const char *folder, char *err, size_t size)
{
	struct stat st;
	if (!folder || !folder[0] || strlen(folder) >= sizeof p->folder) {
		say(err, size, "The printer has no folder to keep its jobs in.");
		return false;
	}
	char made[PRINTER_PATH];                /* (each of its folders, as mkdir -p does) */
	say(made, sizeof made, "%s", folder);
	for (char *c = made + 1; ; c++) {
		const bool last = *c == '\0';
		if (*c == '/' || last) {
			*c = '\0';
			if (mkdir(made, 0755) != 0 && errno != EEXIST) {
				say(err, size, "The printer can't make its folder, %s: %s.", made, strerror(errno));
				return false;
			}
			if (last)
				break;
			*c = '/';
		}
	}
	if (stat(folder, &st) != 0 || !S_ISDIR(st.st_mode)) {
		say(err, size, "%s isn't a folder.", folder);
		return false;
	}
	say(p->folder, sizeof p->folder, "%s", folder);
	if (!printer_find_converter(p->converter, sizeof p->converter)) {
		p->converter[0] = '\0';
		if (getenv("BLUE_GHOSTSCRIPT") && getenv("BLUE_GHOSTSCRIPT")[0])
			fprintf(stderr, "printer: BLUE_GHOSTSCRIPT names %s, which isn't a program\n", getenv("BLUE_GHOSTSCRIPT"));
	}
	return true;
}

bool printer_start(struct printer *p, struct net *net, const char *folder, char *err, size_t size)
{
	if (!prepare_folder(p, folder, err, size))
		return false;
	p->net = net;
	bind_sink(p);                                   /* (to this struct: a restart has copied it) */
	if (!net_service_add(net, &(struct net_service){ PRINTER_ADDRESS, PRINTER_PORT, printer_receive, p }, err, size))
		return false;
	p->on = true;
	update_status(p);
	return true;
}

bool printer_imagewriter(struct printer *p, const struct imagewriter *iw)
{
	char folder[PRINTER_PATH], err[300];
	const char *why = NULL;
	struct printer_job *slot = &p->job[p->count % PRINTER_JOBS];
	if (slot->state == PJOB_CONVERTING)
		why = "The print queue is full. Try again when the other jobs finish.";
	if (!why && !p->folder[0]) {
		printer_default_folder(folder, sizeof folder);
		if (!prepare_folder(p, folder, err, sizeof err))
			why = err;
	}
	if (!why) {
		struct printer_job job = { .title = "ImageWriter" };
		job_path(p, job.ps, sizeof job.ps, job.title, 1);
		FILE *f = fopen(job.ps, "wbx");
		if (!f) {
			say(err, sizeof err, "Can't save the ImageWriter job: %s.", strerror(errno));
			why = err;
		} else {
			why = imagewriter_render(iw, f);
			long bytes = ftell(f);
			if ((fclose(f) || bytes < 0) && !why)
				why = "Can't write the ImageWriter job.";
			if (!why) {
				job.bytes = (uint64_t)bytes;
				*slot = job;
				submit(p, slot, "the serial port");
				return true;
			}
			unlink(job.ps);
		}
	}
	if (!p->quiet)
		fprintf(stderr, "printer: %s\n", why);
	if (p->notify)
		p->notify(p->notify_ctx, why);
	return false;
}

/* BLUE_LOG_NET=1 says when the guest's bytes came (a burst after a silence of half a second) and what Blue answered */
static bool log_net(void)
{
	static int on = -1;
	if (on < 0)
		on = getenv("BLUE_LOG_NET") != NULL;
	return on;
}

ssize_t printer_receive(void *ctx, const void *data, size_t len)
{
	struct printer *p = ctx;
	const uint64_t now = now_ms();
	if (log_net()) {
		if (!p->last_ms || now - p->last_ms > 500) {
			if (p->burst_bytes)
				fprintf(stderr, "printer: that burst was %llu bytes, over %llu ms\n", (unsigned long long)p->burst_bytes,
					(unsigned long long)(p->last_ms - p->started_ms));
			fprintf(stderr, "printer: the guest sends (%llu ms since it last did)\n",
				(unsigned long long)(p->last_ms ? now - p->last_ms : 0));
			p->started_ms = now;
			p->burst_bytes = 0;
		}
		p->burst_bytes += len;
	}
	p->last_ms = now;
	uint8_t reply[16];
	size_t n = lpr_feed(&p->lpr, data, len, now, reply, sizeof reply);
	if (n && log_net())
		fprintf(stderr, "printer: answers %zu byte(s) after %llu bytes of this burst\n", n, (unsigned long long)p->burst_bytes);
	if (n && p->net)
		net_service_send(p->net, PRINTER_ADDRESS, PRINTER_PORT, reply, n);
	return (ssize_t)len;
}

void printer_poll(struct printer *p)
{
	for (unsigned k = 0; k < PRINTER_JOBS; k++) {
		struct printer_job *j = &p->job[k];
		if (j->state != PJOB_CONVERTING || !j->pid)
			continue;
		int st;
		if (waitpid(j->pid, &st, WNOHANG) != j->pid)
			continue;
		j->pid = 0;
		if (WIFEXITED(st) && WEXITSTATUS(st) == 0 && access(j->pdf, F_OK) == 0) {
			j->state = PJOB_READY;
			unlink(j->log);
			const bool shown = p->show && p->show(p->show_ctx, j->pdf, j->title);
			if (!p->quiet)
				printf("printer: \"%s\" is a PDF: %s%s\n", j->title, j->pdf, shown ? " (in the print dialog)" : "");
			if (!shown && p->open_pdf)
				open_file(p, j->pdf);
		} else {
			char first[160] = "";
			FILE *f = fopen(j->log, "r");
			if (f) {
				if (fgets(first, sizeof first, f))
					first[strcspn(first, "\r\n")] = '\0';
				fclose(f);
			}
			j->state = PJOB_FAILED;
			say(j->why, sizeof j->why, "Ghostscript couldn't make a PDF of it%s%s.", first[0] ? ": " : "", first);
			if (!p->quiet)
				printf("printer: \"%s\": %s (the PostScript is %s)\n", j->title, j->why, j->ps);
			tell(p, j);
		}
		update_status(p);
	}
}

void printer_detach(struct printer *p)
{
	if (p->on && p->net)
		net_service_remove(p->net, PRINTER_ADDRESS, PRINTER_PORT);
	p->on = false;
	p->net = NULL;
	drop_temps(p);
	bind_sink(p);                                   /* (a connection that was going is over) */
	update_status(p);
}

void printer_default_folder(char *out, size_t size)
{
	char file[SETTINGS_PATH];
	if (settings_default_path(file, sizeof file)) {
		char *slash = strrchr(file, '/');
		if (slash) {
			*slash = '\0';
			say(out, size, "%s/Prints", file);
			return;
		}
	}
	const char *tmp = getenv("TMPDIR");
	say(out, size, "%s/blue-prints", tmp && tmp[0] ? tmp : "/tmp");
}

void printer_stop(struct printer *p)
{
	printer_detach(p);
	for (unsigned k = 0; k < PRINTER_JOBS; k++) {
		struct printer_job *j = &p->job[k];
		if (j->state == PJOB_CONVERTING && j->pid) {
			kill(j->pid, SIGTERM);
			waitpid(j->pid, NULL, 0);
			j->pid = 0;
			j->state = PJOB_FAILED;
		}
	}
	update_status(p);
}
