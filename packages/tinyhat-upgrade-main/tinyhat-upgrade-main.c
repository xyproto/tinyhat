#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#ifndef LOCAL_DB
#define LOCAL_DB "/var/lib/pacman/local"
#endif

#define MIB (1024ull * 1024ull)
#define LOG_MAX (2 * 1024 * 1024)
#define TAIL_MAX 8192
#define NOSPACE "No space left on device"
#define TIPI "tipi", "--repo", "main"

typedef struct {
	char *name, *version, *base;
} installed;

enum { WAITING, BUILDING, BUILT, FAILED, SKIPPED, DONE, NOT_DONE };

typedef struct {
	char *base, *version, *old_version, *desc, *why;
	GPtrArray *names;
	guint64 size;
	gboolean selected, helper;
	int state;
	GtkWidget *status;
} unit;

typedef struct job job;
struct job {
	GSubprocess *proc;
	GString *tail, *out, *line;
	gboolean cancelled, nospace, capture;
	guint kill_id;
	void (*done)(job *j, int status);
	void (*on_line)(const char *line);
};

typedef struct {
	dev_t dev;
	char *mount;
	guint64 need, avail;
} fsneed;

static GtkApplication *app;
static GtkWidget *win, *stack, *fetch_spinner, *fetch_label, *fetch_detail, *fetch_retry, *fetch_cancel;
static GtkWidget *pick_title, *pick_list, *space_label, *build_button, *none_label;
static GtkWidget *build_list, *log_view, *build_label, *build_spinner, *build_cancel;
static GtkTextMark *log_end;
static GPtrArray *units, *order;
static char *log_dir, *tipi_dir, *commit, *full_disk;
static GOutputStream *log_file;
static job *running;
static gboolean stopping, stop_requested, finished, in_root;

static void fetch_start(void);

static void free_installed(gpointer data)
{
	installed *p = data;
	g_free(p->name);
	g_free(p->version);
	g_free(p->base);
	g_free(p);
}

static GHashTable *read_local(const char *path)
{
	auto table = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, free_installed);
	auto dir = g_dir_open(path, 0, NULL);
	if (!dir)
		return table;
	const char *entry;
	while ((entry = g_dir_read_name(dir))) {
		auto file = g_build_filename(path, entry, "desc", NULL);
		char *text = NULL;
		if (g_file_get_contents(file, &text, NULL, NULL)) {
			installed *p = g_new0(installed, 1);
			auto lines = g_strsplit(text, "\n", -1);
			const char *field = "";
			for (auto l = lines; *l; l++) {
				if (!**l)
					field = "";
				else if (**l == '%')
					field = *l;
				else if (!strcmp(field, "%NAME%") && !p->name)
					p->name = g_strdup(*l);
				else if (!strcmp(field, "%VERSION%") && !p->version)
					p->version = g_strdup(*l);
				else if (!strcmp(field, "%BASE%") && !p->base)
					p->base = g_strdup(*l);
			}
			g_strfreev(lines);
			g_free(text);
			if (p->name && p->version && !g_hash_table_contains(table, p->name))
				g_hash_table_insert(table, p->name, p);
			else
				free_installed(p);
		}
		g_free(file);
	}
	g_dir_close(dir);
	return table;
}

static void free_unit(gpointer data)
{
	unit *u = data;
	g_free(u->base);
	g_free(u->version);
	g_free(u->old_version);
	g_free(u->desc);
	g_free(u->why);
	g_ptr_array_unref(u->names);
	g_free(u);
}

static unit *new_unit(const char *base, const char *version)
{
	unit *u = g_new0(unit, 1);
	u->base = g_strdup(base);
	u->version = g_strdup(version);
	u->names = g_ptr_array_new_with_free_func(g_free);
	return u;
}

static unit *find_unit(GPtrArray *list, const char *base)
{
	for (guint i = 0; list && i < list->len; i++)
		if (!strcmp(((unit *)list->pdata[i])->base, base))
			return list->pdata[i];
	return NULL;
}

static int by_base(gconstpointer a, gconstpointer b)
{
	const unit *x = *(unit **)a, *y = *(unit **)b;
	return strcmp(x->base, y->base);
}

static GPtrArray *parse_outdated(const char *text)
{
	auto out = g_ptr_array_new_with_free_func(free_unit);
	auto lines = g_strsplit(text, "\n", -1);
	for (auto l = lines; *l; l++) {
		auto f = g_strsplit(*l, "\t", 7);
		if (g_strv_length(f) == 7) {
			auto u = find_unit(out, f[4]);
			if (!u) {
				u = new_unit(f[4], f[2]);
				u->old_version = g_strdup(f[1]);
				u->desc = g_strdup(f[6]);
				g_ptr_array_add(out, u);
			}
			g_ptr_array_add(u->names, g_strdup(f[0]));
			u->size += g_ascii_strtoull(f[5], NULL, 10);
		}
		g_strfreev(f);
	}
	g_strfreev(lines);
	g_ptr_array_sort(out, by_base);
	return out;
}

static char *mount_of(const char *path, dev_t *dev)
{
	struct stat st = { 0 };
	auto p = g_canonicalize_filename(path, NULL);
	while (g_stat(p, &st) != 0 && strcmp(p, "/")) {
		auto up = g_path_get_dirname(p);
		g_free(p);
		p = up;
	}
	*dev = st.st_dev;
	while (strcmp(p, "/")) {
		auto up = g_path_get_dirname(p);
		struct stat s2;
		if (g_stat(up, &s2) != 0 || s2.st_dev != *dev) {
			g_free(up);
			break;
		}
		g_free(p);
		p = up;
	}
	return p;
}

static guint64 free_space(const char *path)
{
	struct statvfs v;
	return statvfs(path, &v) == 0 ? (guint64)v.f_bavail * v.f_frsize : 0;
}

static int space_needs(GPtrArray *sel, fsneed out[2])
{
	guint64 largest = 0, total = 0;
	for (guint i = 0; i < sel->len; i++) {
		unit *u = sel->pdata[i];
		largest = MAX(largest, u->size);
		total += u->size;
	}
	guint64 build = MAX(200 * MIB, 3 * largest + total);
	g_mkdir_with_parents(tipi_dir, 0755);
	out[0].mount = mount_of(tipi_dir, &out[0].dev);
	out[0].avail = free_space(tipi_dir);
	out[0].need = build;
	dev_t rootdev;
	auto rootmount = mount_of("/", &rootdev);
	if (rootdev == out[0].dev) {
		g_free(rootmount);
		out[0].need += total;
		return 1;
	}
	out[1].mount = rootmount;
	out[1].dev = rootdev;
	out[1].avail = free_space("/");
	out[1].need = total;
	return 2;
}

static gboolean too_little(fsneed *f)
{
	return f->need + MAX(f->need / 10, 100 * MIB) > f->avail;
}

static GPtrArray *selected(void)
{
	auto sel = g_ptr_array_new();
	for (guint i = 0; units && i < units->len; i++)
		if (((unit *)units->pdata[i])->selected)
			g_ptr_array_add(sel, units->pdata[i]);
	return sel;
}

static void append_log(const char *text)
{
	if (log_file)
		g_output_stream_write_all(log_file, text, strlen(text), NULL, NULL, NULL);
	if (!log_view)
		return;
	auto buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_view));
	GtkTextIter end;
	gtk_text_buffer_get_end_iter(buf, &end);
	gtk_text_buffer_insert(buf, &end, text, -1);
	if (gtk_text_buffer_get_char_count(buf) > LOG_MAX) {
		GtkTextIter a, b;
		gtk_text_buffer_get_start_iter(buf, &a);
		gtk_text_buffer_get_iter_at_offset(buf, &b, LOG_MAX / 2);
		gtk_text_iter_forward_line(&b);
		gtk_text_buffer_delete(buf, &a, &b);
	}
	gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(log_view), log_end);
}

static void child_setup(gpointer data)
{
	(void)data;
	setpgid(0, 0);
}

static void job_free(job *j)
{
	if (j->kill_id)
		g_source_remove(j->kill_id);
	g_clear_object(&j->proc);
	g_string_free(j->tail, TRUE);
	g_string_free(j->out, TRUE);
	g_string_free(j->line, TRUE);
	g_free(j);
}

static void waited(GObject *src, GAsyncResult *res, gpointer data)
{
	job *j = data;
	g_subprocess_wait_finish(G_SUBPROCESS(src), res, NULL);
	int status = g_subprocess_get_if_exited(j->proc) ? g_subprocess_get_exit_status(j->proc) : -1;
	if (running == j)
		running = NULL;
	if (j->on_line && j->line->len)
		j->on_line(j->line->str);
	auto line = j->cancelled ? g_strdup("== stopped\n") : g_strdup_printf("== exit status %d\n", status);
	append_log(line);
	g_free(line);
	j->done(j, status);
	job_free(j);
}

static void read_more(job *j);

static void feed_lines(job *j, const char *text)
{
	g_string_append(j->line, text);
	char *nl;
	while ((nl = strchr(j->line->str, '\n'))) {
		*nl = '\0';
		j->on_line(j->line->str);
		g_string_erase(j->line, 0, nl - j->line->str + 1);
	}
}

static void got(GObject *src, GAsyncResult *res, gpointer data)
{
	job *j = data;
	auto bytes = g_input_stream_read_bytes_finish(G_INPUT_STREAM(src), res, NULL);
	gsize n = bytes ? g_bytes_get_size(bytes) : 0;
	if (n) {
		auto text = g_utf8_make_valid(g_bytes_get_data(bytes, NULL), n);
		g_bytes_unref(bytes);
		if (j->capture)
			g_string_append(j->out, text);
		else
			append_log(text);
		g_string_append(j->tail, text);
		if (strstr(j->tail->str, NOSPACE))
			j->nospace = TRUE;
		if (j->tail->len > TAIL_MAX)
			g_string_erase(j->tail, 0, j->tail->len - TAIL_MAX);
		if (j->on_line)
			feed_lines(j, text);
		g_free(text);
		read_more(j);
		return;
	}
	if (bytes)
		g_bytes_unref(bytes);
	g_subprocess_wait_async(j->proc, NULL, waited, j);
}

static void read_more(job *j)
{
	g_input_stream_read_bytes_async(g_subprocess_get_stdout_pipe(j->proc), 65536, G_PRIORITY_DEFAULT, NULL, got, j);
}

static gboolean run(const char *const *argv, gboolean capture, void (*on_line)(const char *line), void (*done)(job *j, int status))
{
	auto shown = g_string_new("$");
	for (auto a = argv; *a; a++) {
		gboolean plain = **a && strspn(*a, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_./=:+,@%-") == strlen(*a);
		auto q = plain ? g_strdup(*a) : g_shell_quote(*a);
		g_string_append_printf(shown, " %s", q);
		g_free(q);
	}
	g_string_append_c(shown, '\n');
	append_log(shown->str);
	g_string_free(shown, TRUE);
	auto l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE);
	g_subprocess_launcher_setenv(l, "LANG", "C", TRUE);
	g_subprocess_launcher_setenv(l, "LC_ALL", "C", TRUE);
	g_subprocess_launcher_setenv(l, "GIT_TERMINAL_PROMPT", "0", TRUE);
	g_subprocess_launcher_set_child_setup(l, child_setup, NULL, NULL);
	GError *err = NULL;
	auto proc = g_subprocess_launcher_spawnv(l, argv, &err);
	g_object_unref(l);
	job *j = g_new0(job, 1);
	j->tail = g_string_new(NULL);
	j->out = g_string_new(NULL);
	j->line = g_string_new(NULL);
	j->capture = capture;
	j->on_line = on_line;
	j->done = done;
	if (!proc) {
		auto line = g_strdup_printf("%s\n", err->message);
		append_log(line);
		g_string_append(j->tail, line);
		g_free(line);
		g_error_free(err);
		done(j, 127);
		job_free(j);
		return FALSE;
	}
	j->proc = proc;
	running = j;
	read_more(j);
	return TRUE;
}

static gboolean kill_hard(gpointer data)
{
	job *j = data;
	j->kill_id = 0;
	auto id = j->proc ? g_subprocess_get_identifier(j->proc) : NULL;
	if (id)
		kill(-atoi(id), SIGKILL);
	return G_SOURCE_REMOVE;
}

static void stop_running(void)
{
	if (!running || running->cancelled || in_root)
		return;
	running->cancelled = TRUE;
	auto id = g_subprocess_get_identifier(running->proc);
	if (id) {
		kill(-atoi(id), SIGTERM);
		running->kill_id = g_timeout_add_seconds(4, kill_hard, running);
	}
}

static char *tail_lines(const char *text, int count)
{
	auto end = text + strlen(text);
	while (end > text && end[-1] == '\n')
		end--;
	auto p = end;
	while (p > text && count > 0)
		if (*--p == '\n')
			count--;
	if (*p == '\n')
		p++;
	return g_strndup(p, end - p);
}

static GtkWidget *page_box(void)
{
	auto box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_widget_set_margin_top(box, 18);
	gtk_widget_set_margin_bottom(box, 18);
	gtk_widget_set_margin_start(box, 18);
	gtk_widget_set_margin_end(box, 18);
	return box;
}

static GtkWidget *wrap_label(const char *text)
{
	auto l = gtk_label_new(text);
	gtk_label_set_wrap(GTK_LABEL(l), TRUE);
	gtk_label_set_xalign(GTK_LABEL(l), 0);
	return l;
}

static GtkWidget *button_row(void)
{
	auto row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_widget_set_halign(row, GTK_ALIGN_END);
	return row;
}

static void close_window(void)
{
	gtk_window_destroy(GTK_WINDOW(win));
}

static void fetch_failed(const char *what, job *j)
{
	gtk_spinner_set_spinning(GTK_SPINNER(fetch_spinner), FALSE);
	gtk_widget_set_visible(fetch_spinner, FALSE);
	gtk_label_set_text(GTK_LABEL(fetch_label), what);
	auto tail = j ? tail_lines(j->tail->str, 12) : g_strdup("");
	gtk_label_set_text(GTK_LABEL(fetch_detail), tail);
	gtk_widget_set_visible(fetch_detail, *tail != '\0');
	g_free(tail);
	gtk_widget_set_visible(fetch_retry, TRUE);
	gtk_button_set_label(GTK_BUTTON(fetch_cancel), "_Close");
	gtk_widget_grab_focus(fetch_retry);
}

static void append_list(GString *text, const char *intro, GPtrArray *list)
{
	if (!list->len)
		return;
	g_ptr_array_add(list, NULL);
	auto joined = g_strjoinv(", ", (char **)list->pdata);
	g_string_append_printf(text, "\n%s %s.", intro, joined);
	g_free(joined);
	g_ptr_array_set_size(list, list->len - 1);
}

static void update_summary(void)
{
	auto sel = selected();
	gtk_widget_set_sensitive(build_button, sel->len > 0);
	if (!sel->len) {
		gtk_label_set_text(GTK_LABEL(space_label), "Nothing is picked.");
		g_ptr_array_unref(sel);
		return;
	}
	fsneed f[2] = { 0 };
	int n = space_needs(sel, f);
	auto text = g_string_new(NULL);
	for (int i = 0; i < n; i++) {
		char *need = g_format_size(f[i].need), *avail = g_format_size(f[i].avail);
		const char *what = n == 1 ? "" : i == 0 ? " for building" : " for installing";
		g_string_append_printf(text, "%sNeeds about %s%s in %s, where %s is free%s.", i ? " " : "", need, what, f[i].mount, avail,
				too_little(&f[i]) ? " (too little)" : "");
		g_free(need);
		g_free(avail);
		g_free(f[i].mount);
	}
	gtk_label_set_text(GTK_LABEL(space_label), text->str);
	g_string_free(text, TRUE);
	g_ptr_array_unref(sel);
}

static void toggled(GtkCheckButton *b, gpointer data)
{
	unit *u = data;
	u->selected = gtk_check_button_get_active(b);
	update_summary();
}

static GtkWidget *unit_row(unit *u)
{
	auto box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
	gtk_widget_set_margin_top(box, 6);
	gtk_widget_set_margin_bottom(box, 6);
	gtk_widget_set_margin_start(box, 6);
	gtk_widget_set_margin_end(box, 6);
	auto check = gtk_check_button_new();
	auto names = g_string_new(NULL);
	for (guint i = 0; i < u->names->len; i++)
		if (strcmp(u->names->pdata[i], u->base))
			g_string_append_printf(names, "%s%s", names->len ? ", " : "", (char *)u->names->pdata[i]);
	auto markup = g_markup_printf_escaped("<b>%s</b>  %s → %s%s%s%s", u->base, u->old_version, u->version,
			names->len ? "  (" : "", names->str, names->len ? ")" : "");
	auto label = gtk_label_new(NULL);
	gtk_label_set_markup(GTK_LABEL(label), markup);
	gtk_label_set_xalign(GTK_LABEL(label), 0);
	gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
	gtk_check_button_set_child(GTK_CHECK_BUTTON(check), label);
	g_free(markup);
	g_string_free(names, TRUE);
	u->selected = !strcmp(u->base, "dwl") || !strcmp(u->base, "tinyhat-install");
	gtk_check_button_set_active(GTK_CHECK_BUTTON(check), u->selected);
	g_signal_connect(check, "toggled", G_CALLBACK(toggled), u);
	gtk_box_append(GTK_BOX(box), check);
	if (u->desc && *u->desc) {
		auto desc = wrap_label(u->desc);
		gtk_widget_add_css_class(desc, "dim-label");
		gtk_widget_set_margin_start(desc, 28);
		gtk_box_append(GTK_BOX(box), desc);
	}
	return box;
}

static void show_choices(const char *tsv)
{
	g_clear_pointer(&units, g_ptr_array_unref);
	units = parse_outdated(tsv);
	if (!units->len) {
		auto text = g_strdup_printf("There are no newer packages on the main branch (%s). Every installed package from Tiny Hat is up to date.", commit);
		gtk_label_set_text(GTK_LABEL(none_label), text);
		g_free(text);
		gtk_stack_set_visible_child_name(GTK_STACK(stack), "none");
		return;
	}
	GtkWidget *child;
	while ((child = gtk_widget_get_first_child(pick_list)))
		gtk_list_box_remove(GTK_LIST_BOX(pick_list), child);
	for (guint i = 0; i < units->len; i++)
		gtk_list_box_append(GTK_LIST_BOX(pick_list), unit_row(units->pdata[i]));
	auto title = g_strdup_printf(units->len == 1 ? "%u installed package is newer on the main branch (%s). Pick what to build and install:"
			: "%u installed packages are newer on the main branch (%s). Pick what to build and install:", units->len, commit);
	gtk_label_set_text(GTK_LABEL(pick_title), title);
	g_free(title);
	update_summary();
	gtk_stack_set_visible_child_name(GTK_STACK(stack), "pick");
}

static void listed(job *j, int status)
{
	if (stopping)
		return;
	if (j->cancelled) {
		fetch_failed("Stopped.", NULL);
		return;
	}
	if (status != 0) {
		fetch_failed("tipi could not compare the installed packages with the main branch.", j);
		return;
	}
	show_choices(j->out->str);
}

static void described(job *j, int status)
{
	if (stopping)
		return;
	if (j->cancelled) {
		fetch_failed("Stopped.", NULL);
		return;
	}
	g_free(commit);
	commit = NULL;
	auto lines = g_strsplit(status == 0 ? j->out->str : "", "\n", -1);
	for (auto l = lines; *l && !commit; l++) {
		auto f = g_strsplit(*l, "\t", 5);
		if (g_strv_length(f) == 5 && !strcmp(f[0], "main") && *f[4]) {
			commit = g_strdup(f[4]);
			auto space = strchr(commit, ' ');
			if (space) {
				*space = '\0';
				auto dated = g_strdup_printf("%s, %s", commit, space + 1);
				g_free(commit);
				commit = dated;
			}
		}
		g_strfreev(f);
	}
	g_strfreev(lines);
	if (!commit)
		commit = g_strdup("unknown version");
	const char *argv[] = { TIPI, "outdated", "--format", "tsv", NULL };
	run(argv, TRUE, NULL, listed);
}

static gboolean mentions(const char *text, const char *const *words)
{
	for (; *words; words++)
		if (strstr(text, *words))
			return TRUE;
	return FALSE;
}

static const char *fetch_problem(job *j)
{
	static const char *const offline[] = { "Could not resolve", "Failed to connect", "Couldn't connect", "Could not connect",
		"Network is unreachable", "No route to host", "timed out", NULL };
	static const char *const clock[] = { "certificate is not yet valid", "certificate has expired", "certificate verif", NULL };
	if (j->nospace)
		return "There is not enough free disk space for the package list of the main branch.";
	if (mentions(j->tail->str, clock))
		return "GitHub's certificate was not accepted. This can happen if the clock of this computer is wrong.";
	if (mentions(j->tail->str, offline))
		return "Could not reach GitHub. Is the computer online?";
	return "Could not download the package list of the main branch from GitHub.";
}

static void fetched(job *j, int status)
{
	if (stopping)
		return;
	if (j->cancelled) {
		fetch_failed("Stopped.", NULL);
		return;
	}
	if (status != 0) {
		fetch_failed(fetch_problem(j), j);
		return;
	}
	gtk_label_set_text(GTK_LABEL(fetch_label), "Comparing the packages with the installed ones…");
	const char *argv[] = { TIPI, "repos", "--format", "tsv", NULL };
	run(argv, TRUE, NULL, described);
}

static void fetch_start(void)
{
	gtk_stack_set_visible_child_name(GTK_STACK(stack), "fetch");
	gtk_widget_set_visible(fetch_spinner, TRUE);
	gtk_spinner_set_spinning(GTK_SPINNER(fetch_spinner), TRUE);
	gtk_widget_set_visible(fetch_detail, FALSE);
	gtk_widget_set_visible(fetch_retry, FALSE);
	gtk_button_set_label(GTK_BUTTON(fetch_cancel), "_Cancel");
	const char *tools[] = { "tipi", "git", "makep", "tinyhat-root" };
	for (gsize i = 0; i < G_N_ELEMENTS(tools); i++) {
		auto path = g_find_program_in_path(tools[i]);
		if (!path) {
			auto text = g_strdup_printf("%s is not installed, but it is needed for this.", tools[i]);
			fetch_failed(text, NULL);
			g_free(text);
			return;
		}
		g_free(path);
	}
	gtk_label_set_text(GTK_LABEL(fetch_label), "Downloading the package list of the main branch from GitHub…");
	const char *argv[] = { TIPI, "update", NULL };
	run(argv, FALSE, NULL, fetched);
}

static const char *state_text(unit *u)
{
	switch (u->state) {
	case WAITING:
		return "Waiting";
	case BUILDING:
		return "Building…";
	case BUILT:
		return "Built";
	case FAILED:
		return "Failed";
	case SKIPPED:
		return "Skipped";
	case DONE:
		return u->helper ? "Installed for building" : "Installed";
	default:
		return "Not installed";
	}
}

static void set_state(unit *u, int state, const char *why)
{
	u->state = state;
	if (why) {
		g_free(u->why);
		u->why = g_strdup(why);
	}
	if (!u->status)
		return;
	auto text = u->why && (state == FAILED || state == SKIPPED || state == NOT_DONE) ? g_strdup_printf("%s: %s", state_text(u), u->why)
			: g_strdup(state_text(u));
	gtk_label_set_text(GTK_LABEL(u->status), text);
	gtk_widget_set_tooltip_text(u->status, text);
	g_free(text);
	gtk_widget_remove_css_class(u->status, "error");
	gtk_widget_remove_css_class(u->status, "success");
	if (state == FAILED || state == NOT_DONE)
		gtk_widget_add_css_class(u->status, "error");
	if (state == DONE)
		gtk_widget_add_css_class(u->status, "success");
}

static gboolean any_named(GPtrArray *names, const char *const *list)
{
	for (guint i = 0; i < names->len; i++)
		for (auto l = list; *l; l++)
			if (g_pattern_match_simple(*l, names->pdata[i]))
				return TRUE;
	return FALSE;
}

static void finish(const char *headline)
{
	finished = TRUE;
	in_root = FALSE;
	gtk_spinner_set_spinning(GTK_SPINNER(build_spinner), FALSE);
	gtk_widget_set_visible(build_spinner, FALSE);
	gtk_widget_set_sensitive(build_cancel, TRUE);
	gtk_button_set_label(GTK_BUTTON(build_cancel), "_Close");
	GPtrArray *done = g_ptr_array_new(), *bad = g_ptr_array_new(), *extra = g_ptr_array_new(), *names = g_ptr_array_new();
	for (guint i = 0; order && i < order->len; i++) {
		unit *u = order->pdata[i];
		if (u->helper) {
			if (u->state == DONE)
				g_ptr_array_add(extra, u->base);
			continue;
		}
		g_ptr_array_add(u->state == DONE ? done : bad, u->base);
		if (u->state == DONE)
			g_ptr_array_extend(names, u->names, NULL, NULL);
	}
	auto text = g_string_new(headline);
	append_list(text, "Upgraded:", done);
	append_list(text, "Not upgraded:", bad);
	append_list(text, "Installed because building needed it:", extra);
	if (full_disk)
		g_string_append_printf(text, "\nThe disk got full in %s while building. Free up some space there and try again.", full_disk);
	const char *restart[] = { "glibc", "systemd*", "linux*", "dbus*", "tinyhat-system", "tinyhat-mountroot", "kmscon", "seatd", "iwd", "bluez*",
		"pipewire*", "wireplumber", "mesa", "libdrm", "filesystem", NULL };
	const char *relogin[] = { "dwl", "wlroots*", "tinyhat-desktop", "tinyhat-gtk-theme", "fuzzel", "foot", "gtk4", "glib2", "wayland", "libinput",
		"pixman", "fcft", "swaylock", "tinyhat-notify", NULL };
	if (any_named(names, restart))
		g_string_append(text, "\nRestart the computer to start using the new versions.");
	else if (any_named(names, relogin))
		g_string_append(text, "\nLog out and in again (or restart) to start using the new desktop.");
	else if (done->len)
		g_string_append(text, "\nPrograms that are running keep the old version until they are started again.");
	gtk_label_set_text(GTK_LABEL(build_label), text->str);
	append_log("== ");
	append_log(text->str);
	append_log("\n");
	g_string_free(text, TRUE);
	g_ptr_array_unref(done);
	g_ptr_array_unref(bad);
	g_ptr_array_unref(extra);
	g_ptr_array_unref(names);
	g_clear_object(&log_file);
}

static GtkWidget *status_row(unit *u)
{
	auto row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
	gtk_widget_set_margin_top(row, 4);
	gtk_widget_set_margin_bottom(row, 4);
	gtk_widget_set_margin_start(row, 6);
	gtk_widget_set_margin_end(row, 6);
	auto markup = u->helper ? g_markup_printf_escaped("<b>%s</b>  %s  <small>(needed for building)</small>", u->base, u->version)
			: g_markup_printf_escaped("<b>%s</b>  %s", u->base, u->version);
	auto name = gtk_label_new(NULL);
	gtk_label_set_markup(GTK_LABEL(name), markup);
	g_free(markup);
	gtk_label_set_xalign(GTK_LABEL(name), 0);
	u->status = gtk_label_new(NULL);
	gtk_label_set_xalign(GTK_LABEL(u->status), 1);
	gtk_label_set_ellipsize(GTK_LABEL(u->status), PANGO_ELLIPSIZE_END);
	gtk_widget_set_hexpand(u->status, TRUE);
	gtk_box_append(GTK_BOX(row), name);
	gtk_box_append(GTK_BOX(row), u->status);
	set_state(u, WAITING, NULL);
	return row;
}

static void finish_building(int state, const char *why)
{
	for (guint i = 0; i < order->len; i++) {
		unit *u = order->pdata[i];
		if (u->state == BUILDING)
			set_state(u, state, why);
	}
}

static void tipi_line(const char *line)
{
	char base[256], version[256];
	if (sscanf(line, ":: building %255s %255s from main", base, version) == 2) {
		finish_building(BUILT, NULL);
		auto u = find_unit(order, base);
		if (!u) {
			u = new_unit(base, version);
			u->helper = TRUE;
			g_ptr_array_add(units, u);
			g_ptr_array_insert(order, 0, u);
			gtk_list_box_insert(GTK_LIST_BOX(build_list), status_row(u), 0);
		}
		set_state(u, BUILDING, NULL);
		auto text = g_strdup_printf("Building %s%s…", base, u->helper ? ", which building the others needs" : "");
		gtk_label_set_text(GTK_LABEL(build_label), text);
		g_free(text);
		in_root = FALSE;
		gtk_widget_set_sensitive(build_cancel, !stop_requested);
	} else if (sscanf(line, "tipi: building %255s failed", base) == 1) {
		auto u = find_unit(order, base);
		if (u && running && running->nospace) {
			dev_t dev;
			auto mount = mount_of(tipi_dir, &dev);
			auto why = g_strdup_printf("the disk ran out of space in %s", mount);
			set_state(u, FAILED, why);
			g_free(why);
			g_free(full_disk);
			full_disk = mount;
		} else if (u) {
			set_state(u, FAILED, "see the log");
		}
	} else if (g_str_has_prefix(line, ":: installing as root: ")) {
		finish_building(BUILT, NULL);
		in_root = TRUE;
		gtk_label_set_text(GTK_LABEL(build_label), "Installing. Type your password if it is asked for.");
		gtk_widget_set_sensitive(build_cancel, FALSE);
	} else if (sscanf(line, ":: installing what building %255s needs", base) == 1) {
		auto text = g_strdup_printf("Installing what building %s needs…", base);
		gtk_label_set_text(GTK_LABEL(build_label), text);
		g_free(text);
	}
}

static void installed_done(job *j, int status)
{
	gboolean stopped = stop_requested || j->cancelled;
	finish_building(stopped ? FAILED : BUILT, stopped ? "stopped" : NULL);
	auto db = read_local(LOCAL_DB);
	int ok = 0, bad = 0, helped = 0;
	for (guint i = 0; i < order->len; i++) {
		unit *u = order->pdata[i];
		gboolean all = u->names->len > 0;
		for (guint k = 0; k < u->names->len; k++) {
			installed *p = g_hash_table_lookup(db, u->names->pdata[k]);
			if (!p || strcmp(p->version, u->version))
				all = FALSE;
		}
		if (u->helper) {
			GHashTableIter it;
			gpointer value;
			g_hash_table_iter_init(&it, db);
			while (g_hash_table_iter_next(&it, NULL, &value)) {
				installed *p = value;
				if (p->base && !strcmp(p->base, u->base) && !strcmp(p->version, u->version))
					all = TRUE;
			}
		}
		if (all) {
			set_state(u, DONE, NULL);
			u->helper ? helped++ : ok++;
		} else if (!u->helper) {
			bad++;
			if (u->state == WAITING)
				set_state(u, stopped ? SKIPPED : NOT_DONE, stopped ? "stopped" : "tipi did not build it (see the log)");
			else if (u->state == BUILT)
				set_state(u, NOT_DONE, status ? "tipi could not install it (see the log)" : "the installed version is not the new one");
		} else if (u->state == BUILT) {
			set_state(u, NOT_DONE, "tipi could not install it (see the log)");
		}
	}
	g_hash_table_unref(db);
	if (stopped)
		finish(ok || helped ? "Stopped. Only some packages were installed." : "Stopped. Nothing was installed.");
	else
		finish(!bad ? "Done." : ok ? "Some packages could not be installed." : "The packages could not be installed.");
}

static void begin_build(void)
{
	g_clear_pointer(&order, g_ptr_array_unref);
	order = g_ptr_array_new();
	auto argv = g_ptr_array_new();
	for (auto s = (const char *[]){ TIPI, "install", "--yes", NULL }; *s; s++)
		g_ptr_array_add(argv, (gpointer)*s);
	GtkWidget *child;
	while ((child = gtk_widget_get_first_child(build_list)))
		gtk_list_box_remove(GTK_LIST_BOX(build_list), child);
	for (guint i = 0; i < units->len; i++) {
		unit *u = units->pdata[i];
		u->status = NULL;
		g_clear_pointer(&u->why, g_free);
		if (!u->selected)
			continue;
		g_ptr_array_add(order, u);
		gtk_list_box_append(GTK_LIST_BOX(build_list), status_row(u));
		g_ptr_array_extend(argv, u->names, NULL, NULL);
	}
	g_ptr_array_add(argv, NULL);
	g_mkdir_with_parents(log_dir, 0755);
	auto path = g_build_filename(log_dir, "upgrade.log", NULL);
	auto file = g_file_new_for_path(path);
	g_clear_object(&log_file);
	log_file = G_OUTPUT_STREAM(g_file_replace(file, NULL, FALSE, G_FILE_CREATE_NONE, NULL, NULL));
	g_object_unref(file);
	g_free(path);
	finished = FALSE;
	stop_requested = FALSE;
	in_root = FALSE;
	g_clear_pointer(&full_disk, g_free);
	gtk_widget_set_visible(build_spinner, TRUE);
	gtk_spinner_set_spinning(GTK_SPINNER(build_spinner), TRUE);
	gtk_widget_set_sensitive(build_cancel, TRUE);
	gtk_button_set_label(GTK_BUTTON(build_cancel), "_Stop");
	gtk_label_set_text(GTK_LABEL(build_label), "Downloading the files of the picked packages…");
	gtk_stack_set_visible_child_name(GTK_STACK(stack), "build");
	run((const char *const *)argv->pdata, FALSE, tipi_line, installed_done);
	g_ptr_array_unref(argv);
}

static void space_answer(GObject *src, GAsyncResult *res, gpointer data)
{
	(void)data;
	if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL) == 1)
		begin_build();
}

static void build_clicked(GtkButton *b, gpointer data)
{
	(void)b;
	(void)data;
	auto sel = selected();
	fsneed f[2] = { 0 };
	int n = space_needs(sel, f);
	g_ptr_array_unref(sel);
	auto detail = g_string_new(NULL);
	for (int i = 0; i < n; i++) {
		if (too_little(&f[i])) {
			guint64 want = f[i].need + MAX(f[i].need / 10, 100 * MIB);
			char *need = g_format_size(f[i].need), *avail = g_format_size(f[i].avail), *shortby = g_format_size(want - MIN(want, f[i].avail));
			g_string_append_printf(detail, "%s%s needs about %s in %s, but only %s is free there: %s short, counting some room to spare.",
					detail->len ? "\n\n" : "", n == 1 ? "Building and installing" : i == 0 ? "Building" : "Installing", need, f[i].mount, avail,
					shortby);
			g_free(need);
			g_free(avail);
			g_free(shortby);
		}
		g_free(f[i].mount);
	}
	if (!detail->len) {
		g_string_free(detail, TRUE);
		begin_build();
		return;
	}
	g_string_append(detail, "\n\nThe estimate is rough. If the disk gets full, the build stops and nothing is installed for that package.");
	auto d = gtk_alert_dialog_new("Not enough free disk space");
	gtk_alert_dialog_set_detail(d, detail->str);
	gtk_alert_dialog_set_buttons(d, (const char *[]){ "Cancel", "Build anyway", NULL });
	gtk_alert_dialog_set_cancel_button(d, 0);
	gtk_alert_dialog_set_default_button(d, 0);
	gtk_alert_dialog_choose(d, GTK_WINDOW(win), NULL, space_answer, NULL);
	g_object_unref(d);
	g_string_free(detail, TRUE);
}

static void fetch_cancel_clicked(GtkButton *b, gpointer data)
{
	(void)b;
	(void)data;
	if (running) {
		stop_running();
		return;
	}
	close_window();
}

static void build_cancel_clicked(GtkButton *b, gpointer data)
{
	(void)b;
	(void)data;
	if (finished) {
		close_window();
		return;
	}
	stop_requested = TRUE;
	gtk_widget_set_sensitive(build_cancel, FALSE);
	gtk_label_set_text(GTK_LABEL(build_label), "Stopping…");
	stop_running();
}

static gboolean close_request(GtkWindow *w, gpointer data)
{
	(void)w;
	(void)data;
	if (running && in_root)
		return TRUE;
	stopping = TRUE;
	stop_running();
	return FALSE;
}

static char *warn_seen_path(void)
{
	return g_build_filename(g_get_user_state_dir(), "tinyhat", "upgrade-main-warned", NULL);
}

static gboolean warn_wanted(void)
{
	g_autofree char *off = g_build_filename(g_get_user_config_dir(), "tinyhat", "no-first-help", NULL);
	g_autofree char *seen = warn_seen_path();
	return !g_file_test(off, G_FILE_TEST_EXISTS) && !g_file_test(seen, G_FILE_TEST_EXISTS);
}

static void warn_continue(void)
{
	g_autofree char *seen = warn_seen_path();
	g_autofree char *dir = g_path_get_dirname(seen);
	if (!g_mkdir_with_parents(dir, 0755))
		g_file_set_contents(seen, "", 0, NULL);
	fetch_start();
}

static GtkWidget *warn_page(void)
{
	auto box = page_box();
	auto icon = gtk_image_new_from_icon_name("dialog-warning");
	gtk_image_set_pixel_size(GTK_IMAGE(icon), 64);
	gtk_box_append(GTK_BOX(box), icon);
	auto title = gtk_label_new("Experimental development packages");
	gtk_widget_add_css_class(title, "title-2");
	gtk_box_append(GTK_BOX(box), title);
	gtk_box_append(GTK_BOX(box), wrap_label("This downloads the newest package files from the main branch of Tiny Hat on GitHub, builds the "
			"installed packages that are newer there, and installs them."));
	gtk_box_append(GTK_BOX(box), wrap_label("These are experimental development packages that have not been tested like a release. They "
			"might not work, and they can break programs or the whole desktop."));
	gtk_box_append(GTK_BOX(box), wrap_label("The packages are built on this computer. That can take a long time on slow PCs."));
	auto spacer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_vexpand(spacer, TRUE);
	gtk_box_append(GTK_BOX(box), spacer);
	auto row = button_row();
	auto cancel = gtk_button_new_with_mnemonic("_Cancel");
	auto go = gtk_button_new_with_mnemonic("C_ontinue");
	gtk_widget_add_css_class(go, "destructive-action");
	g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(close_window), NULL);
	g_signal_connect_swapped(go, "clicked", G_CALLBACK(warn_continue), NULL);
	gtk_box_append(GTK_BOX(row), cancel);
	gtk_box_append(GTK_BOX(row), go);
	gtk_box_append(GTK_BOX(box), row);
	gtk_window_set_default_widget(GTK_WINDOW(win), cancel);
	gtk_widget_grab_focus(cancel);
	return box;
}

static GtkWidget *fetch_page(void)
{
	auto box = page_box();
	auto spacer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_vexpand(spacer, TRUE);
	gtk_box_append(GTK_BOX(box), spacer);
	fetch_spinner = gtk_spinner_new();
	gtk_widget_set_size_request(fetch_spinner, 32, 32);
	gtk_box_append(GTK_BOX(box), fetch_spinner);
	fetch_label = gtk_label_new(NULL);
	gtk_label_set_wrap(GTK_LABEL(fetch_label), TRUE);
	gtk_label_set_justify(GTK_LABEL(fetch_label), GTK_JUSTIFY_CENTER);
	gtk_box_append(GTK_BOX(box), fetch_label);
	fetch_detail = gtk_label_new(NULL);
	gtk_label_set_wrap(GTK_LABEL(fetch_detail), TRUE);
	gtk_label_set_wrap_mode(GTK_LABEL(fetch_detail), PANGO_WRAP_WORD_CHAR);
	gtk_label_set_xalign(GTK_LABEL(fetch_detail), 0);
	gtk_label_set_selectable(GTK_LABEL(fetch_detail), TRUE);
	gtk_widget_add_css_class(fetch_detail, "monospace");
	gtk_box_append(GTK_BOX(box), fetch_detail);
	spacer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_vexpand(spacer, TRUE);
	gtk_box_append(GTK_BOX(box), spacer);
	auto row = button_row();
	fetch_cancel = gtk_button_new_with_mnemonic("_Cancel");
	fetch_retry = gtk_button_new_with_mnemonic("_Try again");
	gtk_widget_add_css_class(fetch_retry, "suggested-action");
	g_signal_connect(fetch_cancel, "clicked", G_CALLBACK(fetch_cancel_clicked), NULL);
	g_signal_connect_swapped(fetch_retry, "clicked", G_CALLBACK(fetch_start), NULL);
	gtk_box_append(GTK_BOX(row), fetch_cancel);
	gtk_box_append(GTK_BOX(row), fetch_retry);
	gtk_box_append(GTK_BOX(box), row);
	return box;
}

static GtkWidget *scrolled(GtkWidget *child)
{
	auto sw = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), child);
	gtk_widget_set_vexpand(sw, TRUE);
	return sw;
}

static GtkWidget *pick_page(void)
{
	auto box = page_box();
	pick_title = wrap_label(NULL);
	gtk_box_append(GTK_BOX(box), pick_title);
	pick_list = gtk_list_box_new();
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(pick_list), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(pick_list, "boxed-list");
	gtk_box_append(GTK_BOX(box), scrolled(pick_list));
	space_label = wrap_label(NULL);
	gtk_box_append(GTK_BOX(box), space_label);
	auto row = button_row();
	auto close = gtk_button_new_with_mnemonic("_Close");
	build_button = gtk_button_new_with_mnemonic("_Build and install");
	gtk_widget_add_css_class(build_button, "suggested-action");
	g_signal_connect_swapped(close, "clicked", G_CALLBACK(close_window), NULL);
	g_signal_connect(build_button, "clicked", G_CALLBACK(build_clicked), NULL);
	gtk_box_append(GTK_BOX(row), close);
	gtk_box_append(GTK_BOX(row), build_button);
	gtk_box_append(GTK_BOX(box), row);
	return box;
}

static GtkWidget *none_page(void)
{
	auto box = page_box();
	auto spacer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_vexpand(spacer, TRUE);
	gtk_box_append(GTK_BOX(box), spacer);
	auto title = gtk_label_new("Nothing to upgrade");
	gtk_widget_add_css_class(title, "title-2");
	gtk_box_append(GTK_BOX(box), title);
	none_label = gtk_label_new(NULL);
	gtk_label_set_wrap(GTK_LABEL(none_label), TRUE);
	gtk_label_set_justify(GTK_LABEL(none_label), GTK_JUSTIFY_CENTER);
	gtk_box_append(GTK_BOX(box), none_label);
	spacer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_vexpand(spacer, TRUE);
	gtk_box_append(GTK_BOX(box), spacer);
	auto row = button_row();
	auto close = gtk_button_new_with_mnemonic("_Close");
	g_signal_connect_swapped(close, "clicked", G_CALLBACK(close_window), NULL);
	gtk_box_append(GTK_BOX(row), close);
	gtk_box_append(GTK_BOX(box), row);
	return box;
}

static GtkWidget *build_page(void)
{
	auto box = page_box();
	build_list = gtk_list_box_new();
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(build_list), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(build_list, "boxed-list");
	auto top = scrolled(build_list);
	gtk_widget_set_vexpand(top, FALSE);
	gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(top), 160);
	gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(top), TRUE);
	gtk_box_append(GTK_BOX(box), top);
	log_view = gtk_text_view_new();
	gtk_text_view_set_editable(GTK_TEXT_VIEW(log_view), FALSE);
	gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(log_view), FALSE);
	gtk_text_view_set_monospace(GTK_TEXT_VIEW(log_view), TRUE);
	gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(log_view), GTK_WRAP_WORD_CHAR);
	auto buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(log_view));
	GtkTextIter end;
	gtk_text_buffer_get_end_iter(buf, &end);
	log_end = gtk_text_buffer_create_mark(buf, NULL, &end, FALSE);
	auto sw = scrolled(log_view);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_box_append(GTK_BOX(box), sw);
	auto bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	build_spinner = gtk_spinner_new();
	gtk_widget_set_valign(build_spinner, GTK_ALIGN_START);
	build_label = wrap_label(NULL);
	gtk_widget_set_hexpand(build_label, TRUE);
	build_cancel = gtk_button_new_with_mnemonic("_Stop");
	gtk_widget_set_valign(build_cancel, GTK_ALIGN_END);
	g_signal_connect(build_cancel, "clicked", G_CALLBACK(build_cancel_clicked), NULL);
	gtk_box_append(GTK_BOX(bottom), build_spinner);
	gtk_box_append(GTK_BOX(bottom), build_label);
	gtk_box_append(GTK_BOX(bottom), build_cancel);
	gtk_box_append(GTK_BOX(box), bottom);
	return box;
}

static void activate(GtkApplication *a, gpointer data)
{
	(void)data;
	if (win) {
		gtk_window_present(GTK_WINDOW(win));
		return;
	}
	win = gtk_application_window_new(a);
	gtk_window_set_title(GTK_WINDOW(win), "Upgrade Tiny Hat to main");
	gtk_window_set_default_size(GTK_WINDOW(win), 720, 560);
	g_signal_connect(win, "close-request", G_CALLBACK(close_request), NULL);
	stack = gtk_stack_new();
	gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	gtk_window_set_child(GTK_WINDOW(win), stack);
	log_dir = g_build_filename(g_get_user_cache_dir(), "tinyhat", "upgrade-main", NULL);
	tipi_dir = g_build_filename(g_get_user_cache_dir(), "tipi", NULL);
	gtk_stack_add_named(GTK_STACK(stack), warn_page(), "warn");
	gtk_stack_add_named(GTK_STACK(stack), fetch_page(), "fetch");
	gtk_stack_add_named(GTK_STACK(stack), pick_page(), "pick");
	gtk_stack_add_named(GTK_STACK(stack), none_page(), "none");
	gtk_stack_add_named(GTK_STACK(stack), build_page(), "build");
	gtk_stack_set_visible_child_name(GTK_STACK(stack), "warn");
	gtk_window_present(GTK_WINDOW(win));
	if (geteuid() != 0 && !warn_wanted())
		fetch_start();
	if (geteuid() == 0) {
		auto d = gtk_alert_dialog_new("Run this as your own user, not as root");
		gtk_alert_dialog_set_detail(d, "The packages are built as your user. The password is asked for when they are installed.");
		gtk_alert_dialog_show(d, GTK_WINDOW(win));
		g_object_unref(d);
		gtk_widget_set_sensitive(stack, FALSE);
	}
}

int main(int argc, char *argv[])
{
	app = gtk_application_new("org.tinyhat.UpgradeMain", G_APPLICATION_DEFAULT_FLAGS);
	g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
	int status = g_application_run(G_APPLICATION(app), argc, argv);
	g_object_unref(app);
	return status;
}
