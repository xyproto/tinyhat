#define _GNU_SOURCE
#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <gtk/gtk.h>
#include <linux/landlock.h>
#include <pthread.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>

enum { LAYOUT_FOLDER = 1, LAYOUT_FILE, LAYOUT_MANY, LAYOUT_RAW };

typedef struct {
	char *path, *name, *stem, *top, *raw_name, *error, *target, *password, *show;
	GPtrArray *files;
	GFile *dir;
	int layout, permille, running, close_after, skip_existing, made_target, skipped, kept;
	guint nfiles, ndirs, timer;
	gint64 bytes;
	gboolean encrypted;
	GCancellable *cancel;
	GtkWidget *win, *stack, *dir_label, *folder_check, *note, *pass_entry, *pass_row, *extract_button;
	GtkWidget *progress, *progress_label, *done_label, *error_label, *open_button;
} app;

static app A;

static const char *const archive_suffixes[] = {
	".tar.gz", ".tar.bz2", ".tar.xz", ".tar.zst", ".tar.lz", ".tar.lz4", ".tar.lzma", ".tar.lzo", ".tar.Z",
	".tgz", ".tbz", ".tbz2", ".txz", ".tzst", ".tar", ".zip", ".jar", ".7z", ".rar", ".cpio", ".lha", ".lzh",
	".arj", ".cab", ".xar", ".deb", ".rpm", ".iso", NULL,
};

static const char *const raw_suffixes[] = { ".gz", ".bz2", ".xz", ".zst", ".lz", ".lz4", ".lzma", ".lzo", ".Z", NULL };

static const char *suffix_in(const char *name, const char *const *list)
{
	size_t len = strlen(name);
	for (int i = 0; list[i]; i++) {
		size_t n = strlen(list[i]);
		if (len > n && !g_ascii_strcasecmp(name + len - n, list[i]))
			return name + len - n;
	}
	return NULL;
}

static char *stem_of(const char *name)
{
	const char *s = suffix_in(name, archive_suffixes);
	if (!s)
		s = suffix_in(name, raw_suffixes);
	if (!s)
		s = strrchr(name, '.');
	if (!s || s == name)
		return g_strdup(name);
	return g_strndup(name, (gsize)(s - name));
}

static const char *clean(const char *p)
{
	for (;;) {
		if (p[0] == '.' && p[1] == '/')
			p += 2;
		else if (p[0] == '/')
			p++;
		else
			return p;
	}
}

static gboolean junk(const char *p)
{
	return !strcmp(p, "__MACOSX") || g_str_has_prefix(p, "__MACOSX/");
}

static const char *entry_path(struct archive_entry *e)
{
	const char *p = archive_entry_pathname_utf8(e);
	return p ? p : archive_entry_pathname(e);
}

static struct archive *open_archive(const char *password, char **err)
{
	struct archive *a = archive_read_new();
	archive_read_support_filter_all(a);
	archive_read_support_format_7zip(a);
	archive_read_support_format_ar(a);
	archive_read_support_format_cab(a);
	archive_read_support_format_cpio(a);
	archive_read_support_format_iso9660(a);
	archive_read_support_format_lha(a);
	archive_read_support_format_rar(a);
	archive_read_support_format_rar5(a);
	archive_read_support_format_tar(a);
	archive_read_support_format_xar(a);
	archive_read_support_format_zip(a);
	archive_read_support_format_raw(a);
	if (password && *password)
		archive_read_add_passphrase(a, password);
	if (archive_read_open_filename(a, A.path, 65536) != ARCHIVE_OK) {
		*err = g_strdup(archive_error_string(a) ? archive_error_string(a) : "The archive could not be opened.");
		archive_read_free(a);
		return NULL;
	}
	return a;
}

static char *home_path(const char *path)
{
	const char *home = g_get_home_dir();
	size_t n = strlen(home);
	if (!strncmp(path, home, n) && (path[n] == '/' || !path[n]))
		return g_strconcat("~", path + n, NULL);
	return g_strdup(path);
}

static char *size_text(gint64 bytes)
{
	return g_format_size((guint64)bytes);
}

static void list_thread(GTask *task, gpointer src, gpointer data, GCancellable *c)
{
	(void)src;
	(void)data;
	char *err = NULL;
	struct archive *a = open_archive(NULL, &err);
	struct archive_entry *e;
	GHashTable *tops;
	gboolean topdir = FALSE;
	int r;
	if (!a) {
		A.error = err;
		g_task_return_boolean(task, FALSE);
		return;
	}
	tops = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	while (!g_cancellable_is_cancelled(c) && ((r = archive_read_next_header(a, &e)) == ARCHIVE_OK || r == ARCHIVE_WARN)) {
		const char *p = clean(entry_path(e));
		size_t k;
		if (!*p || junk(p)) {
			archive_read_data_skip(a);
			continue;
		}
		if (archive_entry_is_encrypted(e))
			A.encrypted = TRUE;
		k = strcspn(p, "/");
		g_hash_table_add(tops, g_strndup(p, k));
		if (p[k] || archive_entry_filetype(e) == AE_IFDIR)
			topdir = TRUE;
		if (archive_entry_filetype(e) == AE_IFDIR) {
			A.ndirs++;
		} else {
			A.nfiles++;
			A.bytes += archive_entry_size(e) > 0 ? archive_entry_size(e) : 0;
			g_ptr_array_add(A.files, g_strdup(p));
		}
		if (archive_read_data_skip(a) == ARCHIVE_FATAL) {
			r = ARCHIVE_FATAL;
			break;
		}
	}
	if (r == ARCHIVE_FATAL)
		A.error = g_strdup(archive_error_string(a) ? archive_error_string(a) : "The archive is damaged.");
	else if (archive_format(a) == ARCHIVE_FORMAT_RAW) {
		if (archive_filter_count(a) <= 1)
			A.error = g_strdup("This is not an archive or a compressed file.");
		else {
			A.layout = LAYOUT_RAW;
			A.raw_name = g_strdup(A.stem);
			g_ptr_array_set_size(A.files, 0);
			g_ptr_array_add(A.files, g_strdup(A.stem));
		}
	} else if (g_hash_table_size(tops) == 0)
		A.error = g_strdup("The archive is empty.");
	else if (g_hash_table_size(tops) == 1) {
		GHashTableIter it;
		gpointer key;
		g_hash_table_iter_init(&it, tops);
		g_hash_table_iter_next(&it, &key, NULL);
		A.top = g_strdup(key);
		A.layout = topdir ? LAYOUT_FOLDER : LAYOUT_FILE;
	} else
		A.layout = LAYOUT_MANY;
	if (A.encrypted == FALSE && archive_read_has_encrypted_entries(a) > 0)
		A.encrypted = TRUE;
	g_hash_table_unref(tops);
	archive_read_free(a);
	g_task_return_boolean(task, A.error == NULL);
}

static char *new_folder_path(void)
{
	char *base = g_file_get_path(A.dir), *p = g_build_filename(base, A.stem, NULL);
	for (int i = 2; g_file_test(p, G_FILE_TEST_EXISTS); i++) {
		char *n = g_strdup_printf("%s %d", A.stem, i);
		g_free(p);
		p = g_build_filename(base, n, NULL);
		g_free(n);
	}
	g_free(base);
	return p;
}

static gboolean use_new_folder(void)
{
	return A.layout == LAYOUT_MANY && gtk_check_button_get_active(GTK_CHECK_BUTTON(A.folder_check));
}

static void refresh(void)
{
	char *dir = g_file_get_path(A.dir), *shown = home_path(dir), *t;
	gtk_label_set_text(GTK_LABEL(A.dir_label), shown);
	if (A.layout == LAYOUT_MANY) {
		char *folder = new_folder_path(), *base = g_path_get_basename(folder);
		t = g_strdup_printf("Put the files in a new folder named “%s”", base);
		gtk_check_button_set_label(GTK_CHECK_BUTTON(A.folder_check), t);
		g_free(t);
		g_free(base);
		g_free(folder);
	}
	if (A.layout == LAYOUT_FOLDER) {
		char *there = g_build_filename(dir, A.top, NULL);
		t = g_file_test(there, G_FILE_TEST_IS_DIR)
			? g_strdup_printf("The files are in a folder named “%s”, and a folder with that name is already here.", A.top)
			: g_strdup_printf("The files are in a folder named “%s”, which will be made here.", A.top);
		gtk_label_set_text(GTK_LABEL(A.note), t);
		g_free(t);
		g_free(there);
	}
	g_free(shown);
	g_free(dir);
}

static void on_folder_chosen(GObject *src, GAsyncResult *res, gpointer data)
{
	(void)data;
	GFile *f = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(src), res, NULL);
	if (f) {
		g_object_unref(A.dir);
		A.dir = f;
		refresh();
	}
}

static void on_choose(GtkButton *b, gpointer data)
{
	(void)b;
	(void)data;
	GtkFileDialog *d = gtk_file_dialog_new();
	gtk_file_dialog_set_title(d, "Extract to");
	gtk_file_dialog_set_accept_label(d, "Extract here");
	gtk_file_dialog_set_initial_folder(d, A.dir);
	gtk_file_dialog_select_folder(d, GTK_WINDOW(A.win), NULL, on_folder_chosen, NULL);
	g_object_unref(d);
}

static int remove_one(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st;
	(void)ftw;
	return flag == FTW_DP ? rmdir(path) : unlink(path);
}

static void remove_made_target(void)
{
	if (A.made_target && A.target)
		nftw(A.target, remove_one, 16, FTW_DEPTH | FTW_PHYS);
}

static gboolean exists_here(const char *rel, mode_t type)
{
	struct stat st;
	if (lstat(rel, &st) != 0)
		return FALSE;
	return !(S_ISDIR(st.st_mode) && type == AE_IFDIR);
}

static int in_ram(const char *path, int depth)
{
	char line[4096], mp[2048], type[64], opts[2048], best_type[64] = "", best_opts[2048] = "";
	size_t best = 0;
	FILE *f = depth > 4 ? NULL : fopen("/proc/self/mountinfo", "re");
	if (!f)
		return 0;
	while (fgets(line, sizeof line, f)) {
		char *dash = strstr(line, " - ");
		size_t l;
		if (!dash || sscanf(line, "%*s %*s %*s %*s %2047s", mp) != 1 || sscanf(dash + 3, "%63s %*s %2047s", type, opts) != 2)
			continue;
		l = strlen(mp);
		if (strncmp(path, mp, l) || (l > 1 && path[l] != '/' && path[l] != '\0') || l < best)
			continue;
		best = l;
		g_strlcpy(best_type, type, sizeof best_type);
		g_strlcpy(best_opts, opts, sizeof best_opts);
	}
	fclose(f);
	if (!strcmp(best_type, "tmpfs") || !strcmp(best_type, "ramfs"))
		return 1;
	if (!strcmp(best_type, "overlay")) {
		char *up = strstr(best_opts, "upperdir=");
		if (up) {
			up += 9;
			up[strcspn(up, ",")] = '\0';
			return in_ram(up, depth + 1);
		}
	}
	return 0;
}

static long long meminfo(const char *key)
{
	char line[256];
	long long v = -1;
	size_t n = strlen(key);
	FILE *f = fopen("/proc/meminfo", "re");
	while (f && fgets(line, sizeof line, f))
		if (!strncmp(line, key, n) && line[n] == ':') {
			v = atoll(line + n + 1) * 1024;
			break;
		}
	if (f)
		fclose(f);
	return v;
}

static long long room(const char *dir, int *ram)
{
	struct statvfs v;
	char *real = realpath(dir, NULL);
	long long have = -1;
	*ram = 0;
	if (real && statvfs(real, &v) == 0)
		have = (long long)v.f_bavail * (long long)v.f_frsize;
	if (real && in_ram(real, 0)) {
		long long avail = meminfo("MemAvailable"), total = meminfo("MemTotal");
		long long spare = avail - MAX(96LL * 1048576, total / 5);
		*ram = 1;
		if (avail >= 0 && (have < 0 || spare < have))
			have = MAX(spare, 0);
	}
	free(real);
	return have;
}

static char *room_text(long long need, long long have, int ram)
{
	char *n = g_format_size((guint64)need), *h = g_format_size((guint64)MAX(have, 0)), *t;
	t = ram ? g_strdup_printf("There is not enough room: the files need %s, but only %s of memory can be spared. "
				  "Tiny Hat keeps this folder in memory. Choose a folder on a disk.", n, h)
		: g_strdup_printf("There is not enough room: the files need %s, but only %s is free. Choose another folder.", n, h);
	g_free(n);
	g_free(h);
	return t;
}

static void confine(const char *dir)
{
	struct landlock_ruleset_attr attr = { 0 };
	struct landlock_path_beneath_attr rule = { 0 };
	long abi = syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
	int rs, fd;
	if (abi < 1)
		return;
	attr.handled_access_fs = LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_REMOVE_DIR |
				 LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_MAKE_CHAR |
				 LANDLOCK_ACCESS_FS_MAKE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SOCK |
				 LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK | LANDLOCK_ACCESS_FS_MAKE_SYM;
	if (abi >= 2)
		attr.handled_access_fs |= LANDLOCK_ACCESS_FS_REFER;
	if (abi >= 3)
		attr.handled_access_fs |= LANDLOCK_ACCESS_FS_TRUNCATE;
	if (abi >= 5)
		attr.handled_access_fs |= LANDLOCK_ACCESS_FS_IOCTL_DEV;
	if ((rs = (int)syscall(SYS_landlock_create_ruleset, &attr, sizeof(attr), 0)) < 0)
		return;
	if ((fd = open(dir, O_PATH | O_DIRECTORY | O_CLOEXEC)) >= 0) {
		rule.allowed_access = attr.handled_access_fs & ~(__u64)LANDLOCK_ACCESS_FS_IOCTL_DEV;
		rule.parent_fd = fd;
		if (syscall(SYS_landlock_add_rule, rs, LANDLOCK_RULE_PATH_BENEATH, &rule, 0) == 0 &&
		    prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 && syscall(SYS_landlock_restrict_self, rs, 0) != 0)
			g_warning("landlock: %s", g_strerror(errno));
		close(fd);
	}
	close(rs);
}

typedef struct {
	GCancellable *c;
	gboolean ok;
} Job;

static void *extract_confined(void *data)
{
	Job *j = data;
	GCancellable *c = j->c;
	char *err = NULL;
	struct archive *a, *w;
	struct archive_entry *e;
	gint64 done = 0, checked = 0;
	guint entries = 0;
	int r, flags = ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_SECURE_NODOTDOT |
		       ARCHIVE_EXTRACT_SECURE_SYMLINKS | ARCHIVE_EXTRACT_SECURE_NOABSOLUTEPATHS;
	if (chdir(A.target) != 0) {
		A.error = g_strdup_printf("Could not open the folder: %s", g_strerror(errno));
		return NULL;
	}
	confine(A.target);
	if (!(a = open_archive(A.password, &err))) {
		A.error = err;
		return NULL;
	}
	w = archive_write_disk_new();
	archive_write_disk_set_options(w, flags);
	archive_write_disk_set_standard_lookup(w);
	while (!err && !g_cancellable_is_cancelled(c) && ((r = archive_read_next_header(a, &e)) == ARCHIVE_OK || r == ARCHIVE_WARN)) {
		const char *p = A.layout == LAYOUT_RAW ? A.raw_name : clean(entry_path(e));
		const void *buf;
		size_t size;
		la_int64_t off;
		if (!*p || junk(p)) {
			archive_read_data_skip(a);
			continue;
		}
		entries++;
		archive_entry_copy_pathname(e, p);
		if (archive_entry_hardlink(e)) {
			char *hl = g_strdup(clean(archive_entry_hardlink(e)));
			archive_entry_copy_hardlink(e, hl);
			g_free(hl);
		}
		if (A.skip_existing && exists_here(p, archive_entry_filetype(e))) {
			A.kept++;
			archive_read_data_skip(a);
			continue;
		}
		if (archive_write_header(w, e) < ARCHIVE_WARN) {
			A.skipped++;
			archive_read_data_skip(a);
			continue;
		}
		while ((r = archive_read_data_block(a, &buf, &size, &off)) == ARCHIVE_OK) {
			if (archive_write_data_block(w, buf, size, off) < ARCHIVE_WARN) {
				err = g_strdup(archive_error_string(w));
				break;
			}
			done += (gint64)size;
			if (done - checked >= 16 * 1048576) {
				int ram;
				long long have = room(".", &ram);
				checked = done;
				if (have >= 0 && have < 8LL * 1048576) {
					err = room_text(done, have, ram);
					break;
				}
			}
			if (A.bytes > 0)
				g_atomic_int_set(&A.permille, (int)MIN(1000, done * 1000 / A.bytes));
			if (g_cancellable_is_cancelled(c))
				break;
		}
		if (!err && r < ARCHIVE_WARN && r != ARCHIVE_EOF)
			err = g_strdup(archive_error_string(a) ? archive_error_string(a) : "The archive is damaged.");
		if (archive_write_finish_entry(w) < ARCHIVE_WARN && !err)
			err = g_strdup(archive_error_string(w));
		if (A.bytes <= 0 && A.nfiles + A.ndirs > 0)
			g_atomic_int_set(&A.permille, (int)MIN(1000, entries * 1000 / (A.nfiles + A.ndirs)));
	}
	if (!err && r == ARCHIVE_FATAL)
		err = g_strdup(archive_error_string(a) ? archive_error_string(a) : "The archive is damaged.");
	archive_write_close(w);
	archive_write_free(w);
	archive_read_free(a);
	if (chdir("/") != 0)
		g_warning("chdir: %s", g_strerror(errno));
	A.error = err;
	j->ok = !err && !g_cancellable_is_cancelled(c);
	return NULL;
}

static void extract_thread(GTask *task, gpointer src, gpointer data, GCancellable *c)
{
	Job j = { c, FALSE };
	pthread_t t;
	(void)src;
	(void)data;
	if (pthread_create(&t, NULL, extract_confined, &j) != 0) {
		A.error = g_strdup("Could not start extracting.");
		g_task_return_boolean(task, FALSE);
		return;
	}
	pthread_join(t, NULL);
	g_task_return_boolean(task, j.ok);
}

static void show_error(const char *text)
{
	gtk_label_set_text(GTK_LABEL(A.error_label), text);
	gtk_stack_set_visible_child_name(GTK_STACK(A.stack), "error");
}

static gboolean tick(gpointer data)
{
	(void)data;
	int p = g_atomic_int_get(&A.permille);
	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(A.progress), p / 1000.0);
	return G_SOURCE_CONTINUE;
}

static void extract_done(GObject *src, GAsyncResult *res, gpointer data)
{
	(void)src;
	(void)data;
	gboolean ok = g_task_propagate_boolean(G_TASK(res), NULL);
	gboolean cancelled = g_cancellable_is_cancelled(A.cancel);
	A.running = 0;
	g_source_remove(A.timer);
	g_clear_object(&A.cancel);
	if (!ok) {
		char *t;
		gboolean wrong_password = A.error && A.encrypted && strstr(A.error, "assphrase");
		remove_made_target();
		if (A.close_after) {
			gtk_window_destroy(GTK_WINDOW(A.win));
			return;
		}
		if (wrong_password) {
			gtk_widget_set_visible(A.pass_row, TRUE);
			gtk_label_set_text(GTK_LABEL(A.note), "The password is not right. Try again.");
			gtk_widget_set_visible(A.note, TRUE);
			g_clear_pointer(&A.error, g_free);
			gtk_stack_set_visible_child_name(GTK_STACK(A.stack), "ask");
			gtk_window_set_default_widget(GTK_WINDOW(A.win), A.extract_button);
			gtk_widget_grab_focus(A.pass_entry);
			return;
		}
		t = cancelled ? g_strdup(A.made_target ? "Stopped. The new folder was removed again."
						       : "Stopped. Some of the files may already be extracted.")
			      : g_strdup_printf("The archive could not be extracted: %s%s", A.error ? A.error : "unknown error",
					A.made_target ? "\nThe new folder was removed again." : "");
		show_error(t);
		g_free(t);
		return;
	}
	{
		char *shown = home_path(A.show);
		GString *t = g_string_new(NULL);
		g_string_printf(t, "Extracted to\n%s", shown);
		if (A.kept)
			g_string_append_printf(t, "\n\n%d file%s that %s already there %s kept.", A.kept, A.kept == 1 ? "" : "s",
				A.kept == 1 ? "was" : "were", A.kept == 1 ? "was" : "were");
		if (A.skipped)
			g_string_append_printf(t, "\n\n%d item%s in the archive %s left out, because %s would be written outside the folder or could not be written.",
				A.skipped, A.skipped == 1 ? "" : "s", A.skipped == 1 ? "was" : "were", A.skipped == 1 ? "it" : "they");
		gtk_label_set_text(GTK_LABEL(A.done_label), t->str);
		g_string_free(t, TRUE);
		g_free(shown);
	}
	gtk_stack_set_visible_child_name(GTK_STACK(A.stack), "done");
	gtk_window_set_default_widget(GTK_WINDOW(A.win), A.open_button);
	gtk_widget_grab_focus(A.open_button);
	if (A.close_after)
		gtk_window_destroy(GTK_WINDOW(A.win));
}

static void start(void)
{
	GTask *t;
	char *label;
	A.cancel = g_cancellable_new();
	A.running = 1;
	A.skipped = 0;
	A.kept = 0;
	g_atomic_int_set(&A.permille, 0);
	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(A.progress), 0);
	label = g_strdup_printf("Extracting %s…", A.name);
	gtk_label_set_text(GTK_LABEL(A.progress_label), label);
	g_free(label);
	gtk_stack_set_visible_child_name(GTK_STACK(A.stack), "work");
	A.timer = g_timeout_add(100, tick, NULL);
	t = g_task_new(NULL, A.cancel, extract_done, NULL);
	g_task_run_in_thread(t, extract_thread);
	g_object_unref(t);
}

static void on_conflict(GObject *src, GAsyncResult *res, gpointer data)
{
	(void)data;
	int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL);
	if (choice == 1 || choice == 2) {
		A.skip_existing = choice == 1;
		start();
	}
}

static void on_extract(GtkButton *b, gpointer data)
{
	(void)b;
	(void)data;
	char *dir = g_file_get_path(A.dir);
	guint conflicts = 0;
	if (access(dir, W_OK) != 0) {
		char *shown = home_path(dir), *t = g_strdup_printf("Files cannot be written to %s. Choose another folder.", shown);
		gtk_label_set_text(GTK_LABEL(A.note), t);
		gtk_widget_set_visible(A.note, TRUE);
		g_free(t);
		g_free(shown);
		g_free(dir);
		return;
	}
	{
		int ram;
		long long have = room(dir, &ram);
		if (A.bytes > 0 && have >= 0 && A.bytes + 8LL * 1048576 > have) {
			char *t = room_text(A.bytes, have, ram);
			gtk_label_set_text(GTK_LABEL(A.note), t);
			gtk_widget_set_visible(A.note, TRUE);
			g_free(t);
			g_free(dir);
			return;
		}
	}
	g_free(A.password);
	A.password = g_strdup(gtk_editable_get_text(GTK_EDITABLE(A.pass_entry)));
	g_free(A.target);
	g_free(A.show);
	A.made_target = 0;
	A.skip_existing = 0;
	if (use_new_folder()) {
		A.target = new_folder_path();
		if (g_mkdir_with_parents(A.target, 0755) != 0) {
			char *t = g_strdup_printf("Could not make the folder: %s", g_strerror(errno));
			show_error(t);
			g_free(t);
			g_free(dir);
			return;
		}
		A.made_target = 1;
		A.show = g_strdup(A.target);
	} else {
		A.target = g_strdup(dir);
		A.show = A.layout == LAYOUT_FOLDER ? g_build_filename(dir, A.top, NULL) : g_strdup(dir);
		for (guint i = 0; i < A.files->len; i++) {
			char *p = g_build_filename(dir, (char *)A.files->pdata[i], NULL);
			struct stat st;
			if (lstat(p, &st) == 0 && !S_ISDIR(st.st_mode))
				conflicts++;
			g_free(p);
		}
	}
	g_free(dir);
	if (conflicts) {
		const char *buttons[] = { "Cancel", "Keep them", "Replace them", NULL };
		GtkAlertDialog *d = gtk_alert_dialog_new(conflicts == 1 ? "One of the files is already there"
									 : "%u of the files are already there",
			conflicts);
		gtk_alert_dialog_set_detail(d, "Keep the files that are there, or replace them with the files from the archive?");
		gtk_alert_dialog_set_buttons(d, buttons);
		gtk_alert_dialog_set_cancel_button(d, 0);
		gtk_alert_dialog_set_default_button(d, 1);
		gtk_alert_dialog_choose(d, GTK_WINDOW(A.win), NULL, on_conflict, NULL);
		g_object_unref(d);
		return;
	}
	start();
}

static void on_cancel_work(GtkButton *b, gpointer data)
{
	(void)b;
	(void)data;
	if (A.cancel)
		g_cancellable_cancel(A.cancel);
}

static void on_close(GtkButton *b, gpointer data)
{
	(void)b;
	(void)data;
	gtk_window_destroy(GTK_WINDOW(A.win));
}

static void on_open(GtkButton *b, gpointer data)
{
	(void)b;
	(void)data;
	char *argv[] = { "tinyhat-files", A.show, NULL };
	GError *err = NULL;
	if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &err)) {
		GFile *f = g_file_new_for_path(A.show);
		char *uri = g_file_get_uri(f);
		g_clear_error(&err);
		g_app_info_launch_default_for_uri(uri, NULL, NULL);
		g_free(uri);
		g_object_unref(f);
	}
	gtk_window_destroy(GTK_WINDOW(A.win));
}

static gboolean on_close_request(GtkWindow *w, gpointer data)
{
	(void)w;
	(void)data;
	if (!A.running)
		return FALSE;
	A.close_after = 1;
	g_cancellable_cancel(A.cancel);
	return TRUE;
}

static GtkWidget *label(const char *text, const char *css)
{
	GtkWidget *l = gtk_label_new(text);
	gtk_label_set_wrap(GTK_LABEL(l), TRUE);
	gtk_label_set_xalign(GTK_LABEL(l), 0);
	gtk_label_set_max_width_chars(GTK_LABEL(l), 50);
	if (css)
		gtk_widget_add_css_class(l, css);
	return l;
}

static GtkWidget *page(void)
{
	GtkWidget *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_widget_set_margin_top(b, 18);
	gtk_widget_set_margin_bottom(b, 18);
	gtk_widget_set_margin_start(b, 18);
	gtk_widget_set_margin_end(b, 18);
	return b;
}

static GtkWidget *buttons(GtkWidget *box)
{
	GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_widget_set_halign(row, GTK_ALIGN_END);
	gtk_widget_set_valign(row, GTK_ALIGN_END);
	gtk_widget_set_vexpand(row, TRUE);
	gtk_box_append(GTK_BOX(box), row);
	return row;
}

static GtkWidget *button(GtkWidget *row, const char *text, GCallback cb, gboolean main)
{
	GtkWidget *b = gtk_button_new_with_mnemonic(text);
	if (main)
		gtk_widget_add_css_class(b, "suggested-action");
	g_signal_connect(b, "clicked", cb, NULL);
	gtk_box_append(GTK_BOX(row), b);
	return b;
}

static void on_pass_activate(GtkWidget *w, gpointer data)
{
	(void)w;
	on_extract(NULL, data);
}

static void build_ask(void)
{
	GtkWidget *box = page(), *row, *choose, *icon, *inner;
	char *count, *size, *t;
	if (A.layout == LAYOUT_RAW)
		t = g_strdup_printf("Extract “%s” from “%s”", A.raw_name, A.name);
	else {
		count = A.nfiles == 1 ? g_strdup("1 file") : g_strdup_printf("%u files", A.nfiles);
		size = size_text(A.bytes);
		t = g_strdup_printf("Extract “%s”\n%s, %s", A.name, count, size);
		g_free(count);
		g_free(size);
	}
	gtk_box_append(GTK_BOX(box), label(t, "title-4"));
	g_free(t);
	row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_box_append(GTK_BOX(row), label("Extract to", NULL));
	choose = gtk_button_new();
	inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	icon = gtk_image_new_from_icon_name("folder");
	A.dir_label = gtk_label_new("");
	gtk_label_set_ellipsize(GTK_LABEL(A.dir_label), PANGO_ELLIPSIZE_START);
	gtk_box_append(GTK_BOX(inner), icon);
	gtk_box_append(GTK_BOX(inner), A.dir_label);
	gtk_button_set_child(GTK_BUTTON(choose), inner);
	gtk_widget_set_hexpand(choose, TRUE);
	gtk_widget_set_tooltip_text(choose, "Choose another folder");
	g_signal_connect(choose, "clicked", G_CALLBACK(on_choose), NULL);
	gtk_box_append(GTK_BOX(row), choose);
	gtk_box_append(GTK_BOX(box), row);
	A.folder_check = gtk_check_button_new();
	gtk_check_button_set_active(GTK_CHECK_BUTTON(A.folder_check), TRUE);
	gtk_widget_set_visible(A.folder_check, A.layout == LAYOUT_MANY);
	gtk_box_append(GTK_BOX(box), A.folder_check);
	A.note = label(A.layout == LAYOUT_MANY ? "The files in this archive are not in a folder of their own." : "", "dim-label");
	gtk_widget_set_visible(A.note, A.layout == LAYOUT_MANY || A.layout == LAYOUT_FOLDER);
	gtk_box_append(GTK_BOX(box), A.note);
	A.pass_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_box_append(GTK_BOX(A.pass_row), label("Password", NULL));
	A.pass_entry = gtk_password_entry_new();
	gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(A.pass_entry), TRUE);
	gtk_widget_set_hexpand(A.pass_entry, TRUE);
	g_signal_connect(A.pass_entry, "activate", G_CALLBACK(on_pass_activate), NULL);
	gtk_box_append(GTK_BOX(A.pass_row), A.pass_entry);
	gtk_widget_set_visible(A.pass_row, A.encrypted);
	gtk_box_append(GTK_BOX(box), A.pass_row);
	row = buttons(box);
	button(row, "_Cancel", G_CALLBACK(on_close), FALSE);
	A.extract_button = button(row, "_Extract", G_CALLBACK(on_extract), TRUE);
	gtk_stack_add_named(GTK_STACK(A.stack), box, "ask");
	refresh();
}

static void build_pages(void)
{
	GtkWidget *box = page(), *row, *spin;
	spin = gtk_spinner_new();
	gtk_spinner_start(GTK_SPINNER(spin));
	row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_box_append(GTK_BOX(row), spin);
	gtk_box_append(GTK_BOX(row), label("Reading the archive…", NULL));
	gtk_box_append(GTK_BOX(box), row);
	row = buttons(box);
	button(row, "_Cancel", G_CALLBACK(on_close), FALSE);
	gtk_stack_add_named(GTK_STACK(A.stack), box, "reading");
	box = page();
	A.progress_label = label("", NULL);
	gtk_box_append(GTK_BOX(box), A.progress_label);
	A.progress = gtk_progress_bar_new();
	gtk_box_append(GTK_BOX(box), A.progress);
	row = buttons(box);
	button(row, "_Stop", G_CALLBACK(on_cancel_work), FALSE);
	gtk_stack_add_named(GTK_STACK(A.stack), box, "work");
	box = page();
	A.done_label = label("", NULL);
	gtk_box_append(GTK_BOX(box), A.done_label);
	row = buttons(box);
	button(row, "_Close", G_CALLBACK(on_close), FALSE);
	A.open_button = button(row, "_Open folder", G_CALLBACK(on_open), TRUE);
	gtk_stack_add_named(GTK_STACK(A.stack), box, "done");
	box = page();
	A.error_label = label("", NULL);
	gtk_box_append(GTK_BOX(box), A.error_label);
	row = buttons(box);
	button(row, "_Close", G_CALLBACK(on_close), TRUE);
	gtk_stack_add_named(GTK_STACK(A.stack), box, "error");
}

static void list_done(GObject *src, GAsyncResult *res, gpointer data)
{
	(void)src;
	(void)data;
	if (!g_task_propagate_boolean(G_TASK(res), NULL)) {
		char *t = g_strdup_printf("“%s” cannot be opened: %s", A.name, A.error ? A.error : "unknown error");
		show_error(t);
		g_free(t);
		return;
	}
	build_ask();
	gtk_stack_set_visible_child_name(GTK_STACK(A.stack), "ask");
	gtk_window_set_default_widget(GTK_WINDOW(A.win), A.extract_button);
	gtk_widget_grab_focus(A.encrypted ? A.pass_entry : A.extract_button);
}

static void activate(GtkApplication *gapp, gpointer data)
{
	(void)data;
	GtkEventController *keys = gtk_shortcut_controller_new();
	GTask *t;
	A.win = gtk_application_window_new(gapp);
	gtk_window_set_title(GTK_WINDOW(A.win), "Extract");
	gtk_window_set_icon_name(GTK_WINDOW(A.win), "package-x-generic");
	gtk_window_set_default_size(GTK_WINDOW(A.win), 480, -1);
	gtk_window_set_resizable(GTK_WINDOW(A.win), FALSE);
	gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys),
		gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, 0), gtk_named_action_new("window.close")));
	gtk_widget_add_controller(A.win, keys);
	g_signal_connect(A.win, "close-request", G_CALLBACK(on_close_request), NULL);
	A.stack = gtk_stack_new();
	gtk_stack_set_vhomogeneous(GTK_STACK(A.stack), FALSE);
	gtk_stack_set_interpolate_size(GTK_STACK(A.stack), FALSE);
	gtk_window_set_child(GTK_WINDOW(A.win), A.stack);
	build_pages();
	gtk_stack_set_visible_child_name(GTK_STACK(A.stack), "reading");
	gtk_window_present(GTK_WINDOW(A.win));
	t = g_task_new(NULL, NULL, list_done, NULL);
	g_task_run_in_thread(t, list_thread);
	g_object_unref(t);
}

int main(int argc, char **argv)
{
	GtkApplication *gapp;
	GFile *f, *parent;
	int rc;
	if (argc != 2 || argv[1][0] == '-') {
		fprintf(stderr, "usage: tinyhat-extract ARCHIVE\n");
		return 2;
	}
	f = g_file_new_for_commandline_arg(argv[1]);
	A.path = g_file_get_path(f);
	if (!A.path) {
		fprintf(stderr, "tinyhat-extract: %s is not a local file\n", argv[1]);
		return 1;
	}
	A.name = g_file_get_basename(f);
	A.stem = stem_of(A.name);
	parent = g_file_get_parent(f);
	A.dir = parent ? parent : g_file_new_for_path(g_get_home_dir());
	A.files = g_ptr_array_new_with_free_func(g_free);
	g_object_unref(f);
	gapp = gtk_application_new("no.tinyhat.Extract", G_APPLICATION_NON_UNIQUE);
	g_signal_connect(gapp, "activate", G_CALLBACK(activate), NULL);
	rc = g_application_run(G_APPLICATION(gapp), 1, argv);
	g_object_unref(gapp);
	return rc;
}
