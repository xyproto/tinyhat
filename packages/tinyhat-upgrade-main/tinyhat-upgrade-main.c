#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

#ifndef LOCAL_DB
#define LOCAL_DB "/var/lib/pacman/local"
#endif
#ifndef OS_RELEASE
#define OS_RELEASE "/etc/os-release"
#endif
#ifndef MAIN_URL
#define MAIN_URL "https://github.com/xyproto/tinyhat"
#endif

#define MIB (1024ull * 1024ull)
#define LOG_MAX (2 * 1024 * 1024)
#define TAIL_MAX 8192
#define NOSPACE "No space left on device"

typedef struct {
	char *name, *version, *arch, *desc;
	guint64 size;
	GPtrArray *provides;
} installed;

enum { WAITING, BUILDING, BUILT, FAILED, SKIPPED, DONE, NOT_DONE };

typedef struct {
	char *dir, *base, *version, *desc, *old_version, *build_arch, *why;
	GPtrArray *arch, *names, *provides, *deps, *have, *files, *want;
	GHashTable *name_arch;
	guint64 size;
	gboolean selected, helper;
	int state;
	GtkWidget *status;
} unit;

typedef struct job job;
struct job {
	GSubprocess *proc;
	GString *tail;
	gboolean group, cancelled, nospace;
	guint kill_id;
	void (*done)(job *j, int status);
};

typedef struct {
	dev_t dev;
	char *mount;
	guint64 need, avail;
} fsneed;

static GtkApplication *app;
static GtkWidget *win, *stack, *fetch_spinner, *fetch_label, *fetch_detail, *fetch_retry, *fetch_cancel;
static GtkWidget *pick_title, *pick_list, *space_label, *deps_label, *build_button, *none_label;
static GtkWidget *build_list, *log_view, *build_label, *build_spinner, *build_cancel;
static GtkTextMark *log_end;
static GHashTable *db;
static GPtrArray *all_units, *units, *order, *repo_needed;
static char *sysarch, *repo_dir, *work_dir, *commit, *full_disk;
static GOutputStream *log_file;
static job *running;
static gboolean fresh_tried, stopping, stop_requested, finished, helpers_installed, probe_works, sentinel_pending, update_tried;
static GHashTable *known;
static GPtrArray *probe_list;
static guint build_index;

static void fetch_start(void);
static void build_next(void);
static void install_start(gboolean helpers);

static int rpmvercmp(const char *a, const char *b)
{
	if (!strcmp(a, b))
		return 0;
	const char *one = a, *two = b, *p1 = a, *p2 = b;
	while (*one && *two) {
		while (*one && !g_ascii_isalnum(*one))
			one++;
		while (*two && !g_ascii_isalnum(*two))
			two++;
		if (!*one || !*two)
			break;
		if (one - p1 != two - p2)
			return one - p1 < two - p2 ? -1 : 1;
		p1 = one;
		p2 = two;
		gboolean num = g_ascii_isdigit(*p1);
		if (num) {
			while (g_ascii_isdigit(*p1))
				p1++;
			while (g_ascii_isdigit(*p2))
				p2++;
		} else {
			while (g_ascii_isalpha(*p1))
				p1++;
			while (g_ascii_isalpha(*p2))
				p2++;
		}
		if (one == p1)
			return -1;
		if (two == p2)
			return num ? 1 : -1;
		if (num) {
			while (*one == '0' && one < p1)
				one++;
			while (*two == '0' && two < p2)
				two++;
			if (p1 - one != p2 - two)
				return p1 - one > p2 - two ? 1 : -1;
		}
		gsize n1 = p1 - one, n2 = p2 - two;
		int rc = memcmp(one, two, MIN(n1, n2));
		if (!rc && n1 != n2)
			rc = n1 < n2 ? -1 : 1;
		if (rc)
			return rc < 0 ? -1 : 1;
		one = p1;
		two = p2;
	}
	if (!*one && !*two)
		return 0;
	return (!*one && !g_ascii_isalpha(*two)) || g_ascii_isalpha(*one) ? -1 : 1;
}

static void split_evr(const char *v, char **epoch, char **ver, char **rel)
{
	auto s = v;
	while (g_ascii_isdigit(*s))
		s++;
	if (*s == ':' && s != v) {
		*epoch = g_strndup(v, s - v);
		v = s + 1;
	} else {
		*epoch = g_strdup("0");
	}
	auto dash = strrchr(v, '-');
	*ver = dash ? g_strndup(v, dash - v) : g_strdup(v);
	*rel = dash ? g_strdup(dash + 1) : NULL;
}

static int vercmp(const char *a, const char *b)
{
	if (!strcmp(a, b))
		return 0;
	char *e1, *v1, *r1, *e2, *v2, *r2;
	split_evr(a, &e1, &v1, &r1);
	split_evr(b, &e2, &v2, &r2);
	int rc = rpmvercmp(e1, e2);
	if (!rc)
		rc = rpmvercmp(v1, v2);
	if (!rc && r1 && r2)
		rc = rpmvercmp(r1, r2);
	g_free(e1);
	g_free(v1);
	g_free(r1);
	g_free(e2);
	g_free(v2);
	g_free(r2);
	return rc;
}

static char *dep_name(const char *dep)
{
	return g_strndup(dep, strcspn(dep, "<>="));
}

static gboolean dep_is(const char *dep, const char *name)
{
	gsize n = strcspn(dep, "<>=");
	return strlen(name) == n && !strncmp(name, dep, n);
}

static gboolean satisfies(const char *name, const char *version, const char *dep)
{
	gsize n = strcspn(dep, "<>=");
	if (strlen(name) != n || strncmp(name, dep, n))
		return FALSE;
	auto op = dep + n;
	if (!*op)
		return TRUE;
	if (!version || !*version)
		return FALSE;
	gsize oplen = strspn(op, "<>=");
	int c = vercmp(version, op + oplen);
	if (oplen == 2 && op[0] == '>')
		return c >= 0;
	if (oplen == 2 && op[0] == '<')
		return c <= 0;
	if (op[0] == '>')
		return c > 0;
	if (op[0] == '<')
		return c < 0;
	return c == 0;
}

static void add_provider(GHashTable *index, const char *name, gsize len, const char *version)
{
	auto key = g_strndup(name, len);
	GPtrArray *list = g_hash_table_lookup(index, key);
	if (!list) {
		list = g_ptr_array_new();
		g_hash_table_insert(index, key, list);
	} else {
		g_free(key);
	}
	g_ptr_array_add(list, (gpointer)version);
}

static gboolean installed_satisfies(const char *dep)
{
	static GHashTable *index, *indexed;
	if (indexed != db || !index) {
		g_clear_pointer(&index, g_hash_table_unref);
		index = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
		indexed = db;
		GHashTableIter it;
		gpointer value;
		g_hash_table_iter_init(&it, db);
		while (g_hash_table_iter_next(&it, NULL, &value)) {
			installed *p = value;
			add_provider(index, p->name, strlen(p->name), p->version);
			for (guint i = 0; i < p->provides->len; i++) {
				const char *v = p->provides->pdata[i];
				auto eq = strchr(v, '=');
				add_provider(index, v, eq ? (gsize)(eq - v) : strlen(v), eq ? eq + 1 : NULL);
			}
		}
	}
	auto name = dep_name(dep);
	GPtrArray *list = g_hash_table_lookup(index, name);
	gboolean ok = FALSE;
	for (guint i = 0; list && i < list->len && !ok; i++)
		ok = satisfies(name, list->pdata[i], dep);
	g_free(name);
	return ok;
}

static void free_installed(gpointer data)
{
	installed *p = data;
	g_free(p->name);
	g_free(p->version);
	g_free(p->arch);
	g_free(p->desc);
	g_ptr_array_unref(p->provides);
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
			p->provides = g_ptr_array_new_with_free_func(g_free);
			auto lines = g_strsplit(text, "\n", -1);
			const char *field = "";
			for (auto l = lines; *l; l++) {
				if (!**l) {
					field = "";
				} else if (**l == '%') {
					field = *l;
				} else if (!strcmp(field, "%NAME%") && !p->name) {
					p->name = g_strdup(*l);
				} else if (!strcmp(field, "%VERSION%") && !p->version) {
					p->version = g_strdup(*l);
				} else if (!strcmp(field, "%ARCH%") && !p->arch) {
					p->arch = g_strdup(*l);
				} else if (!strcmp(field, "%DESC%") && !p->desc) {
					p->desc = g_strdup(*l);
				} else if (!strcmp(field, "%SIZE%")) {
					p->size = g_ascii_strtoull(*l, NULL, 10);
				} else if (!strcmp(field, "%PROVIDES%")) {
					g_ptr_array_add(p->provides, g_strdup(*l));
				}
			}
			g_strfreev(lines);
			g_free(text);
			if (!p->arch)
				p->arch = g_strdup("any");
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

static gboolean known_arch(const char *a)
{
	const char *known[] = { "i486", "i686", "x86_64", "x86_64_v3", "aarch64" };
	for (gsize i = 0; i < G_N_ELEMENTS(known); i++)
		if (!g_strcmp0(a, known[i]))
			return TRUE;
	return FALSE;
}

static char *system_arch(const char *os_release)
{
	char *text = NULL, *id = NULL;
	if (g_file_get_contents(os_release, &text, NULL, NULL)) {
		auto lines = g_strsplit(text, "\n", -1);
		for (auto l = lines; *l && !id; l++)
			if (g_str_has_prefix(*l, "VARIANT_ID="))
				id = g_strdup(*l + strlen("VARIANT_ID="));
		g_strfreev(lines);
		g_free(text);
	}
	if (id) {
		g_strdelimit(id, "\"'", ' ');
		g_strstrip(id);
		if (g_str_has_prefix(id, "rpi")) {
			g_free(id);
			return g_strdup("aarch64");
		}
		if (known_arch(id))
			return id;
		g_free(id);
	}
	struct utsname u;
	if (uname(&u) == 0) {
		if (!strcmp(u.machine, "arm64"))
			return g_strdup("aarch64");
		if (strlen(u.machine) == 4 && u.machine[0] == 'i' && g_str_has_suffix(u.machine, "86"))
			return g_strdup("i686");
		return g_strdup(u.machine);
	}
	return g_strdup("x86_64");
}

static const char *plain_arch(const char *a)
{
	return g_str_has_prefix(a, "x86_64_v") ? "x86_64" : a;
}

static gboolean has_arch(GPtrArray *list, const char *a)
{
	for (guint i = 0; i < list->len; i++)
		if (!strcmp(list->pdata[i], "any") || !strcmp(list->pdata[i], a))
			return TRUE;
	return FALSE;
}

static gboolean dep_key(const char *key, const char *kind, const char *arch)
{
	if (!g_str_has_prefix(key, kind))
		return FALSE;
	auto rest = key + strlen(kind);
	if (!*rest)
		return TRUE;
	if (*rest++ != '_')
		return FALSE;
	return !strcmp(rest, "build") || !strcmp(rest, "host") || !strcmp(rest, arch) || !strcmp(rest, plain_arch(arch));
}

static void free_unit(gpointer data)
{
	unit *u = data;
	g_free(u->dir);
	g_free(u->base);
	g_free(u->version);
	g_free(u->desc);
	g_free(u->old_version);
	g_free(u->build_arch);
	g_free(u->why);
	g_ptr_array_unref(u->arch);
	g_ptr_array_unref(u->names);
	g_ptr_array_unref(u->provides);
	g_ptr_array_unref(u->deps);
	g_ptr_array_unref(u->have);
	g_ptr_array_unref(u->files);
	g_ptr_array_unref(u->want);
	g_hash_table_unref(u->name_arch);
	g_free(u);
}

static unit *parse_srcinfo(const char *path, const char *dir, const char *arch)
{
	char *text = NULL;
	if (!g_file_get_contents(path, &text, NULL, NULL))
		return NULL;
	unit *u = g_new0(unit, 1);
	u->dir = g_strdup(dir);
	u->arch = g_ptr_array_new_with_free_func(g_free);
	u->names = g_ptr_array_new_with_free_func(g_free);
	u->provides = g_ptr_array_new_with_free_func(g_free);
	u->deps = g_ptr_array_new_with_free_func(g_free);
	u->have = g_ptr_array_new();
	u->files = g_ptr_array_new_with_free_func(g_free);
	u->want = g_ptr_array_new_with_free_func(g_free);
	u->name_arch = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
	char *ver = NULL, *rel = NULL, *epoch = NULL, *first_desc = NULL;
	const char *section = NULL;
	auto lines = g_strsplit(text, "\n", -1);
	for (auto l = lines; *l; l++) {
		auto line = g_strstrip(*l);
		auto eq = strstr(line, " = ");
		if (!eq)
			continue;
		*eq = '\0';
		const char *key = line, *value = eq + 3;
		if (!strcmp(key, "pkgbase")) {
			g_free(u->base);
			u->base = g_strdup(value);
			section = NULL;
		} else if (!strcmp(key, "pkgname")) {
			g_ptr_array_add(u->names, g_strdup(value));
			section = u->names->pdata[u->names->len - 1];
		} else if (section) {
			if (!strcmp(key, "arch")) {
				GPtrArray *a = g_hash_table_lookup(u->name_arch, section);
				if (!a) {
					a = g_ptr_array_new_with_free_func(g_free);
					g_hash_table_insert(u->name_arch, g_strdup(section), a);
				}
				g_ptr_array_add(a, g_strdup(value));
			} else if (!strcmp(key, "provides")) {
				g_ptr_array_add(u->provides, g_strdup(value));
			} else if (!strcmp(key, "pkgdesc") && !first_desc) {
				first_desc = g_strdup(value);
			}
		} else if (!strcmp(key, "pkgver") && !ver) {
			ver = g_strdup(value);
		} else if (!strcmp(key, "pkgrel") && !rel) {
			rel = g_strdup(value);
		} else if (!strcmp(key, "epoch") && !epoch) {
			epoch = g_strdup(value);
		} else if (!strcmp(key, "pkgdesc") && !u->desc) {
			u->desc = g_strdup(value);
		} else if (!strcmp(key, "arch")) {
			g_ptr_array_add(u->arch, g_strdup(value));
		} else if (!strcmp(key, "provides")) {
			g_ptr_array_add(u->provides, g_strdup(value));
		} else if (dep_key(key, "depends", arch) || dep_key(key, "makedepends", arch)) {
			g_ptr_array_add(u->deps, g_strdup(value));
		}
	}
	g_strfreev(lines);
	g_free(text);
	if (u->base && ver && rel && u->names->len) {
		u->version = epoch && strcmp(epoch, "0") ? g_strdup_printf("%s:%s-%s", epoch, ver, rel) : g_strdup_printf("%s-%s", ver, rel);
		if (!u->desc)
			u->desc = g_steal_pointer(&first_desc);
	} else {
		free_unit(u);
		u = NULL;
	}
	g_free(first_desc);
	g_free(ver);
	g_free(rel);
	g_free(epoch);
	return u;
}

static GPtrArray *name_arch(unit *u, const char *name)
{
	GPtrArray *a = g_hash_table_lookup(u->name_arch, name);
	return a ? a : u->arch;
}

static gboolean upgradable(unit *u, GHashTable *local, const char *arch)
{
	g_ptr_array_set_size(u->have, 0);
	g_clear_pointer(&u->old_version, g_free);
	g_clear_pointer(&u->build_arch, g_free);
	u->size = 0;
	gboolean newer = FALSE;
	for (guint i = 0; i < u->names->len; i++) {
		installed *p = g_hash_table_lookup(local, u->names->pdata[i]);
		if (!p)
			continue;
		auto list = name_arch(u, p->name);
		if (!has_arch(list, arch) && !has_arch(list, p->arch))
			continue;
		g_ptr_array_add(u->have, p);
		u->size += p->size;
		if (!u->build_arch && strcmp(p->arch, "any") && known_arch(p->arch) && has_arch(list, p->arch))
			u->build_arch = g_strdup(p->arch);
		if (vercmp(u->version, p->version) > 0) {
			newer = TRUE;
			if (!u->old_version)
				u->old_version = g_strdup(p->version);
		}
	}
	if (!u->build_arch)
		u->build_arch = g_strdup(arch);
	return newer;
}

static int by_base(gconstpointer a, gconstpointer b)
{
	const unit *x = *(unit **)a, *y = *(unit **)b;
	return strcmp(x->base, y->base);
}

static GPtrArray *scan_main(const char *packages, GHashTable *local, const char *arch, GPtrArray *all)
{
	auto out = g_ptr_array_new();
	auto dir = g_dir_open(packages, 0, NULL);
	if (!dir)
		return out;
	const char *entry;
	while ((entry = g_dir_read_name(dir))) {
		auto path = g_build_filename(packages, entry, ".SRCINFO", NULL);
		auto u = parse_srcinfo(path, entry, arch);
		g_free(path);
		if (!u)
			continue;
		g_ptr_array_add(all, u);
		if (upgradable(u, local, arch))
			g_ptr_array_add(out, u);
	}
	g_dir_close(dir);
	g_ptr_array_sort(out, by_base);
	return out;
}

static gboolean needs(unit *u, unit *v)
{
	if (u == v)
		return FALSE;
	for (guint i = 0; i < u->deps->len; i++) {
		const char *d = u->deps->pdata[i];
		for (guint j = 0; j < v->names->len; j++)
			if (dep_is(d, v->names->pdata[j]))
				return TRUE;
		for (guint j = 0; j < v->provides->len; j++) {
			auto n = dep_name(v->provides->pdata[j]);
			gboolean hit = dep_is(d, n);
			g_free(n);
			if (hit)
				return TRUE;
		}
	}
	return FALSE;
}

static GPtrArray *build_order(GPtrArray *sel)
{
	guint n = sel->len;
	auto out = g_ptr_array_new();
	auto placed = g_new0(gboolean, n);
	auto edge = g_new0(gboolean, (gsize)n * n);
	auto waiting = g_new0(guint, n);
	for (guint i = 0; i < n; i++)
		for (guint j = 0; j < n; j++)
			if (needs(sel->pdata[i], sel->pdata[j])) {
				edge[(gsize)i * n + j] = TRUE;
				waiting[i]++;
			}
	while (out->len < n) {
		guint pick = n;
		for (guint i = 0; i < n && pick == n; i++)
			if (!placed[i] && !waiting[i])
				pick = i;
		for (guint i = 0; i < n && pick == n; i++)
			if (!placed[i])
				pick = i;
		placed[pick] = TRUE;
		g_ptr_array_add(out, sel->pdata[pick]);
		for (guint i = 0; i < n; i++)
			if (edge[(gsize)i * n + pick] && waiting[i])
				waiting[i]--;
	}
	g_free(waiting);
	g_free(edge);
	g_free(placed);
	return out;
}

static void add_unique(GPtrArray *list, const char *s)
{
	for (guint i = 0; i < list->len; i++)
		if (!strcmp(list->pdata[i], s))
			return;
	g_ptr_array_add(list, g_strdup(s));
}

static GPtrArray *missing_deps(unit *u)
{
	auto out = g_ptr_array_new_with_free_func(g_free);
	for (guint i = 0; i < u->deps->len; i++) {
		const char *d = u->deps->pdata[i];
		gboolean own = FALSE;
		for (guint j = 0; j < u->names->len && !own; j++)
			own = dep_is(d, u->names->pdata[j]);
		if (!own && !installed_satisfies(d)) {
			auto name = dep_name(d);
			add_unique(out, name);
			g_free(name);
		}
	}
	return out;
}

static unit *provider_of(GPtrArray *all, const char *name, const char *arch, const char **which)
{
	for (guint i = 0; all && i < all->len; i++) {
		unit *v = all->pdata[i];
		for (guint j = 0; j < v->names->len; j++)
			if (!strcmp(v->names->pdata[j], name) && has_arch(name_arch(v, name), arch)) {
				*which = v->names->pdata[j];
				return v;
			}
	}
	for (guint i = 0; all && i < all->len; i++) {
		unit *v = all->pdata[i];
		if (!has_arch(v->arch, arch))
			continue;
		for (guint j = 0; j < v->provides->len; j++)
			if (dep_is(v->provides->pdata[j], name)) {
				*which = NULL;
				return v;
			}
	}
	return NULL;
}

enum { FROM_REPO = 1, FROM_MAIN };

static GPtrArray *plan_helpers(GPtrArray *all, GPtrArray *sel, const char *arch, GHashTable *known, GPtrArray *repo, GPtrArray *unknown)
{
	auto helpers = g_ptr_array_new();
	for (guint i = 0; all && i < all->len; i++) {
		unit *u = all->pdata[i];
		u->helper = FALSE;
		g_ptr_array_set_size(u->want, 0);
	}
	auto queue = g_ptr_array_new();
	for (guint i = 0; i < sel->len; i++)
		g_ptr_array_add(queue, sel->pdata[i]);
	for (guint i = 0; i < queue->len; i++) {
		auto m = missing_deps(queue->pdata[i]);
		for (guint k = 0; k < m->len; k++) {
			const char *which = NULL;
			auto v = provider_of(all, m->pdata[k], arch, &which);
			int from = GPOINTER_TO_INT(g_hash_table_lookup(known, m->pdata[k]));
			if (!v || g_ptr_array_find(sel, v, NULL) || from == FROM_REPO) {
				add_unique(repo, m->pdata[k]);
				continue;
			}
			if (from != FROM_MAIN) {
				add_unique(unknown, m->pdata[k]);
				continue;
			}
			if (which)
				add_unique(v->want, which);
			else
				for (guint j = 0; j < v->names->len; j++)
					add_unique(v->want, v->names->pdata[j]);
			if (!v->helper) {
				v->helper = TRUE;
				g_ptr_array_add(helpers, v);
				g_ptr_array_add(queue, v);
			}
		}
		g_ptr_array_unref(m);
	}
	g_ptr_array_unref(queue);
	return helpers;
}

static GPtrArray *direct_missing(GPtrArray *sel)
{
	auto out = g_ptr_array_new_with_free_func(g_free);
	for (guint i = 0; i < sel->len; i++) {
		auto m = missing_deps(sel->pdata[i]);
		for (guint k = 0; k < m->len; k++)
			add_unique(out, m->pdata[k]);
		g_ptr_array_unref(m);
	}
	return out;
}

static gboolean helper_provides(const char *name)
{
	const char *which = NULL;
	unit *v = provider_of(all_units, name, sysarch, &which);
	return v && v->helper;
}

static char *pkgfile_name(const char *file)
{
	auto base = g_path_get_basename(file);
	auto end = strstr(base, ".pkg.tar");
	if (!end) {
		g_free(base);
		return NULL;
	}
	*end = '\0';
	for (int i = 0; i < 3; i++) {
		auto dash = strrchr(base, '-');
		if (!dash) {
			g_free(base);
			return NULL;
		}
		*dash = '\0';
	}
	return base;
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
	g_mkdir_with_parents(work_dir, 0755);
	out[0].mount = mount_of(work_dir, &out[0].dev);
	out[0].avail = free_space(work_dir);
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
	g_free(j);
}

static void waited(GObject *src, GAsyncResult *res, gpointer data)
{
	job *j = data;
	g_subprocess_wait_finish(G_SUBPROCESS(src), res, NULL);
	int status = g_subprocess_get_if_exited(j->proc) ? g_subprocess_get_exit_status(j->proc) : -1;
	if (running == j)
		running = NULL;
	auto line = j->cancelled ? g_strdup("== stopped\n") : g_strdup_printf("== exit status %d\n", status);
	append_log(line);
	g_free(line);
	j->done(j, status);
	job_free(j);
}

static void read_more(job *j);

static void got(GObject *src, GAsyncResult *res, gpointer data)
{
	job *j = data;
	auto bytes = g_input_stream_read_bytes_finish(G_INPUT_STREAM(src), res, NULL);
	gsize n = bytes ? g_bytes_get_size(bytes) : 0;
	if (n) {
		auto text = g_utf8_make_valid(g_bytes_get_data(bytes, NULL), n);
		g_bytes_unref(bytes);
		append_log(text);
		g_string_append(j->tail, text);
		g_free(text);
		if (strstr(j->tail->str, NOSPACE))
			j->nospace = TRUE;
		if (j->tail->len > TAIL_MAX)
			g_string_erase(j->tail, 0, j->tail->len - TAIL_MAX);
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

static gboolean run(const char *const *argv, gboolean group, void (*done)(job *j, int status))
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
	if (group)
		g_subprocess_launcher_set_child_setup(l, child_setup, NULL, NULL);
	GError *err = NULL;
	auto proc = g_subprocess_launcher_spawnv(l, argv, &err);
	g_object_unref(l);
	job *j = g_new0(job, 1);
	j->tail = g_string_new(NULL);
	j->group = group;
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
	if (!running || !running->group || running->cancelled)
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

static GPtrArray *pending;
static void (*pending_done)(gboolean ok, job *j);

static void step_done(job *j, int status);

static void step_next(void)
{
	if (!pending->len) {
		g_ptr_array_unref(pending);
		pending = NULL;
		pending_done(TRUE, NULL);
		return;
	}
	char **argv = g_ptr_array_steal_index(pending, 0);
	run((const char *const *)argv, TRUE, step_done);
	g_strfreev(argv);
}

static void step_done(job *j, int status)
{
	if (status != 0 || j->cancelled || stopping) {
		g_clear_pointer(&pending, g_ptr_array_unref);
		pending_done(FALSE, j);
		return;
	}
	step_next();
}

static void steps(void (*done)(gboolean ok, job *j), ...)
{
	pending = g_ptr_array_new_with_free_func((GDestroyNotify)g_strfreev);
	pending_done = done;
	va_list ap;
	va_start(ap, done);
	char **argv;
	while ((argv = va_arg(ap, char **)))
		g_ptr_array_add(pending, argv);
	va_end(ap);
	step_next();
}

static char **args(const char *first, ...)
{
	auto a = g_ptr_array_new();
	va_list ap;
	va_start(ap, first);
	for (auto s = first; s; s = va_arg(ap, const char *))
		g_ptr_array_add(a, g_strdup(s));
	va_end(ap);
	g_ptr_array_add(a, NULL);
	return (char **)g_ptr_array_free(a, FALSE);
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

static void toggled(GtkCheckButton *b, gpointer data);

static void update_summary(void)
{
	auto sel = selected();
	gtk_widget_set_sensitive(build_button, sel->len > 0);
	if (!sel->len) {
		gtk_label_set_text(GTK_LABEL(space_label), "Nothing is picked.");
		gtk_widget_set_visible(deps_label, FALSE);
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
	auto missing = direct_missing(sel);
	auto line = g_string_new(NULL);
	append_list(line, "Building needs these, which are not installed:", missing);
	if (line->len)
		g_string_append(line, " They are installed first, from the package repositories, or built from main when the repositories do not have them.");
	gtk_label_set_text(GTK_LABEL(deps_label), line->len ? line->str + 1 : "");
	gtk_widget_set_visible(deps_label, line->len > 0);
	g_string_free(line, TRUE);
	g_ptr_array_unref(missing);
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
	for (guint i = 0; i < u->have->len; i++) {
		installed *p = u->have->pdata[i];
		if (strcmp(p->name, u->base))
			g_string_append_printf(names, "%s%s", names->len ? ", " : "", p->name);
	}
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

static void show_choices(void)
{
	g_clear_pointer(&db, g_hash_table_unref);
	db = read_local(LOCAL_DB);
	g_clear_pointer(&units, g_ptr_array_unref);
	g_clear_pointer(&all_units, g_ptr_array_unref);
	all_units = g_ptr_array_new_with_free_func(free_unit);
	auto packages = g_build_filename(repo_dir, "packages", NULL);
	units = scan_main(packages, db, sysarch, all_units);
	g_free(packages);
	if (!all_units->len) {
		fetch_failed("The downloaded main branch has no package files.", NULL);
		return;
	}
	if (!units->len) {
		auto text = g_strdup_printf("Every installed package from Tiny Hat is as new as on the main branch (%s).", commit);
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

static void commit_done(job *j, int status)
{
	g_free(commit);
	auto t = g_strstrip(g_strdup(j->tail->str));
	commit = status == 0 && *t ? g_strdup(t) : g_strdup("unknown version");
	g_free(t);
	if (!stopping)
		show_choices();
}

static void fetched(gboolean ok, job *j)
{
	if (stopping)
		return;
	if (!ok && j && j->cancelled) {
		fetch_failed("Stopped.", NULL);
		return;
	}
	if (!ok && !fresh_tried) {
		fresh_tried = TRUE;
		append_log("== downloading the main branch\n");
		steps(fetched,
				args("rm", "-rf", "--", repo_dir, NULL),
				args("git", "clone", "-q", "--depth", "1", "--filter=blob:none", "--no-checkout", "--branch", "main", "--", MAIN_URL, repo_dir, NULL),
				args("git", "-C", repo_dir, "sparse-checkout", "set", "--no-cone", "/packages/*/.SRCINFO", NULL),
				args("git", "-C", repo_dir, "checkout", "-q", "-f", "main", NULL),
				NULL);
		return;
	}
	if (!ok) {
		fetch_failed("Could not download the main branch of Tiny Hat from GitHub. Is the computer online?", j);
		return;
	}
	gtk_label_set_text(GTK_LABEL(fetch_label), "Comparing the packages with the installed ones…");
	const char *argv[] = { "git", "-C", repo_dir, "log", "-1", "--format=%h, %cs", NULL };
	run(argv, TRUE, commit_done);
}

static void fetch_start(void)
{
	gtk_stack_set_visible_child_name(GTK_STACK(stack), "fetch");
	gtk_widget_set_visible(fetch_spinner, TRUE);
	gtk_spinner_set_spinning(GTK_SPINNER(fetch_spinner), TRUE);
	gtk_widget_set_visible(fetch_detail, FALSE);
	gtk_widget_set_visible(fetch_retry, FALSE);
	gtk_button_set_label(GTK_BUTTON(fetch_cancel), "_Cancel");
	const char *tools[] = { "git", "makep", "tipi", "tinyhat-root", "cp", "rm" };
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
	gtk_label_set_text(GTK_LABEL(fetch_label), "Downloading the package files of the main branch from GitHub…");
	fresh_tried = FALSE;
	auto git_dir = g_build_filename(repo_dir, ".git", NULL);
	gboolean have = g_file_test(git_dir, G_FILE_TEST_IS_DIR);
	g_free(git_dir);
	if (!have) {
		fetched(FALSE, NULL);
		return;
	}
	steps(fetched,
			args("git", "-C", repo_dir, "fetch", "-q", "--depth", "1", "--filter=blob:none", "origin", "main", NULL),
			args("git", "-C", repo_dir, "sparse-checkout", "set", "--no-cone", "/packages/*/.SRCINFO", NULL),
			args("git", "-C", repo_dir, "reset", "-q", "--hard", "FETCH_HEAD", NULL),
			NULL);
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

static void reload_db(void)
{
	auto old = db;
	db = read_local(LOCAL_DB);
	for (guint i = 0; all_units && i < all_units->len; i++) {
		unit *u = all_units->pdata[i];
		for (guint k = 0; k < u->have->len; k++)
			u->have->pdata[k] = g_hash_table_lookup(db, ((installed *)u->have->pdata[k])->name);
		for (guint k = u->have->len; k > 0; k--)
			if (!u->have->pdata[k - 1])
				g_ptr_array_remove_index(u->have, k - 1);
	}
	if (old)
		g_hash_table_unref(old);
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
			for (guint k = 0; k < u->have->len; k++)
				g_ptr_array_add(names, ((installed *)u->have->pdata[k])->name);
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

static void installed_done(job *j, int status, gboolean helpers)
{
	(void)j;
	auto counts = g_new0(guint, order->len);
	for (guint i = 0; i < order->len; i++)
		counts[i] = ((unit *)order->pdata[i])->have->len;
	reload_db();
	int ok = 0, bad = 0;
	for (guint i = 0; i < order->len; i++) {
		unit *u = order->pdata[i];
		if (u->state != BUILT || u->helper != helpers)
			continue;
		gboolean all = u->files->len > 0 && u->have->len == counts[i];
		for (guint k = 0; k < u->have->len; k++)
			if (strcmp(((installed *)u->have->pdata[k])->version, u->version))
				all = FALSE;
		for (guint k = 0; helpers && k < u->want->len; k++) {
			installed *p = g_hash_table_lookup(db, u->want->pdata[k]);
			if (!p || strcmp(p->version, u->version))
				all = FALSE;
		}
		set_state(u, all ? DONE : NOT_DONE, all ? NULL : status ? "tipi could not install it (see the log)" : "the installed version is not the new one");
		all ? ok++ : bad++;
	}
	g_free(counts);
	if (helpers) {
		gtk_widget_set_sensitive(build_cancel, !stop_requested);
		build_next();
		return;
	}
	finish(!bad ? "Done." : ok ? "Some packages could not be installed." : "The packages could not be installed.");
}

static void helpers_installed_done(job *j, int status)
{
	installed_done(j, status, TRUE);
}

static void upgrades_installed_done(job *j, int status)
{
	installed_done(j, status, FALSE);
}

static void install_start(gboolean helpers)
{
	auto files = g_ptr_array_new();
	for (guint i = 0; i < order->len; i++) {
		unit *u = order->pdata[i];
		if (u->state == BUILT && u->helper == helpers)
			for (guint k = 0; k < u->files->len; k++)
				g_ptr_array_add(files, u->files->pdata[k]);
	}
	if (!files->len) {
		g_ptr_array_unref(files);
		if (helpers)
			build_next();
		else
			finish("Nothing new was built, so nothing was upgraded.");
		return;
	}
	gtk_label_set_text(GTK_LABEL(build_label), helpers ? "Installing what was built for building the rest. Type your password if it is asked for."
			: "Installing the new packages. Type your password if it is asked for.");
	gtk_widget_set_sensitive(build_cancel, FALSE);
	auto why = helpers ? g_strdup("Installing what is needed for building the packages from the main branch of Tiny Hat.")
			: g_strdup_printf("Installing %u package%s from the main branch of Tiny Hat.", files->len, files->len == 1 ? "" : "s");
	auto argv = g_ptr_array_new();
	for (auto s = (const char *[]){ "tinyhat-root", "--why", why, "tipi", "install", "--yes", NULL }; *s; s++)
		g_ptr_array_add(argv, (gpointer)*s);
	if (helpers)
		g_ptr_array_add(argv, "--asdeps");
	for (guint i = 0; i < files->len; i++)
		g_ptr_array_add(argv, files->pdata[i]);
	g_ptr_array_add(argv, NULL);
	run((const char *const *)argv->pdata, FALSE, helpers ? helpers_installed_done : upgrades_installed_done);
	g_ptr_array_unref(argv);
	g_ptr_array_unref(files);
	g_free(why);
}

static char *work_path(const char *kind, const char *dir)
{
	return g_build_filename(work_dir, kind, dir, NULL);
}

static void cleaned(job *j, int status)
{
	(void)j;
	(void)status;
	if (stopping)
		return;
	build_index++;
	build_next();
}

static void stop_all(const char *why)
{
	for (guint i = 0; i < order->len; i++) {
		unit *u = order->pdata[i];
		if (u->state == WAITING || u->state == BUILDING || u->state == BUILT)
			set_state(u, u->state == BUILDING ? FAILED : SKIPPED, why);
	}
	gboolean any = FALSE;
	for (guint i = 0; i < order->len; i++)
		any = any || ((unit *)order->pdata[i])->state == DONE;
	finish(any ? "Stopped. Only what was needed for building was installed." : "Stopped. Nothing was installed.");
}

static gboolean wanted_file(unit *u, const char *name)
{
	GPtrArray *list = u->helper ? u->want : u->have;
	for (guint k = 0; k < list->len; k++)
		if (!strcmp(name, u->helper ? (const char *)list->pdata[k] : ((installed *)list->pdata[k])->name))
			return TRUE;
	return FALSE;
}

static void built(gboolean ok, job *j)
{
	unit *u = order->pdata[build_index];
	if (stopping)
		return;
	if (stop_requested || (j && j->cancelled)) {
		stop_all("stopped");
		return;
	}
	if (ok) {
		auto out = work_path("out", u->dir);
		auto dir = g_dir_open(out, 0, NULL);
		const char *entry;
		while (dir && (entry = g_dir_read_name(dir))) {
			auto name = pkgfile_name(entry);
			if (name && g_str_has_suffix(entry, ".pkg.tar.zst") && wanted_file(u, name))
				g_ptr_array_add(u->files, g_build_filename(out, entry, NULL));
			g_free(name);
		}
		if (dir)
			g_dir_close(dir);
		g_free(out);
		if (u->files->len)
			set_state(u, BUILT, NULL);
		else
			set_state(u, FAILED, "makep made no package file for what is needed");
	} else if (j && j->nospace) {
		dev_t dev;
		auto mount = mount_of(work_dir, &dev);
		auto why = g_strdup_printf("the disk ran out of space in %s", mount);
		set_state(u, FAILED, why);
		g_free(why);
		g_free(full_disk);
		full_disk = mount;
	} else {
		set_state(u, FAILED, "see the log");
	}
	char *b = work_path("build", u->dir), *s = work_path("src", u->dir);
	if (u->state == BUILT) {
		const char *argv[] = { "rm", "-rf", "--", b, s, NULL };
		run(argv, TRUE, cleaned);
	} else {
		cleaned(NULL, 0);
	}
	g_free(b);
	g_free(s);
}

static void build_next(void)
{
	if (stopping)
		return;
	if (stop_requested) {
		stop_all("stopped");
		return;
	}
	if (build_index >= order->len) {
		install_start(FALSE);
		return;
	}
	unit *u = order->pdata[build_index];
	if (!u->helper && !helpers_installed) {
		helpers_installed = TRUE;
		install_start(TRUE);
		return;
	}
	if (u->state != WAITING) {
		build_index++;
		build_next();
		return;
	}
	for (guint i = 0; i < build_index; i++) {
		unit *v = order->pdata[i];
		if ((v->state == FAILED || v->state == SKIPPED || v->state == NOT_DONE) && needs(u, v)) {
			auto why = g_strdup_printf("needs %s%s", v->helper ? "" : "the new ", v->base);
			set_state(u, SKIPPED, why);
			g_free(why);
			build_index++;
			build_next();
			return;
		}
	}
	set_state(u, BUILDING, NULL);
	auto label = g_strdup_printf("Building %s (%u of %u)…", u->base, build_index + 1, order->len);
	gtk_label_set_text(GTK_LABEL(build_label), label);
	g_free(label);
	auto from = g_build_filename(repo_dir, "packages", u->dir, NULL);
	char *b = work_path("build", u->dir), *s = work_path("src", u->dir), *o = work_path("out", u->dir);
	g_mkdir_with_parents(s, 0755);
	g_mkdir_with_parents(o, 0755);
	auto parent = g_path_get_dirname(b);
	g_mkdir_with_parents(parent, 0755);
	g_free(parent);
	steps(built,
			args("cp", "-r", "--", from, b, NULL),
			args("makep", "-C", b, "-s", s, "-o", o, "-a", u->build_arch, NULL),
			NULL);
	g_free(from);
	g_free(b);
	g_free(s);
	g_free(o);
}

static void deps_done(job *j, int status)
{
	(void)status;
	if (j)
		reload_db();
	gtk_widget_set_sensitive(build_cancel, !stop_requested);
	for (guint i = 0; i < order->len; i++) {
		unit *u = order->pdata[i];
		auto m = missing_deps(u);
		auto left = g_ptr_array_new();
		for (guint k = 0; k < m->len; k++)
			if (!helper_provides(m->pdata[k]))
				g_ptr_array_add(left, m->pdata[k]);
		if (left->len) {
			g_ptr_array_add(left, NULL);
			auto list = g_strjoinv(", ", (char **)left->pdata);
			auto why = g_strdup_printf("needs %s, which could not be installed", list);
			set_state(u, FAILED, why);
			g_free(why);
			g_free(list);
		}
		g_ptr_array_unref(left);
		g_ptr_array_unref(m);
	}
	build_index = 0;
	helpers_installed = FALSE;
	build_next();
}

static void install_repo_needed(void)
{
	if (!repo_needed->len) {
		deps_done(NULL, 0);
		return;
	}
	gtk_label_set_text(GTK_LABEL(build_label), "Installing what the builds need. Type your password if it is asked for.");
	gtk_widget_set_sensitive(build_cancel, FALSE);
	auto argv = g_ptr_array_new();
	for (auto s = (const char *[]){ "tinyhat-root", "--why", "Installing what is needed for building the packages from the main branch of Tiny Hat.",
			"tipi", "install", "--yes", "--asdeps", "--needed", NULL };
			*s; s++)
		g_ptr_array_add(argv, (gpointer)*s);
	for (guint i = 0; i < repo_needed->len; i++)
		g_ptr_array_add(argv, repo_needed->pdata[i]);
	g_ptr_array_add(argv, NULL);
	run((const char *const *)argv->pdata, FALSE, deps_done);
	g_ptr_array_unref(argv);
}

static GtkWidget *status_row(unit *u);

static void show_rows(void)
{
	GtkWidget *child;
	while ((child = gtk_widget_get_first_child(build_list)))
		gtk_list_box_remove(GTK_LIST_BOX(build_list), child);
	for (guint i = 0; i < order->len; i++) {
		unit *u = order->pdata[i];
		g_ptr_array_set_size(u->files, 0);
		g_clear_pointer(&u->why, g_free);
		gtk_list_box_append(GTK_LIST_BOX(build_list), status_row(u));
	}
}

static void helpers_checked_out(gboolean ok, job *j)
{
	(void)j;
	if (stopping)
		return;
	if (stop_requested) {
		stop_all("stopped");
		return;
	}
	if (!ok)
		for (guint i = 0; i < order->len; i++)
			if (((unit *)order->pdata[i])->helper)
				set_state(order->pdata[i], FAILED, "could not download its files");
	install_repo_needed();
}

static void probe_next(void);

static void plan(void)
{
	auto sel = g_ptr_array_new();
	for (guint i = 0; i < order->len; i++)
		if (!((unit *)order->pdata[i])->helper)
			g_ptr_array_add(sel, order->pdata[i]);
	g_ptr_array_set_size(repo_needed, 0);
	auto unknown = g_ptr_array_new_with_free_func(g_free);
	auto helpers = plan_helpers(all_units, sel, sysarch, known, repo_needed, unknown);
	if (unknown->len) {
		for (guint i = 0; i < unknown->len; i++)
			g_ptr_array_add(probe_list, g_strdup(unknown->pdata[i]));
		g_ptr_array_unref(unknown);
		g_ptr_array_unref(helpers);
		g_ptr_array_unref(sel);
		probe_next();
		return;
	}
	g_ptr_array_unref(unknown);
	g_ptr_array_unref(order);
	order = build_order(helpers);
	g_ptr_array_extend_and_steal(order, build_order(sel));
	g_ptr_array_unref(sel);
	if (!helpers->len) {
		g_ptr_array_unref(helpers);
		install_repo_needed();
		return;
	}
	show_rows();
	gtk_label_set_text(GTK_LABEL(build_label), "Downloading the files of what is built from main for building…");
	auto add = g_ptr_array_new();
	for (auto s = (const char *[]){ "git", "-C", repo_dir, "sparse-checkout", "add", NULL }; *s; s++)
		g_ptr_array_add(add, g_strdup(*s));
	for (guint i = 0; i < helpers->len; i++)
		g_ptr_array_add(add, g_strdup_printf("/packages/%s/", ((unit *)helpers->pdata[i])->dir));
	g_ptr_array_add(add, NULL);
	g_ptr_array_unref(helpers);
	steps(helpers_checked_out, (char **)g_ptr_array_free(add, FALSE), NULL);
}

static void updated(job *j, int status)
{
	(void)j;
	(void)status;
	if (stopping)
		return;
	gtk_widget_set_sensitive(build_cancel, !stop_requested);
	if (stop_requested) {
		stop_all("stopped");
		return;
	}
	probe_next();
}

static void probed(job *j, int status)
{
	char *name = g_ptr_array_steal_index(probe_list, 0);
	if (stopping) {
		g_free(name);
		return;
	}
	if (stop_requested || j->cancelled) {
		g_free(name);
		stop_all("stopped");
		return;
	}
	if (sentinel_pending) {
		sentinel_pending = FALSE;
		probe_works = status == 0;
		if (!probe_works && !update_tried) {
			update_tried = TRUE;
			sentinel_pending = TRUE;
			g_ptr_array_insert(probe_list, 0, name);
			gtk_label_set_text(GTK_LABEL(build_label), "Downloading the package lists. Type your password if it is asked for.");
			gtk_widget_set_sensitive(build_cancel, FALSE);
			const char *argv[] = { "tinyhat-root", "--why", "Downloading the package lists, to find what building the packages from main needs.",
				"tipi", "update", NULL };
			run(argv, FALSE, updated);
			return;
		}
		g_free(name);
	} else {
		g_hash_table_insert(known, name, GINT_TO_POINTER(probe_works && status == 0 ? FROM_REPO : FROM_MAIN));
	}
	probe_next();
}

static void probe_next(void)
{
	if (!probe_list->len) {
		plan();
		return;
	}
	gtk_label_set_text(GTK_LABEL(build_label), "Checking where to get what the builds need…");
	const char *argv[] = { "tipi", "-n", "install", "--asdeps", "--needed", probe_list->pdata[0], NULL };
	run(argv, TRUE, probed);
}

static void checked_out(gboolean ok, job *j)
{
	(void)j;
	if (stopping)
		return;
	if (stop_requested) {
		stop_all("stopped");
		return;
	}
	if (!ok) {
		for (guint i = 0; i < order->len; i++)
			set_state(order->pdata[i], FAILED, "could not download its files");
		finish("Could not download the package files. Nothing was installed.");
		return;
	}
	g_clear_pointer(&known, g_hash_table_unref);
	known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_clear_pointer(&probe_list, g_ptr_array_unref);
	probe_list = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(probe_list, g_strdup("glibc"));
	sentinel_pending = TRUE;
	probe_works = FALSE;
	update_tried = FALSE;
	auto sel = g_ptr_array_new();
	for (guint i = 0; i < order->len; i++)
		g_ptr_array_add(sel, order->pdata[i]);
	auto missing = direct_missing(sel);
	g_ptr_array_unref(sel);
	if (!missing->len)
		g_ptr_array_set_size(probe_list, 0);
	g_ptr_array_unref(missing);
	if (probe_list->len)
		probe_next();
	else
		plan();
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

static void begin_build(void)
{
	g_clear_pointer(&order, g_ptr_array_unref);
	g_clear_pointer(&repo_needed, g_ptr_array_unref);
	repo_needed = g_ptr_array_new_with_free_func(g_free);
	auto sel = selected();
	for (guint i = 0; all_units && i < all_units->len; i++)
		((unit *)all_units->pdata[i])->helper = FALSE;
	order = build_order(sel);
	g_ptr_array_unref(sel);
	show_rows();
	g_mkdir_with_parents(work_dir, 0755);
	auto path = g_build_filename(work_dir, "upgrade.log", NULL);
	auto file = g_file_new_for_path(path);
	g_clear_object(&log_file);
	log_file = G_OUTPUT_STREAM(g_file_replace(file, NULL, FALSE, G_FILE_CREATE_NONE, NULL, NULL));
	g_object_unref(file);
	g_free(path);
	finished = FALSE;
	stop_requested = FALSE;
	g_clear_pointer(&full_disk, g_free);
	gtk_widget_set_visible(build_spinner, TRUE);
	gtk_spinner_set_spinning(GTK_SPINNER(build_spinner), TRUE);
	gtk_widget_set_sensitive(build_cancel, TRUE);
	gtk_button_set_label(GTK_BUTTON(build_cancel), "_Stop");
	gtk_label_set_text(GTK_LABEL(build_label), "Downloading the files of the picked packages…");
	gtk_stack_set_visible_child_name(GTK_STACK(stack), "build");
	char *b = g_build_filename(work_dir, "build", NULL), *o = g_build_filename(work_dir, "out", NULL);
	auto add = g_ptr_array_new();
	for (auto s = (const char *[]){ "git", "-C", repo_dir, "sparse-checkout", "add", NULL }; *s; s++)
		g_ptr_array_add(add, g_strdup(*s));
	for (guint i = 0; i < order->len; i++)
		g_ptr_array_add(add, g_strdup_printf("/packages/%s/", ((unit *)order->pdata[i])->dir));
	g_ptr_array_add(add, NULL);
	steps(checked_out, args("rm", "-rf", "--", b, o, NULL), (char **)g_ptr_array_free(add, FALSE), NULL);
	g_free(b);
	g_free(o);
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
	if (running && !running->group)
		return TRUE;
	stopping = TRUE;
	stop_running();
	return FALSE;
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
	g_signal_connect_swapped(go, "clicked", G_CALLBACK(fetch_start), NULL);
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
	deps_label = wrap_label(NULL);
	gtk_widget_add_css_class(deps_label, "dim-label");
	gtk_box_append(GTK_BOX(box), deps_label);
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
	sysarch = system_arch(OS_RELEASE);
	repo_dir = g_build_filename(g_get_user_cache_dir(), "tinyhat", "main", NULL);
	work_dir = g_build_filename(g_get_user_cache_dir(), "tinyhat", "upgrade-main", NULL);
	auto parent = g_path_get_dirname(repo_dir);
	g_mkdir_with_parents(parent, 0755);
	g_free(parent);
	gtk_stack_add_named(GTK_STACK(stack), warn_page(), "warn");
	gtk_stack_add_named(GTK_STACK(stack), fetch_page(), "fetch");
	gtk_stack_add_named(GTK_STACK(stack), pick_page(), "pick");
	gtk_stack_add_named(GTK_STACK(stack), none_page(), "none");
	gtk_stack_add_named(GTK_STACK(stack), build_page(), "build");
	gtk_stack_set_visible_child_name(GTK_STACK(stack), "warn");
	gtk_window_present(GTK_WINDOW(win));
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
