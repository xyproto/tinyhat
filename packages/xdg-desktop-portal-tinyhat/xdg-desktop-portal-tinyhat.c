#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <systemd/sd-bus.h>
#include <systemd/sd-event.h>
#include <time.h>
#include <unistd.h>

#define PORTAL_NAME "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define REQUEST_IFACE "org.freedesktop.portal.Request"
#define MAXARGS 64

enum { KIND_PICK, KIND_SAVE_FILES, KIND_SHOT };

typedef struct {
	char *path;
	sd_bus_slot *slot;
	sd_event_source *io;
	pid_t pid;
	int kind;
	char *out;
	size_t len;
	char **names;
	int nnames;
	char *shot;
} request;

typedef struct {
	char *token;
	int multiple, directory;
	char *current_name, *current_folder, *current_file;
	char *filters[16];
	int nfilters;
	char **files;
	int nfiles;
} options;

static sd_bus *bus;
static sd_event *event;
static unsigned counter;

static char *xstrdup(const char *s)
{
	char *d = strdup(s ? s : "");
	if (!d)
		abort();
	return d;
}

static void options_free(options *o)
{
	free(o->token);
	free(o->current_name);
	free(o->current_folder);
	free(o->current_file);
	for (int i = 0; i < o->nfilters; i++)
		free(o->filters[i]);
	for (int i = 0; i < o->nfiles; i++)
		free(o->files[i]);
	free(o->files);
}

static char *request_path(sd_bus_message *m, const char *token)
{
	const char *sender = sd_bus_message_get_sender(m);
	char tok[64], *path, *p;
	if (!token || !*token) {
		snprintf(tok, sizeof(tok), "tinyhat%u", ++counter);
		token = tok;
	}
	if (asprintf(&path, PORTAL_PATH "/request/%s/%s", sender && *sender == ':' ? sender + 1 : sender ? sender : "unknown", token) < 0)
		abort();
	for (p = path + strlen(PORTAL_PATH "/request/"); *p && *p != '/'; p++)
		if (*p == '.')
			*p = '_';
	for (p = strrchr(path, '/') + 1; *p; p++)
		if (!(*p >= 'a' && *p <= 'z') && !(*p >= 'A' && *p <= 'Z') && !(*p >= '0' && *p <= '9') && *p != '_')
			*p = '_';
	return path;
}

static char *read_bytes(sd_bus_message *m)
{
	const void *p;
	size_t n;
	char *s;
	if (sd_bus_message_read_array(m, 'y', &p, &n) < 0)
		return NULL;
	s = malloc(n + 1);
	if (!s)
		abort();
	memcpy(s, p, n);
	s[n] = '\0';
	return s;
}

static char *read_filter(sd_bus_message *m)
{
	const char *name, *pat;
	uint32_t type;
	char buf[1024];
	size_t len;
	int r;
	if (sd_bus_message_read(m, "s", &name) < 0 || sd_bus_message_enter_container(m, 'a', "(us)") < 0)
		return NULL;
	len = (size_t)snprintf(buf, sizeof(buf), "%s|", name);
	int any = 0;
	while ((r = sd_bus_message_read(m, "(us)", &type, &pat)) > 0)
		if (type == 0 && len + strlen(pat) + 2 < sizeof(buf)) {
			len += (size_t)snprintf(buf + len, sizeof(buf) - len, "%s%s", any ? " " : "", pat);
			any = 1;
		}
	sd_bus_message_exit_container(m);
	return any ? xstrdup(buf) : NULL;
}

static int read_options(sd_bus_message *m, options *o)
{
	const char *key;
	int r;
	memset(o, 0, sizeof(*o));
	if ((r = sd_bus_message_enter_container(m, 'a', "{sv}")) < 0)
		return r;
	while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
		if ((r = sd_bus_message_read(m, "s", &key)) < 0)
			return r;
		if (!strcmp(key, "handle_token") || !strcmp(key, "current_name")) {
			const char *s;
			if ((r = sd_bus_message_read(m, "v", "s", &s)) < 0)
				return r;
			*(key[0] == 'h' ? &o->token : &o->current_name) = xstrdup(s);
		} else if (!strcmp(key, "multiple") || !strcmp(key, "directory")) {
			int b;
			if ((r = sd_bus_message_read(m, "v", "b", &b)) < 0)
				return r;
			*(key[0] == 'm' ? &o->multiple : &o->directory) = b;
		} else if (!strcmp(key, "current_folder") || !strcmp(key, "current_file")) {
			if ((r = sd_bus_message_enter_container(m, 'v', "ay")) < 0)
				return r;
			*(!strcmp(key, "current_folder") ? &o->current_folder : &o->current_file) = read_bytes(m);
			sd_bus_message_exit_container(m);
		} else if (!strcmp(key, "filters") || !strcmp(key, "current_filter")) {
			int list = key[0] == 'f';
			if ((r = sd_bus_message_enter_container(m, 'v', list ? "a(sa(us))" : "(sa(us))")) < 0)
				return r;
			if (list)
				sd_bus_message_enter_container(m, 'a', "(sa(us))");
			while (sd_bus_message_enter_container(m, 'r', "sa(us)") > 0) {
				char *f = read_filter(m);
				sd_bus_message_exit_container(m);
				if (f && o->nfilters < 16) {
					if (!list && o->nfilters) {
						memmove(o->filters + 1, o->filters, sizeof(char *) * (size_t)o->nfilters);
						o->filters[0] = f;
						o->nfilters++;
					} else {
						o->filters[o->nfilters++] = f;
					}
				} else {
					free(f);
				}
				if (!list)
					break;
			}
			if (list)
				sd_bus_message_exit_container(m);
			sd_bus_message_exit_container(m);
		} else if (!strcmp(key, "files")) {
			if ((r = sd_bus_message_enter_container(m, 'v', "aay")) < 0 || (r = sd_bus_message_enter_container(m, 'a', "ay")) < 0)
				return r;
			for (char *s; (s = read_bytes(m));) {
				o->files = realloc(o->files, sizeof(char *) * (size_t)(o->nfiles + 1));
				if (!o->files)
					abort();
				o->files[o->nfiles++] = s;
				if (sd_bus_message_at_end(m, 0) > 0)
					break;
			}
			sd_bus_message_exit_container(m);
			sd_bus_message_exit_container(m);
		} else if ((r = sd_bus_message_skip(m, "v")) < 0) {
			return r;
		}
		if ((r = sd_bus_message_exit_container(m)) < 0)
			return r;
	}
	if (r < 0)
		return r;
	return sd_bus_message_exit_container(m);
}

static char *file_uri(const char *path)
{
	static const char hex[] = "0123456789ABCDEF";
	size_t n = strlen(path);
	char *u = malloc(3 * n + 8), *p;
	if (!u)
		abort();
	p = stpcpy(u, "file://");
	for (const unsigned char *s = (const unsigned char *)path; *s; s++) {
		if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || strchr("/-_.~", *s)) {
			*p++ = (char)*s;
		} else {
			*p++ = '%';
			*p++ = hex[*s >> 4];
			*p++ = hex[*s & 15];
		}
	}
	*p = '\0';
	return u;
}

static void request_free(request *q)
{
	if (q->io)
		sd_event_source_unref(q->io);
	sd_bus_slot_unref(q->slot);
	for (int i = 0; i < q->nnames; i++)
		free(q->names[i]);
	free(q->names);
	free(q->out);
	free(q->shot);
	free(q->path);
	free(q);
}

static void respond(request *q, uint32_t code, char **uris, int nuris, const char *uri)
{
	sd_bus_message *m = NULL;
	if (sd_bus_message_new_signal(bus, &m, q->path, REQUEST_IFACE, "Response") >= 0
			&& sd_bus_message_append(m, "u", code) >= 0
			&& sd_bus_message_open_container(m, 'a', "{sv}") >= 0) {
		if (uris) {
			sd_bus_message_open_container(m, 'e', "sv");
			sd_bus_message_append(m, "s", "uris");
			sd_bus_message_open_container(m, 'v', "as");
			sd_bus_message_append_strv(m, uris);
			sd_bus_message_close_container(m);
			sd_bus_message_close_container(m);
		}
		if (uri)
			sd_bus_message_append(m, "{sv}", "uri", "s", uri);
		(void)nuris;
		if (sd_bus_message_close_container(m) >= 0)
			sd_bus_send(bus, m, NULL);
	}
	sd_bus_message_unref(m);
}

static void finish(request *q, int status)
{
	char **uris = NULL;
	int n = 0;
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		respond(q, WIFEXITED(status) && WEXITSTATUS(status) == 1 ? 1 : 2, NULL, 0, NULL);
		request_free(q);
		return;
	}
	if (q->kind == KIND_SHOT) {
		char *u = file_uri(q->shot);
		respond(q, 0, NULL, 0, u);
		free(u);
		request_free(q);
		return;
	}
	for (char *line = q->out ? strtok(q->out, "\n") : NULL; line; line = strtok(NULL, "\n")) {
		if (!*line)
			continue;
		int count = q->kind == KIND_SAVE_FILES ? q->nnames : 1;
		for (int i = 0; i < count; i++) {
			char *path = NULL, *u;
			if (q->kind == KIND_SAVE_FILES) {
				if (asprintf(&path, "%s/%s", line, q->names[i]) < 0)
					abort();
			}
			u = file_uri(path ? path : line);
			free(path);
			uris = realloc(uris, sizeof(char *) * (size_t)(n + 2));
			if (!uris)
				abort();
			uris[n++] = u;
			uris[n] = NULL;
		}
		if (q->kind == KIND_SAVE_FILES)
			break;
	}
	if (n)
		respond(q, 0, uris, n, NULL);
	else
		respond(q, 1, NULL, 0, NULL);
	for (int i = 0; i < n; i++)
		free(uris[i]);
	free(uris);
	request_free(q);
}

static int on_output(sd_event_source *s, int fd, uint32_t revents, void *data)
{
	request *q = data;
	char buf[4096];
	ssize_t n;
	int status = 0;
	(void)s;
	(void)revents;
	while ((n = read(fd, buf, sizeof(buf))) > 0) {
		q->out = realloc(q->out, q->len + (size_t)n + 1);
		if (!q->out)
			abort();
		memcpy(q->out + q->len, buf, (size_t)n);
		q->len += (size_t)n;
		q->out[q->len] = '\0';
	}
	if (n < 0 && errno == EAGAIN)
		return 0;
	sd_event_source_set_enabled(q->io, SD_EVENT_OFF);
	close(fd);
	while (waitpid(q->pid, &status, 0) < 0 && errno == EINTR)
		;
	q->pid = 0;
	finish(q, status);
	return 0;
}

static int on_close(sd_bus_message *m, void *data, sd_bus_error *err)
{
	request *q = data;
	(void)err;
	if (q->pid > 0)
		kill(q->pid, SIGTERM);
	return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable request_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("Close", "", "", on_close, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_SIGNAL("Response", "ua{sv}", 0),
	SD_BUS_VTABLE_END
};

static int start(sd_bus_message *m, request *q, char **argv)
{
	int fds[2];
	pid_t pid;
	if (pipe2(fds, O_CLOEXEC) < 0)
		return -errno;
	pid = fork();
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		return -errno;
	}
	if (pid == 0) {
		int null = open("/dev/null", O_RDWR);
		dup2(null, 0);
		dup2(fds[1], 1);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(fds[1]);
	fcntl(fds[0], F_SETFL, O_NONBLOCK);
	q->pid = pid;
	sd_bus_add_object_vtable(bus, &q->slot, q->path, REQUEST_IFACE, request_vtable, q);
	sd_event_add_io(event, &q->io, fds[0], EPOLLIN, on_output, q);
	return sd_bus_reply_method_return(m, "o", q->path);
}

static void detach(const char *prog, const char *arg)
{
	pid_t pid = fork();
	if (pid == 0) {
		if (fork() == 0) {
			int null = open("/dev/null", O_RDWR);
			dup2(null, 0);
			dup2(null, 1);
			setsid();
			execlp(prog, prog, arg, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
		while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
			;
}

static int done_now(sd_bus_message *m, char *path, uint32_t code)
{
	request q = { .path = path };
	int r = sd_bus_reply_method_return(m, "o", path);
	respond(&q, code, NULL, 0, NULL);
	free(path);
	return r;
}

static int file_chooser(sd_bus_message *m, sd_bus_error *err, int save, int savefiles)
{
	const char *parent, *title;
	options o;
	char *argv[MAXARGS], *own[MAXARGS], *start_path = NULL;
	int argc = 0, nown = 0, r;
	request *q;
	if ((r = sd_bus_message_read(m, "ss", &parent, &title)) < 0 || (r = read_options(m, &o)) < 0) {
		options_free(&o);
		return sd_bus_error_set(err, SD_BUS_ERROR_INVALID_ARGS, "Invalid arguments");
	}
	q = calloc(1, sizeof(*q));
	if (!q)
		abort();
	q->path = request_path(m, o.token);
	q->kind = savefiles ? KIND_SAVE_FILES : KIND_PICK;
	argv[argc++] = "tinyhat-files";
	argv[argc++] = "--file-selection";
	argv[argc++] = "--separator=\n";
	if (savefiles || (!save && o.directory))
		argv[argc++] = "--directory";
	else if (save)
		argv[argc++] = "--save";
	if (save && !savefiles)
		argv[argc++] = "--confirm-overwrite";
	if (!save && o.multiple && !o.directory)
		argv[argc++] = "--multiple";
	if (title && *title && asprintf(&own[nown], "--title=%s", title) >= 0)
		argv[argc++] = own[nown++];
	if (o.current_file)
		start_path = xstrdup(o.current_file);
	else if (o.current_folder && o.current_name && asprintf(&start_path, "%s/%s", o.current_folder, o.current_name) < 0)
		abort();
	else if (!start_path && o.current_folder)
		start_path = xstrdup(o.current_folder);
	else if (!start_path && o.current_name)
		start_path = xstrdup(o.current_name);
	if (start_path && asprintf(&own[nown], "--filename=%s", start_path) >= 0)
		argv[argc++] = own[nown++];
	free(start_path);
	for (int i = 0; i < o.nfilters && argc < MAXARGS - 2 && nown < MAXARGS - 1; i++)
		if (asprintf(&own[nown], "--file-filter=%s", o.filters[i]) >= 0)
			argv[argc++] = own[nown++];
	argv[argc] = NULL;
	if (savefiles) {
		q->names = o.files;
		q->nnames = o.nfiles;
		o.files = NULL;
		o.nfiles = 0;
		for (int i = 0; i < q->nnames; i++) {
			char *b = strrchr(q->names[i], '/');
			if (b)
				memmove(q->names[i], b + 1, strlen(b + 1) + 1);
		}
	}
	options_free(&o);
	r = start(m, q, argv);
	for (int i = 0; i < nown; i++)
		free(own[i]);
	if (r < 0) {
		request_free(q);
		return sd_bus_error_set_errno(err, r);
	}
	return r;
}

static int fc_open(sd_bus_message *m, void *data, sd_bus_error *err)
{
	(void)data;
	return file_chooser(m, err, 0, 0);
}

static int fc_save(sd_bus_message *m, void *data, sd_bus_error *err)
{
	(void)data;
	return file_chooser(m, err, 1, 0);
}

static int fc_save_files(sd_bus_message *m, void *data, sd_bus_error *err)
{
	(void)data;
	return file_chooser(m, err, 1, 1);
}

static int fd_path(int fd, char *out, size_t size)
{
	char link[64];
	ssize_t n;
	snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
	if ((n = readlink(link, out, size - 1)) <= 0)
		return 0;
	out[n] = '\0';
	return 1;
}

static int open_uri(sd_bus_message *m, void *data, sd_bus_error *err)
{
	const char *parent, *uri;
	options o;
	char *path;
	(void)data;
	if (sd_bus_message_read(m, "ss", &parent, &uri) < 0 || read_options(m, &o) < 0) {
		options_free(&o);
		return sd_bus_error_set(err, SD_BUS_ERROR_INVALID_ARGS, "Invalid arguments");
	}
	path = request_path(m, o.token);
	options_free(&o);
	detach("xdg-open", uri);
	return done_now(m, path, 0);
}

static int open_fd(sd_bus_message *m, sd_bus_error *err, int directory)
{
	const char *parent;
	int fd;
	options o;
	char file[PATH_MAX], *path;
	if (sd_bus_message_read(m, "sh", &parent, &fd) < 0 || read_options(m, &o) < 0) {
		options_free(&o);
		return sd_bus_error_set(err, SD_BUS_ERROR_INVALID_ARGS, "Invalid arguments");
	}
	path = request_path(m, o.token);
	options_free(&o);
	if (!fd_path(fd, file, sizeof(file)))
		return done_now(m, path, 2);
	if (directory) {
		struct stat st;
		if (stat(file, &st) == 0 && !S_ISDIR(st.st_mode))
			dirname(file);
	}
	detach("xdg-open", file);
	return done_now(m, path, 0);
}

static int open_file(sd_bus_message *m, void *data, sd_bus_error *err)
{
	(void)data;
	return open_fd(m, err, 0);
}

static int open_directory(sd_bus_message *m, void *data, sd_bus_error *err)
{
	(void)data;
	return open_fd(m, err, 1);
}

static int screenshot(sd_bus_message *m, void *data, sd_bus_error *err)
{
	const char *parent, *home = getenv("HOME");
	options o;
	char dir[PATH_MAX], stamp[32], *argv[3];
	time_t t = time(NULL);
	request *q;
	int r;
	(void)data;
	if (sd_bus_message_read(m, "s", &parent) < 0 || read_options(m, &o) < 0) {
		options_free(&o);
		return sd_bus_error_set(err, SD_BUS_ERROR_INVALID_ARGS, "Invalid arguments");
	}
	q = calloc(1, sizeof(*q));
	if (!q)
		abort();
	q->path = request_path(m, o.token);
	q->kind = KIND_SHOT;
	options_free(&o);
	snprintf(dir, sizeof(dir), "%s/Pictures", home ? home : "/tmp");
	mkdir(dir, 0755);
	strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", localtime(&t));
	if (asprintf(&q->shot, "%s/Screenshot-%s.png", dir, stamp) < 0)
		abort();
	argv[0] = "grim";
	argv[1] = q->shot;
	argv[2] = NULL;
	if ((r = start(m, q, argv)) < 0) {
		request_free(q);
		return sd_bus_error_set_errno(err, r);
	}
	return r;
}

static int gtk_setting(const char *name, char *out, size_t size)
{
	const char *cfg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char user[PATH_MAX], line[256];
	const char *files[] = { user, "/etc/gtk-4.0/settings.ini" };
	if (cfg && *cfg == '/')
		snprintf(user, sizeof(user), "%s/gtk-4.0/settings.ini", cfg);
	else
		snprintf(user, sizeof(user), "%s/.config/gtk-4.0/settings.ini", home ? home : "");
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		FILE *f = fopen(files[i], "r");
		if (!f)
			continue;
		while (fgets(line, sizeof(line), f)) {
			size_t n = strcspn(line, " \t=");
			char *v = line + n;
			if (n != strlen(name) || strncmp(line, name, n))
				continue;
			v += strspn(v, " \t");
			if (*v++ != '=')
				continue;
			v += strspn(v, " \t");
			v[strcspn(v, "\r\n")] = '\0';
			snprintf(out, size, "%s", v);
			fclose(f);
			return 1;
		}
		fclose(f);
	}
	return 0;
}

static int is_true(const char *v)
{
	return *v == '1' || !strncmp(v, "true", 4);
}

static uint32_t color_scheme(void)
{
	char v[256];
	if (!gtk_setting("gtk-application-prefer-dark-theme", v, sizeof(v)))
		return 0;
	return is_true(v) ? 1 : 2;
}

static void append_interface(sd_bus_message *reply)
{
	static const struct {
		const char *key, *name, *fallback;
		char type;
	} settings[] = {
		{ "gtk-theme", "gtk-theme-name", "TinyHat", 's' },
		{ "icon-theme", "gtk-icon-theme-name", "tinyhat", 's' },
		{ "cursor-theme", "gtk-cursor-theme-name", NULL, 's' },
		{ "cursor-size", "gtk-cursor-theme-size", NULL, 'i' },
		{ "font-name", "gtk-font-name", NULL, 's' },
		{ "enable-animations", "gtk-enable-animations", NULL, 'b' },
		{ "overlay-scrolling", "gtk-overlay-scrolling", NULL, 'b' },
		{ "cursor-blink", "gtk-cursor-blink", NULL, 'b' }
	};
	sd_bus_message_open_container(reply, 'e', "sa{sv}");
	sd_bus_message_append(reply, "s", "org.gnome.desktop.interface");
	sd_bus_message_open_container(reply, 'a', "{sv}");
	for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) {
		char v[256];
		if (!gtk_setting(settings[i].name, v, sizeof(v)) || !*v) {
			if (!settings[i].fallback)
				continue;
			snprintf(v, sizeof(v), "%s", settings[i].fallback);
		}
		if (settings[i].type == 's')
			sd_bus_message_append(reply, "{sv}", settings[i].key, "s", v);
		else if (settings[i].type == 'i')
			sd_bus_message_append(reply, "{sv}", settings[i].key, "i", (int32_t)atoi(v));
		else
			sd_bus_message_append(reply, "{sv}", settings[i].key, "b", is_true(v));
	}
	sd_bus_message_close_container(reply);
	sd_bus_message_close_container(reply);
}

static int ns_match(const char *pattern, const char *ns)
{
	size_t n = strlen(pattern);
	if (n && pattern[n - 1] == '*')
		return !strncmp(pattern, ns, n - 1);
	return !strcmp(pattern, ns);
}

static int settings_read_all(sd_bus_message *m, void *data, sd_bus_error *err)
{
	sd_bus_message *reply = NULL;
	char **patterns = NULL;
	int want = 1, interface = 1, r;
	(void)data;
	(void)err;
	if ((r = sd_bus_message_read_strv(m, &patterns)) < 0)
		return r;
	if (patterns && patterns[0]) {
		want = interface = 0;
		for (char **p = patterns; *p; p++) {
			want |= !**p || ns_match(*p, "org.freedesktop.appearance");
			interface |= !**p || ns_match(*p, "org.gnome.desktop.interface");
		}
	}
	for (char **p = patterns; p && *p; p++)
		free(*p);
	free(patterns);
	if ((r = sd_bus_message_new_method_return(m, &reply)) < 0)
		return r;
	sd_bus_message_open_container(reply, 'a', "{sa{sv}}");
	if (want) {
		sd_bus_message_open_container(reply, 'e', "sa{sv}");
		sd_bus_message_append(reply, "s", "org.freedesktop.appearance");
		sd_bus_message_append(reply, "a{sv}", 2, "color-scheme", "u", color_scheme(), "contrast", "u", (uint32_t)0);
		sd_bus_message_close_container(reply);
	}
	if (interface)
		append_interface(reply);
	sd_bus_message_close_container(reply);
	r = sd_bus_send(NULL, reply, NULL);
	sd_bus_message_unref(reply);
	return r;
}

static int settings_lookup(sd_bus_message *m, sd_bus_error *err, uint32_t *value)
{
	const char *ns, *key;
	int r;
	if ((r = sd_bus_message_read(m, "ss", &ns, &key)) < 0)
		return r;
	if (!strcmp(ns, "org.freedesktop.appearance") && !strcmp(key, "color-scheme")) {
		*value = color_scheme();
		return 1;
	}
	if (!strcmp(ns, "org.freedesktop.appearance") && !strcmp(key, "contrast")) {
		*value = 0;
		return 1;
	}
	return sd_bus_error_set(err, "org.freedesktop.portal.Error.NotFound", "Requested setting not found");
}

static int settings_read(sd_bus_message *m, void *data, sd_bus_error *err)
{
	uint32_t v;
	int r;
	(void)data;
	if ((r = settings_lookup(m, err, &v)) <= 0)
		return r;
	return sd_bus_reply_method_return(m, "v", "v", "u", v);
}

static int settings_read_one(sd_bus_message *m, void *data, sd_bus_error *err)
{
	uint32_t v;
	int r;
	(void)data;
	if ((r = settings_lookup(m, err, &v)) <= 0)
		return r;
	return sd_bus_reply_method_return(m, "v", "u", v);
}

static int get_version(sd_bus *b, const char *path, const char *iface, const char *prop, sd_bus_message *reply, void *data, sd_bus_error *err)
{
	uint32_t v = !strcmp(iface, "org.freedesktop.portal.FileChooser") ? 3
		: !strcmp(iface, "org.freedesktop.portal.Settings") ? 2
		: !strcmp(iface, "org.freedesktop.portal.OpenURI") ? 3 : 1;
	(void)b;
	(void)path;
	(void)prop;
	(void)data;
	(void)err;
	return sd_bus_message_append(reply, "u", v);
}

static const sd_bus_vtable file_chooser_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("OpenFile", "ssa{sv}", "o", fc_open, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("SaveFile", "ssa{sv}", "o", fc_save, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("SaveFiles", "ssa{sv}", "o", fc_save_files, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_PROPERTY("version", "u", get_version, 0, SD_BUS_VTABLE_PROPERTY_CONST),
	SD_BUS_VTABLE_END
};

static const sd_bus_vtable open_uri_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("OpenURI", "ssa{sv}", "o", open_uri, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("OpenFile", "sha{sv}", "o", open_file, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("OpenDirectory", "sha{sv}", "o", open_directory, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_PROPERTY("version", "u", get_version, 0, SD_BUS_VTABLE_PROPERTY_CONST),
	SD_BUS_VTABLE_END
};

static const sd_bus_vtable screenshot_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("Screenshot", "sa{sv}", "o", screenshot, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_PROPERTY("version", "u", get_version, 0, SD_BUS_VTABLE_PROPERTY_CONST),
	SD_BUS_VTABLE_END
};

static const sd_bus_vtable settings_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("ReadAll", "as", "a{sa{sv}}", settings_read_all, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("Read", "ss", "v", settings_read, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("ReadOne", "ss", "v", settings_read_one, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_SIGNAL("SettingChanged", "ssv", 0),
	SD_BUS_PROPERTY("version", "u", get_version, 0, SD_BUS_VTABLE_PROPERTY_CONST),
	SD_BUS_VTABLE_END
};

static void find_wayland(void)
{
	const char *rt = getenv("XDG_RUNTIME_DIR");
	DIR *d;
	struct dirent *e;
	if (getenv("WAYLAND_DISPLAY") || !rt || !(d = opendir(rt)))
		return;
	while ((e = readdir(d)))
		if (!strncmp(e->d_name, "wayland-", 8) && !strstr(e->d_name, ".lock")) {
			setenv("WAYLAND_DISPLAY", e->d_name, 1);
			break;
		}
	closedir(d);
}

int main(void)
{
	int r;
	find_wayland();
	if ((r = sd_bus_open_user(&bus)) < 0) {
		fprintf(stderr, "xdg-desktop-portal-tinyhat: cannot connect to the session bus: %s\n", strerror(-r));
		return 1;
	}
	sd_bus_add_object_vtable(bus, NULL, PORTAL_PATH, "org.freedesktop.portal.FileChooser", file_chooser_vtable, NULL);
	sd_bus_add_object_vtable(bus, NULL, PORTAL_PATH, "org.freedesktop.portal.OpenURI", open_uri_vtable, NULL);
	sd_bus_add_object_vtable(bus, NULL, PORTAL_PATH, "org.freedesktop.portal.Screenshot", screenshot_vtable, NULL);
	sd_bus_add_object_vtable(bus, NULL, PORTAL_PATH, "org.freedesktop.portal.Settings", settings_vtable, NULL);
	if ((r = sd_bus_request_name(bus, PORTAL_NAME, 0)) < 0) {
		fprintf(stderr, "xdg-desktop-portal-tinyhat: cannot own %s: %s\n", PORTAL_NAME, strerror(-r));
		return 1;
	}
	if ((r = sd_event_default(&event)) < 0 || (r = sd_bus_attach_event(bus, event, SD_EVENT_PRIORITY_NORMAL)) < 0) {
		fprintf(stderr, "xdg-desktop-portal-tinyhat: %s\n", strerror(-r));
		return 1;
	}
	r = sd_event_loop(event);
	sd_bus_flush_close_unref(bus);
	sd_event_unref(event);
	return r < 0 ? 1 : 0;
}
