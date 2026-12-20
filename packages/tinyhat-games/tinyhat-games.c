#include <dlfcn.h>
#include <glib/gstdio.h>
#include <unistd.h>
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <sys/wait.h>

#define VERSION "1"
#define CNC_URL "https://github.com/FunkyFr3sh/cnc-ddraw/releases/download/v7.1.0.0/cnc-ddraw.zip"
#define CNC_SUM "0b13ab89a64c9918189b1dadd449ef6ed3cb3b7b19cabd96d8adbd95505bb908"
#define BNET_URL "https://www.battle.net/download/getInstallerForGame?os=win&version=LIVE&gameProgram=BATTLENET_APP"
#define BNET_EXE "drive_c/Program Files (x86)/Battle.net/Battle.net.exe"
#define RUN_WRAPPER "t=$(date +%s); \"$@\"; s=$?; [ -z \"$TINYHAT_GAMES_RESULT\" ] || echo \"$s $(($(date +%s) - t))\" > \"$TINYHAT_GAMES_RESULT\"; wineserver -w; exit $s"
#define SETUP_OVERRIDES "winemenubuilder.exe=d;winedbg.exe=d;mscoree=d;mshtml=d"

typedef struct {
	char *id, *dir, *name, *exe, *args, *desktop, *catalog, *platform;
	gboolean rom, downloading, fresh, favorite, cnc, net, sandbox, unsandboxed_once, sandboxed_once, ran_sandboxed, stopping, running, icon_tried;
	GSubprocess *proc;
	gint64 played, started, last;
	GdkTexture *icon;
	GtkWidget *card, *play, *timelabel, *shield;
} game;

typedef enum { STEP_RUN, STEP_FN } step_kind;

typedef struct step step;
typedef gboolean (*step_fn)(game *g, step *s);

struct step {
	step_kind kind;
	char *label, **argv, *cwd, *overrides;
	gboolean must_succeed;
	step_fn fn;
	char *data;
};

static GtkApplication *app;
static GtkWidget *win, *stack, *flow, *busybar, *busylabel, *spinner, *views, *explore_box;
static GPtrArray *games, *gone_games;
static GQueue steps = G_QUEUE_INIT;
static game *busy_game;
static char *setup_file;

static void refresh(void);
static void load_games(void);
static GPtrArray *rom_files(game *g);
static void fill_explore(void);
static void update_play(game *g);
static void run_next(void);
static void play_now(game *g);
static void discard_game(game *g);
static gboolean have_vulkan(void);
static gboolean slow_gpu(void);
static gboolean has_shortcut(game *g);
static void write_shortcut(game *g);
static void remove_shortcut(game *g);

static void free_id(gpointer data, GClosure *closure)
{
	(void)closure;
	g_free(data);
}

static char *data_dir(void)
{
	return g_build_filename(g_get_user_data_dir(), "tinyhat-games", NULL);
}

static void migrate_old_name(void)
{
	const char *bases[] = { g_get_user_data_dir(), g_get_user_cache_dir() };
	for (int i = 0; i < 2; i++) {
		char *from = g_build_filename(bases[i], "tiny-ludo", NULL);
		char *to = g_build_filename(bases[i], "tinyhat-games", NULL);
		if (g_file_test(from, G_FILE_TEST_IS_DIR) && !g_file_test(from, G_FILE_TEST_IS_SYMLINK) && !g_file_test(to, G_FILE_TEST_EXISTS)
				&& g_rename(from, to) == 0 && i == 0)
			if (symlink("tinyhat-games", from) != 0)
				g_printerr("tinyhat-games: could not link %s\n", from);
		g_free(from);
		g_free(to);
	}
	char *apps = g_build_filename(g_get_user_data_dir(), "applications", NULL);
	GDir *d = g_dir_open(apps, 0, NULL);
	const char *n;
	while (d && (n = g_dir_read_name(d))) {
		if (!g_str_has_prefix(n, "tiny-ludo-") || !g_str_has_suffix(n, ".desktop"))
			continue;
		char *from = g_build_filename(apps, n, NULL), *text = NULL;
		char *to = g_strdup_printf("%s/tinyhat-games-%s", apps, n + strlen("tiny-ludo-"));
		if (g_file_get_contents(from, &text, NULL, NULL)) {
			GString *t = g_string_new(text);
			g_string_replace(t, "Exec=tiny-ludo ", "Exec=tinyhat-games ", 0);
			g_string_replace(t, "(Tiny Ludo)", "(Game Library)", 0);
			if (g_file_set_contents(to, t->str, -1, NULL))
				g_unlink(from);
			g_string_free(t, TRUE);
		}
		g_free(text);
		g_free(from);
		g_free(to);
	}
	if (d)
		g_dir_close(d);
	g_free(apps);
}

static char *cache_dir(void)
{
	return g_build_filename(g_get_user_cache_dir(), "tinyhat-games", NULL);
}

static char *prefix_of(game *g)
{
	return g_build_filename(g->dir, "prefix", NULL);
}

static void alert(const char *title, const char *detail)
{
	GtkAlertDialog *d = gtk_alert_dialog_new("%s", title);
	if (detail)
		gtk_alert_dialog_set_detail(d, detail);
	gtk_alert_dialog_show(d, GTK_WINDOW(win));
	g_object_unref(d);
}

static gboolean is_x86_64(void)
{
	struct utsname u;
	return uname(&u) == 0 && strcmp(u.machine, "x86_64") == 0;
}

static void game_free(game *g)
{
	g_free(g->id);
	g_free(g->dir);
	g_free(g->name);
	g_free(g->exe);
	g_free(g->args);
	g_free(g->desktop);
	g_free(g->catalog);
	g_free(g->platform);
	g_clear_object(&g->icon);
	g_clear_object(&g->proc);
	g_free(g);
}

static void step_free(step *s)
{
	g_free(s->label);
	g_strfreev(s->argv);
	g_free(s->cwd);
	g_free(s->overrides);
	g_free(s->data);
	g_free(s);
}

static gboolean save_game(game *g)
{
	GKeyFile *k = g_key_file_new();
	g_key_file_set_string(k, "Game", "Name", g->name);
	g_key_file_set_string(k, "Game", "Exe", g->exe ? g->exe : "");
	g_key_file_set_string(k, "Game", "Args", g->args ? g->args : "");
	g_key_file_set_string(k, "Game", "Desktop", g->desktop ? g->desktop : "");
	g_key_file_set_boolean(k, "Game", "CncDdraw", g->cnc);
	g_key_file_set_string(k, "Game", "Runner", g->catalog ? "catalog" : g->rom ? "rom" : "wine");
	if (g->catalog)
		g_key_file_set_string(k, "Game", "Catalog", g->catalog);
	if (g->catalog || g->platform)
		g_key_file_set_string(k, "Game", "Platform", g->platform ? g->platform : "");
	g_key_file_set_boolean(k, "Game", "Network", g->net);
	g_key_file_set_boolean(k, "Game", "Sandbox", g->sandbox);
	g_key_file_set_int64(k, "Game", "LastPlayed", g->last);
	g_key_file_set_int64(k, "Game", "PlaySeconds", g->played);
	g_key_file_set_boolean(k, "Game", "Favorite", g->favorite);
	char *path = g_build_filename(g->dir, "game.ini", NULL);
	GError *err = NULL;
	gboolean ok = g_key_file_save_to_file(k, path, &err);
	if (!ok) {
		alert("Could not save the game settings", err->message);
		g_error_free(err);
	}
	g_free(path);
	g_key_file_unref(k);
	return ok;
}

static game *load_game(const char *dir, const char *id)
{
	char *path = g_build_filename(dir, id, "game.ini", NULL);
	GKeyFile *k = g_key_file_new();
	game *g = NULL;
	if (g_key_file_load_from_file(k, path, G_KEY_FILE_NONE, NULL)) {
		g = g_new0(game, 1);
		g->id = g_strdup(id);
		g->dir = g_build_filename(dir, id, NULL);
		g->name = g_key_file_get_string(k, "Game", "Name", NULL);
		if (!g->name)
			g->name = g_strdup(id);
		g->exe = g_key_file_get_string(k, "Game", "Exe", NULL);
		g->args = g_key_file_get_string(k, "Game", "Args", NULL);
		g->desktop = g_key_file_get_string(k, "Game", "Desktop", NULL);
		g->cnc = g_key_file_get_boolean(k, "Game", "CncDdraw", NULL);
		char *runner = g_key_file_get_string(k, "Game", "Runner", NULL);
		if (g_strcmp0(runner, "catalog") == 0)
			g->catalog = g_key_file_get_string(k, "Game", "Catalog", NULL);
		g->rom = g_strcmp0(runner, "rom") == 0;
		g->platform = g_key_file_get_string(k, "Game", "Platform", NULL);
		if (g->platform && !*g->platform)
			g_clear_pointer(&g->platform, g_free);
		g_free(runner);
		g->net = !g_key_file_has_key(k, "Game", "Network", NULL) || g_key_file_get_boolean(k, "Game", "Network", NULL);
		g->sandbox = !g_key_file_has_key(k, "Game", "Sandbox", NULL) || g_key_file_get_boolean(k, "Game", "Sandbox", NULL);
		g->last = g_key_file_get_int64(k, "Game", "LastPlayed", NULL);
		g->played = g_key_file_get_int64(k, "Game", "PlaySeconds", NULL);
		g->favorite = g_key_file_get_boolean(k, "Game", "Favorite", NULL);
	}
	g_key_file_unref(k);
	g_free(path);
	return g;
}

static gboolean is_wine_game(const game *g)
{
	return !g->catalog && !g->rom;
}

static gboolean is_windows_game(const game *g)
{
	return !g->platform || !*g->platform || g_str_has_prefix(g->platform, "win");
}

static gint by_name(gconstpointer a, gconstpointer b)
{
	const game *x = *(game *const *)a, *y = *(game *const *)b;
	if (x->favorite != y->favorite)
		return x->favorite ? -1 : 1;
	if (is_windows_game(x) != is_windows_game(y))
		return is_windows_game(x) ? 1 : -1;
	if (x->last != y->last)
		return x->last > y->last ? -1 : 1;
	return g_utf8_collate(x->name, y->name);
}

static GHashTable *missing_catalog_games(GPtrArray *all)
{
	GHashTable *gone = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	GPtrArray *argv = g_ptr_array_new();
	g_ptr_array_add(argv, "tinyhat-getgame");
	g_ptr_array_add(argv, "--missing");
	for (guint i = 0; i < all->len; i++) {
		game *g = g_ptr_array_index(all, i);
		if (g->catalog && !g->fresh)
			g_ptr_array_add(argv, g->catalog);
	}
	g_ptr_array_add(argv, NULL);
	char *out = NULL;
	gint status = 0;
	if (argv->len > 3 && g_spawn_sync(NULL, (char **)argv->pdata, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
			NULL, NULL, &out, NULL, &status, NULL) && out) {
		char **lines = g_strsplit(out, "\n", -1);
		for (char **l = lines; *l; l++)
			if (**l)
				g_hash_table_add(gone, g_strdup(*l));
		g_strfreev(lines);
	}
	g_free(out);
	g_ptr_array_free(argv, TRUE);
	return gone;
}

static gboolean files_gone(const game *g, GHashTable *gone_catalog)
{
	if (g->catalog)
		return g_hash_table_contains(gone_catalog, g->catalog);
	return g->exe && *g->exe && !g_file_test(g->exe, G_FILE_TEST_EXISTS);
}

static game *take_gone_game(const char *name)
{
	for (guint i = 0; gone_games && i < gone_games->len; i++)
		if (g_ascii_strcasecmp(((game *)g_ptr_array_index(gone_games, i))->name, name) == 0)
			return g_ptr_array_steal_index(gone_games, i);
	return NULL;
}

static game *find_game(const char *id)
{
	for (guint i = 0; games && i < games->len; i++) {
		game *g = g_ptr_array_index(games, i);
		if (strcmp(g->id, id) == 0)
			return g;
	}
	return NULL;
}

static char *make_id(const char *name)
{
	GString *s = g_string_new(NULL);
	char *lower = g_utf8_strdown(name, -1);
	for (const char *p = lower; *p; p++) {
		if (g_ascii_isalnum(*p))
			g_string_append_c(s, *p);
		else if (s->len && s->str[s->len - 1] != '-')
			g_string_append_c(s, '-');
	}
	g_free(lower);
	while (s->len && s->str[s->len - 1] == '-')
		g_string_truncate(s, s->len - 1);
	if (!s->len)
		g_string_assign(s, "game");
	char *dir = data_dir();
	char *base = g_strdup(s->str);
	for (int n = 2;; n++) {
		char *path = g_build_filename(dir, s->str, NULL);
		gboolean taken = g_file_test(path, G_FILE_TEST_EXISTS);
		g_free(path);
		if (!taken)
			break;
		g_string_printf(s, "%s-%d", base, n);
	}
	g_free(base);
	g_free(dir);
	return g_string_free(s, FALSE);
}

typedef struct {
	const unsigned char *p;
	gsize len, rsrc;
} pe_file;

static gboolean need(const pe_file *f, gsize off, gsize n)
{
	return off <= f->len && n <= f->len - off;
}

static guint32 rd16(const pe_file *f, gsize off)
{
	return need(f, off, 2) ? (guint32)f->p[off] | (guint32)f->p[off + 1] << 8 : 0;
}

static guint32 rd32(const pe_file *f, gsize off)
{
	return need(f, off, 4) ? rd16(f, off) | rd16(f, off + 2) << 16 : 0;
}

static gsize res_entry(const pe_file *f, gsize dir, gint64 id)
{
	if (!need(f, dir, 16))
		return 0;
	guint32 n = rd16(f, dir + 12) + rd16(f, dir + 14);
	for (guint32 i = 0; i < n; i++) {
		gsize e = dir + 16 + (gsize)i * 8;
		if (id < 0 || (!(rd32(f, e) & 0x80000000u) && rd32(f, e) == (guint32)id))
			return e;
	}
	return 0;
}

static gboolean res_data(const pe_file *f, gint64 type, gint64 name, gsize *off, gsize *size, gsize sections, guint32 nsec)
{
	gsize dir = f->rsrc;
	gint64 ids[3] = { type, name, -1 };
	for (int level = 0; level < 3; level++) {
		gsize e = res_entry(f, dir, ids[level]);
		if (!e)
			return FALSE;
		guint32 to = rd32(f, e + 4);
		if (level < 2 && !(to & 0x80000000u))
			return FALSE;
		dir = f->rsrc + (to & 0x7fffffffu);
	}
	guint32 rva = rd32(f, dir), sz = rd32(f, dir + 4);
	for (guint32 i = 0; i < nsec; i++) {
		gsize s = sections + (gsize)i * 40;
		guint32 va = rd32(f, s + 12), vsize = rd32(f, s + 8), raw = rd32(f, s + 20), rawsize = rd32(f, s + 16);
		guint32 span = vsize > rawsize ? vsize : rawsize;
		if (rva >= va && rva - va < span) {
			*off = raw + (rva - va);
			*size = sz;
			return need(f, *off, *size);
		}
	}
	return FALSE;
}

static GdkTexture *decode_icon(const pe_file *f, gsize off, gsize size)
{
	if (size >= 8 && memcmp(f->p + off, "\x89PNG", 4) == 0) {
		GBytes *b = g_bytes_new(f->p + off, size);
		GdkTexture *t = gdk_texture_new_from_bytes(b, NULL);
		g_bytes_unref(b);
		return t;
	}
	pe_file d = { f->p + off, size, 0 };
	guint32 hdr = rd32(&d, 0), w = rd32(&d, 4), h = rd32(&d, 8) / 2, bpp = rd16(&d, 14), used = rd32(&d, 32);
	if (hdr < 40 || w == 0 || h == 0 || w > 512 || h > 512 || !(bpp == 1 || bpp == 4 || bpp == 8 || bpp == 24 || bpp == 32))
		return NULL;
	guint32 colors = bpp <= 8 ? (used ? used : 1u << bpp) : 0;
	gsize pal = hdr, xor_off = pal + (gsize)colors * 4, stride = ((gsize)w * bpp + 31) / 32 * 4;
	gsize and_off = xor_off + stride * h, and_stride = ((gsize)w + 31) / 32 * 4;
	if (!need(&d, xor_off, stride * h))
		return NULL;
	gboolean has_mask = need(&d, and_off, and_stride * h);
	gboolean any_alpha = FALSE;
	guchar *rgba = g_malloc0((gsize)w * h * 4);
	for (guint32 y = 0; y < h; y++) {
		gsize row = xor_off + (gsize)(h - 1 - y) * stride;
		for (guint32 x = 0; x < w; x++) {
			guchar *o = rgba + ((gsize)y * w + x) * 4;
			guint32 b, g, r, a = 255;
			if (bpp == 32) {
				b = d.p[row + x * 4], g = d.p[row + x * 4 + 1], r = d.p[row + x * 4 + 2], a = d.p[row + x * 4 + 3];
				any_alpha |= a != 0;
			} else if (bpp == 24) {
				b = d.p[row + x * 3], g = d.p[row + x * 3 + 1], r = d.p[row + x * 3 + 2];
			} else {
				guint32 bit = x * bpp, idx = (d.p[row + bit / 8] >> (8 - bpp - bit % 8)) & ((1u << bpp) - 1);
				gsize c = pal + (gsize)idx * 4;
				b = rd16(&d, c) & 255, g = rd16(&d, c + 1) & 255, r = rd16(&d, c + 2) & 255;
			}
			o[0] = (guchar)r, o[1] = (guchar)g, o[2] = (guchar)b, o[3] = (guchar)a;
		}
	}
	if (bpp != 32 || !any_alpha) {
		for (guint32 y = 0; y < h; y++) {
			gsize row = and_off + (gsize)(h - 1 - y) * and_stride;
			for (guint32 x = 0; x < w; x++) {
				gboolean transparent = has_mask && (d.p[row + x / 8] >> (7 - x % 8) & 1);
				rgba[((gsize)y * w + x) * 4 + 3] = transparent ? 0 : 255;
			}
		}
	}
	GBytes *bytes = g_bytes_new_take(rgba, (gsize)w * h * 4);
	GdkTexture *t = gdk_memory_texture_new((int)w, (int)h, GDK_MEMORY_R8G8B8A8, bytes, (gsize)w * 4);
	g_bytes_unref(bytes);
	return t;
}

static gboolean ne_res(const pe_file *f, gsize ne, guint32 type, guint32 id, gsize *off, gsize *size)
{
	gsize rt = ne + rd16(f, ne + 0x24), p = rt + 2;
	guint32 shift = rd16(f, rt);
	if (rd16(f, ne + 0x24) == rd16(f, ne + 0x26) || shift > 16)
		return FALSE;
	while (need(f, p, 8)) {
		guint32 t = rd16(f, p), n = rd16(f, p + 2);
		if (!t)
			break;
		for (guint32 i = 0; i < n; i++) {
			gsize e = p + 8 + (gsize)i * 12;
			if (!need(f, e, 12))
				return FALSE;
			if (t == (0x8000u | type) && (!id || rd16(f, e + 6) == (0x8000u | id))) {
				*off = (gsize)rd16(f, e) << shift;
				*size = (gsize)rd16(f, e + 2) << shift;
				if (*off + *size > f->len && *off < f->len)
					*size = f->len - *off;
				return need(f, *off, *size);
			}
		}
		p += 8 + (gsize)n * 12;
	}
	return FALSE;
}

static guint32 best_group_icon(const pe_file *gr)
{
	guint32 count = rd16(gr, 4), best_id = 0, best_score = 0;
	for (guint32 i = 0; i < count; i++) {
		gsize e = 6 + (gsize)i * 14;
		if (!need(gr, e, 14))
			break;
		guint32 w = gr->p[e], bpp = rd16(gr, e + 6);
		guint32 score = (w ? w : 256) * 64 + (bpp ? bpp : 4);
		if (score > best_score)
			best_score = score, best_id = rd16(gr, e + 12);
	}
	return best_id;
}

static GdkTexture *exe_icon(const char *path)
{
	GMappedFile *m = g_mapped_file_new(path, FALSE, NULL);
	if (!m)
		return NULL;
	pe_file f = { (const unsigned char *)g_mapped_file_get_contents(m), g_mapped_file_get_length(m), 0 };
	GdkTexture *t = NULL;
	guint32 pe = rd32(&f, 0x3c);
	if (f.len > 0x40 && f.p[0] == 'M' && f.p[1] == 'Z' && need(&f, pe, 24) && memcmp(f.p + pe, "PE\0\0", 4) == 0) {
		gsize coff = pe + 4, opt = coff + 20;
		guint32 nsec = rd16(&f, coff + 2), optsize = rd16(&f, coff + 16), magic = rd16(&f, opt);
		gsize dd = opt + (magic == 0x20b ? 112 : 96);
		gsize sections = opt + optsize;
		guint32 res_rva = rd32(&f, dd + 16);
		for (guint32 i = 0; res_rva && i < nsec; i++) {
			gsize s = sections + (gsize)i * 40;
			guint32 va = rd32(&f, s + 12), vsize = rd32(&f, s + 8), raw = rd32(&f, s + 20);
			if (res_rva >= va && res_rva - va < vsize)
				f.rsrc = raw + (res_rva - va);
		}
		gsize goff, gsize_;
		if (f.rsrc && res_data(&f, 14, -1, &goff, &gsize_, sections, nsec)) {
			pe_file gr = { f.p + goff, gsize_, 0 };
			guint32 best_id = best_group_icon(&gr);
			gsize ioff, isize;
			if (best_id && res_data(&f, 3, best_id, &ioff, &isize, sections, nsec))
				t = decode_icon(&f, ioff, isize);
		}
	} else if (f.len > 0x40 && f.p[0] == 'M' && f.p[1] == 'Z' && pe >= 0x40 && need(&f, pe, 0x40) && memcmp(f.p + pe, "NE", 2) == 0) {
		gsize goff, gsize_, ioff, isize;
		if (ne_res(&f, pe, 14, 0, &goff, &gsize_)) {
			pe_file gr = { f.p + goff, gsize_, 0 };
			guint32 best_id = best_group_icon(&gr);
			if (best_id && ne_res(&f, pe, 3, best_id, &ioff, &isize))
				t = decode_icon(&f, ioff, isize);
		} else if (ne_res(&f, pe, 3, 0, &ioff, &isize)) {
			t = decode_icon(&f, ioff, isize);
		}
	}
	g_mapped_file_unref(m);
	return t;
}

enum { EXE_OTHER, EXE_DOS, EXE_WIN16, EXE_PE };

typedef struct {
	int kind;
	guint32 machine;
	gboolean ddraw;
	char *product;
} exe_facts;

static gsize rva_to_off(const pe_file *f, gsize sections, guint32 nsec, guint32 rva)
{
	for (guint32 i = 0; i < nsec; i++) {
		gsize s = sections + (gsize)i * 40;
		guint32 va = rd32(f, s + 12), vsize = rd32(f, s + 8), raw = rd32(f, s + 20), rawsize = rd32(f, s + 16);
		guint32 span = vsize > rawsize ? vsize : rawsize;
		if (rva >= va && rva - va < span)
			return raw + (rva - va);
	}
	return 0;
}

static char *utf16_at(const pe_file *f, gsize off, gsize max)
{
	GArray *a = g_array_new(TRUE, TRUE, sizeof(gunichar2));
	for (gsize i = 0; i < max && need(f, off + i * 2, 2); i++) {
		gunichar2 c = (gunichar2)rd16(f, off + i * 2);
		if (!c)
			break;
		g_array_append_val(a, c);
	}
	char *s = g_utf16_to_utf8((gunichar2 *)a->data, a->len, NULL, NULL, NULL);
	g_array_free(a, TRUE);
	return s;
}

static char *version_string(const pe_file *f, gsize off, gsize end, const char *key, int depth)
{
	while (depth < 5 && off + 6 <= end) {
		guint32 len = rd16(f, off), vlen = rd16(f, off + 2), type = rd16(f, off + 4);
		if (len < 6 || off + len > end)
			break;
		gsize k = off + 6;
		gsize keylen = 0;
		while (need(f, k + keylen * 2, 2) && rd16(f, k + keylen * 2))
			keylen++;
		char *name = utf16_at(f, k, keylen);
		gsize value = (k + (keylen + 1) * 2 + 3) & ~(gsize)3;
		gsize children = (value + (type == 1 ? vlen * 2 : vlen) + 3) & ~(gsize)3;
		char *found = NULL;
		if (name && strcmp(name, key) == 0 && type == 1 && vlen > 0)
			found = utf16_at(f, value, vlen);
		else if (children < off + len)
			found = version_string(f, children, off + len, key, depth + 1);
		g_free(name);
		if (found)
			return found;
		off = (off + len + 3) & ~(gsize)3;
	}
	return NULL;
}

static char *clean_product(char *name)
{
	static const char *drop[] = { "®", "™", "(R)", "(TM)", "(r)", "(tm)", NULL };
	static const char *tail[] = { " setup", " installer", " install", " installation", " launcher", NULL };
	if (!name)
		return NULL;
	GString *s = g_string_new(name);
	g_free(name);
	for (int i = 0; drop[i]; i++)
		g_string_replace(s, drop[i], "", 0);
	char *t = g_strstrip(g_string_free(s, FALSE));
	char *lower = g_utf8_strdown(t, -1);
	for (int i = 0; tail[i]; i++) {
		if (g_str_has_suffix(lower, tail[i]) && strlen(lower) > strlen(tail[i])) {
			t[strlen(t) - strlen(tail[i])] = 0;
			lower[strlen(lower) - strlen(tail[i])] = 0;
		}
	}
	gboolean generic = !*t || strstr(lower, "microsoft") || strstr(lower, "operating system") || strcmp(lower, "setup") == 0 ||
		strcmp(lower, "installer") == 0 || strcmp(lower, "install") == 0 || strstr(lower, "installshield") || strstr(lower, "inno setup");
	g_free(lower);
	if (generic) {
		g_free(t);
		return NULL;
	}
	g_strstrip(t);
	return t;
}

static exe_facts exe_inspect(const char *path)
{
	exe_facts e = { EXE_OTHER, 0, FALSE, NULL };
	GMappedFile *m = path ? g_mapped_file_new(path, FALSE, NULL) : NULL;
	if (!m)
		return e;
	pe_file f = { (const unsigned char *)g_mapped_file_get_contents(m), g_mapped_file_get_length(m), 0 };
	if (f.len < 0x40 || f.p[0] != 'M' || f.p[1] != 'Z') {
		g_mapped_file_unref(m);
		return e;
	}
	guint32 pe = rd32(&f, 0x3c);
	e.kind = EXE_DOS;
	if (pe >= 0x40 && need(&f, pe, 2) && memcmp(f.p + pe, "NE", 2) == 0)
		e.kind = EXE_WIN16;
	if (pe >= 0x40 && need(&f, pe, 24) && memcmp(f.p + pe, "PE\0\0", 4) == 0) {
		e.kind = EXE_PE;
		gsize coff = pe + 4, opt = coff + 20;
		e.machine = rd16(&f, coff);
		guint32 nsec = rd16(&f, coff + 2), optsize = rd16(&f, coff + 16), magic = rd16(&f, opt);
		gsize dd = opt + (magic == 0x20b ? 112 : 96), sections = opt + optsize;
		gsize imp = rva_to_off(&f, sections, nsec, rd32(&f, dd + 8));
		for (int i = 0; imp && i < 512; i++) {
			gsize d = imp + (gsize)i * 20;
			guint32 name_rva = rd32(&f, d + 12);
			if (!name_rva)
				break;
			gsize n = rva_to_off(&f, sections, nsec, name_rva);
			if (n && need(&f, n, 10) && g_ascii_strncasecmp((const char *)f.p + n, "ddraw.dll", 10) == 0)
				e.ddraw = TRUE;
		}
		f.rsrc = rva_to_off(&f, sections, nsec, rd32(&f, dd + 16));
		gsize voff, vsize;
		if (f.rsrc && res_data(&f, 16, -1, &voff, &vsize, sections, nsec)) {
			pe_file v = { f.p + voff, vsize, 0 };
			e.product = clean_product(version_string(&v, 0, vsize, "ProductName", 0));
			if (!e.product)
				e.product = clean_product(version_string(&v, 0, vsize, "FileDescription", 0));
		}
	}
	g_mapped_file_unref(m);
	return e;
}

static gboolean online(void)
{
	char *text = NULL;
	gboolean found = FALSE;
	if (g_file_get_contents("/proc/net/route", &text, NULL, NULL)) {
		char **lines = g_strsplit(text, "\n", -1);
		for (int i = 1; lines[i] && !found; i++) {
			char **f = g_strsplit_set(lines[i], " \t", -1);
			int n = 0;
			const char *col[4] = { NULL, NULL, NULL, NULL };
			for (int j = 0; f[j] && n < 4; j++)
				if (*f[j])
					col[n++] = f[j];
			found = n == 4 && strcmp(col[1], "00000000") == 0 && (strtoul(col[3], NULL, 16) & 1);
			g_strfreev(f);
		}
		g_strfreev(lines);
		g_free(text);
	}
	if (!found && g_file_get_contents("/proc/net/ipv6_route", &text, NULL, NULL)) {
		char **lines = g_strsplit(text, "\n", -1);
		for (int i = 0; lines[i] && !found; i++)
			found = g_str_has_prefix(lines[i], "00000000000000000000000000000000 00 ") && !strstr(lines[i], " lo");
		g_strfreev(lines);
		g_free(text);
	}
	return found;
}

static gboolean need_online(const char *what)
{
	if (online())
		return TRUE;
	char *t = g_strdup_printf("An internet connection is needed to %s", what);
	GtkAlertDialog *d = gtk_alert_dialog_new("%s", t);
	gtk_alert_dialog_set_detail(d, "Connect to a network, then try again.");
	gtk_alert_dialog_show(d, win ? GTK_WINDOW(win) : NULL);
	g_object_unref(d);
	g_free(t);
	return FALSE;
}

static gboolean wants_cnc(const char *exe)
{
	static const char *known[] = { "starcraft.exe", "diablo.exe", "warcraft ii bne.exe", "c&c95.exe", "ra95.exe", NULL };
	if (!exe)
		return FALSE;
	char *base = g_path_get_basename(exe);
	char *lower = g_utf8_strdown(base, -1);
	gboolean hit = g_strv_contains(known, lower);
	g_free(lower);
	g_free(base);
	if (!hit) {
		exe_facts e = exe_inspect(exe);
		hit = e.ddraw;
		g_free(e.product);
	}
	return hit;
}

static game *new_game(const char *name)
{
	char *dir = data_dir();
	game *g = g_new0(game, 1);
	g->id = make_id(name);
	g->dir = g_build_filename(dir, g->id, NULL);
	g->name = g_strdup(name);
	g->net = TRUE;
	g->sandbox = TRUE;
	g_free(dir);
	if (g_mkdir_with_parents(g->dir, 0755) != 0) {
		alert("Could not create the game folder", g->dir);
		game_free(g);
		return NULL;
	}
	return g;
}

static void set_env(GSubprocessLauncher *l, game *g, const char *overrides)
{
	char *prefix = prefix_of(g);
	g_subprocess_launcher_setenv(l, "WINEPREFIX", prefix, TRUE);
	g_subprocess_launcher_setenv(l, "WINEDEBUG", "-all", TRUE);
	if (!(g->cnc && is_wine_game(g) && slow_gpu()))
		g_subprocess_launcher_setenv(l, "TINYHAT_GAME", "1", TRUE);
	char *result = g_build_filename(g->dir, "last-run.txt", NULL);
	g_subprocess_launcher_setenv(l, "TINYHAT_GAMES_RESULT", result, TRUE);
	g_free(result);
	const char *base = overrides ? overrides : "winemenubuilder.exe=d;winedbg.exe=d";
	g_autofree char *all = have_vulkan() ? g_strdup(base) : g_strconcat(base, ";d3d8,d3d9,d3d10core,d3d11,dxgi=b", NULL);
	g_subprocess_launcher_setenv(l, "WINEDLLOVERRIDES", all, TRUE);
	g_free(prefix);
}

static void args(GPtrArray *a, ...)
{
	va_list ap;
	va_start(ap, a);
	for (const char *arg; (arg = va_arg(ap, const char *));)
		g_ptr_array_add(a, g_strdup(arg));
	va_end(ap);
}

static gboolean inside(const char *path, const char *dir)
{
	size_t n = strlen(dir);
	return strncmp(path, dir, n) == 0 && (path[n] == '/' || path[n] == 0);
}

static void sandbox_args(GPtrArray *a, game *g, const char *cwd)
{
	static const char *top[] = { "/bin", "/sbin", "/lib", "/lib32", "/lib64", NULL };
	args(a, "bwrap", "--unshare-user", "--unshare-ipc", "--unshare-pid", "--unshare-uts", "--unshare-cgroup-try",
		"--die-with-parent", "--new-session", "--ro-bind", "/usr", "/usr", "--ro-bind", "/etc", "/etc", NULL);
	for (int i = 0; top[i]; i++) {
		char *target = g_file_read_link(top[i], NULL);
		if (target)
			args(a, "--symlink", target, top[i], NULL);
		else if (g_file_test(top[i], G_FILE_TEST_IS_DIR))
			args(a, "--ro-bind", top[i], top[i], NULL);
		g_free(target);
	}
	args(a, "--ro-bind-try", "/var/cache/fontconfig", "/var/cache/fontconfig", "--proc", "/proc", "--dev", "/dev",
		"--dev-bind-try", "/dev/dri", "/dev/dri", "--dev-bind-try", "/dev/snd", "/dev/snd",
		"--dev-bind-try", "/dev/input", "/dev/input", "--dev-bind-try", "/dev/ntsync", "/dev/ntsync",
		"--dev-bind-try", "/dev/uinput", "/dev/uinput",
		"--ro-bind-try", "/sys", "/sys", "--ro-bind-try", "/run/udev", "/run/udev", NULL);
	if (!g->net)
		args(a, "--unshare-net", NULL);
	GDir *dev = g_dir_open("/dev", 0, NULL);
	if (dev) {
		const char *e;
		while ((e = g_dir_read_name(dev))) {
			if (g_str_has_prefix(e, "hidraw")) {
				char *node = g_build_filename("/dev", e, NULL);
				args(a, "--dev-bind-try", node, node, NULL);
				g_free(node);
			}
		}
		g_dir_close(dev);
	}
	const char *rt = g_get_user_runtime_dir();
	const char *wl = g_getenv("WAYLAND_DISPLAY");
	char *wayland = wl && wl[0] == '/' ? g_strdup(wl) : g_build_filename(rt, wl ? wl : "wayland-0", NULL);
	char *pipewire = g_build_filename(rt, "pipewire-0", NULL);
	char *bar = g_build_filename(rt, "tinyhat-bar", NULL);
	args(a, "--dir", rt, "--bind-try", wayland, wayland, "--bind-try", pipewire, pipewire, "--bind-try", bar, bar, NULL);
	g_free(bar);
	g_free(pipewire);
	g_free(wayland);
	char *tmp = g_build_filename(g->dir, "tmp", NULL);
	char *home = g_build_filename(g->dir, "home", NULL);
	g_mkdir_with_parents(tmp, 0700);
	g_mkdir_with_parents(home, 0700);
	args(a, "--bind", g->dir, g->dir, "--bind", tmp, "/tmp", "--setenv", "HOME", home, "--unsetenv", "DBUS_SESSION_BUS_ADDRESS", NULL);
	char *dir = g->exe && *g->exe && g->exe[0] == '/' ? g_path_get_dirname(g->exe) : NULL;
	if (dir && !inside(dir, g->dir) && g_file_test(dir, G_FILE_TEST_IS_DIR))
		args(a, "--bind", dir, dir, NULL);
	if (cwd && !inside(cwd, g->dir) && !(dir && inside(cwd, dir)))
		args(a, "--ro-bind", cwd, cwd, NULL);
	if (cwd)
		args(a, "--chdir", cwd, NULL);
	args(a, "--", "sh", "-c", RUN_WRAPPER, "sh", NULL);
	g_free(dir);
	g_free(home);
	g_free(tmp);
}

static GSubprocess *spawn(game *g, char **argv, const char *cwd, const char *overrides, gboolean log, GError **err)
{
	GSubprocessLauncher *l = g_subprocess_launcher_new(log ? G_SUBPROCESS_FLAGS_STDERR_MERGE : G_SUBPROCESS_FLAGS_NONE);
	set_env(l, g, overrides);
	if (cwd)
		g_subprocess_launcher_set_cwd(l, cwd);
	if (log) {
		char *path = g_build_filename(g->dir, "log.txt", NULL);
		g_subprocess_launcher_set_stdout_file_path(l, path);
		g_free(path);
	}
	GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
	if (g_str_has_prefix(argv[0], "wine") && ((g->sandbox && !g->unsandboxed_once) || g->sandboxed_once))
		sandbox_args(a, g, cwd);
	else if (g_str_has_prefix(argv[0], "wine"))
		args(a, "sh", "-c", RUN_WRAPPER, "sh", NULL);
	for (int i = 0; argv[i]; i++)
		g_ptr_array_add(a, g_strdup(argv[i]));
	g_ptr_array_add(a, NULL);
	GSubprocess *p = g_subprocess_launcher_spawnv(l, (const char *const *)a->pdata, err);
	g_ptr_array_free(a, TRUE);
	g_object_unref(l);
	return p;
}

static void queue_run(const char *label, gboolean must_succeed, const char *overrides, const char *cwd, ...)
{
	step *s = g_new0(step, 1);
	s->kind = STEP_RUN;
	s->label = g_strdup(label);
	s->must_succeed = must_succeed;
	s->overrides = g_strdup(overrides);
	s->cwd = g_strdup(cwd);
	GPtrArray *a = g_ptr_array_new();
	va_list ap;
	va_start(ap, cwd);
	for (const char *arg; (arg = va_arg(ap, const char *));)
		g_ptr_array_add(a, g_strdup(arg));
	va_end(ap);
	g_ptr_array_add(a, NULL);
	s->argv = (char **)g_ptr_array_free(a, FALSE);
	g_queue_push_tail(&steps, s);
}

static void queue_fn(const char *label, step_fn fn, const char *data)
{
	step *s = g_new0(step, 1);
	s->kind = STEP_FN;
	s->label = g_strdup(label);
	s->fn = fn;
	s->data = g_strdup(data);
	g_queue_push_tail(&steps, s);
}

static char *step_label;
static guint downloads;

static void show_busy(void)
{
	gboolean on = step_label || downloads;
	gtk_widget_set_visible(busybar, on);
	gtk_spinner_set_spinning(GTK_SPINNER(spinner), on);
	if (!on)
		return;
	g_autofree char *dl = downloads == 1 ? g_strdup("Downloading a game") : g_strdup_printf("Downloading %u games", downloads);
	g_autofree char *both = step_label && downloads ? g_strdup_printf("%s · %s", step_label, dl) : NULL;
	gtk_label_set_text(GTK_LABEL(busylabel), both ? both : step_label ? step_label : dl);
}

static void set_busy(const char *label)
{
	g_free(step_label);
	step_label = g_strdup(label);
	show_busy();
}

static gboolean installing(const game *g)
{
	return busy_game == g || g->downloading;
}

static void stop_steps(void)
{
	step *s;
	while ((s = g_queue_pop_head(&steps)))
		step_free(s);
	game *g = busy_game;
	busy_game = NULL;
	if (g && g->fresh)
		discard_game(g);
	set_busy(NULL);
	refresh();
}

static void step_done(GObject *src, GAsyncResult *res, gpointer user)
{
	step *s = user;
	GError *err = NULL;
	gboolean ok = g_subprocess_wait_check_finish(G_SUBPROCESS(src), res, &err);
	g_object_unref(src);
	if (!ok && s->must_succeed) {
		char *log = g_build_filename(busy_game->dir, "log.txt", NULL);
		char *detail = g_strdup_printf("%s\n\nThe output is in %s", err ? err->message : "", log);
		alert(s->label, detail);
		g_free(detail);
		g_free(log);
		g_clear_error(&err);
		step_free(s);
		stop_steps();
		return;
	}
	g_clear_error(&err);
	step_free(s);
	run_next();
}

static void run_next(void)
{
	step *s = g_queue_pop_head(&steps);
	if (!s) {
		if (busy_game)
			busy_game->fresh = FALSE;
		busy_game = NULL;
		set_busy(NULL);
		refresh();
		return;
	}
	set_busy(s->label);
	if (s->kind == STEP_FN) {
		gboolean ok = s->fn(busy_game, s);
		step_free(s);
		if (ok)
			run_next();
		else
			stop_steps();
		return;
	}
	GError *err = NULL;
	GSubprocess *p = spawn(busy_game, s->argv, s->cwd, s->overrides, TRUE, &err);
	if (!p) {
		alert(s->label, err->message);
		g_error_free(err);
		step_free(s);
		stop_steps();
		return;
	}
	g_subprocess_wait_check_async(p, NULL, step_done, s);
}

static void start_steps(game *g)
{
	busy_game = g;
	if (views)
		gtk_stack_set_visible_child_name(GTK_STACK(views), "library");
	if ((!g->exe && !g->catalog) || (g->catalog && g->played == 0 && g->last == 0))
		g->fresh = TRUE;
	refresh();
	run_next();
}

static void queue_prefix_setup(game *g)
{
	char *prefix = prefix_of(g);
	if (!g_file_test(prefix, G_FILE_TEST_IS_DIR)) {
		queue_run("Setting up Wine for this game", TRUE, SETUP_OVERRIDES, NULL, "wineboot", "-i", NULL);
		queue_run("Setting up Wine for this game", FALSE, NULL, NULL, "wine", "reg", "add", "HKCU\\Software\\Wine\\Drivers", "/v", "Graphics", "/d", "wayland,x11", "/f", NULL);
		queue_run("Setting up Wine for this game", FALSE, NULL, NULL, "wine", "reg", "add", "HKCU\\Software\\Wine\\FileOpenAssociations", "/v", "Enable", "/d", "N", "/f", NULL);
		queue_run("Setting up Wine for this game", FALSE, NULL, NULL, "wine", "reg", "add", "HKCU\\Software\\Wine\\DllOverrides", "/v", "winemenubuilder.exe", "/d", "", "/f", NULL);
	}
	g_free(prefix);
}

static gboolean skip_dir(const char *rel)
{
	static const char *skip[] = { "windows", "programdata", "users", "program files/common files",
		"program files (x86)/common files", "program files/internet explorer", "program files (x86)/internet explorer",
		"program files/windows media player", "program files (x86)/windows media player", "program files/windows nt",
		"program files (x86)/windows nt", NULL };
	char *lower = g_utf8_strdown(rel, -1);
	gboolean hit = g_strv_contains(skip, lower);
	g_free(lower);
	return hit;
}

static gboolean skip_exe(const char *name)
{
	static const char *words[] = { "unins", "setup", "install", "update", "crash", "redist", "dxsetup", "vcredist", "patch", "report", NULL };
	char *lower = g_utf8_strdown(name, -1);
	gboolean hit = !g_str_has_suffix(lower, ".exe");
	for (int i = 0; !hit && words[i]; i++)
		hit = strstr(lower, words[i]) != NULL;
	g_free(lower);
	return hit;
}

static void scan(const char *root, const char *rel, GPtrArray *out, int depth)
{
	if (depth > 6)
		return;
	char *path = rel[0] ? g_build_filename(root, rel, NULL) : g_strdup(root);
	GDir *d = g_dir_open(path, 0, NULL);
	if (d) {
		const char *e;
		while ((e = g_dir_read_name(d))) {
			char *r = rel[0] ? g_build_filename(rel, e, NULL) : g_strdup(e);
			char *full = g_build_filename(root, r, NULL);
			if (g_file_test(full, G_FILE_TEST_IS_SYMLINK))
				;
			else if (g_file_test(full, G_FILE_TEST_IS_DIR)) {
				if (!skip_dir(r))
					scan(root, r, out, depth + 1);
			} else if (!skip_exe(e))
				g_ptr_array_add(out, g_strdup(r));
			g_free(full);
			g_free(r);
		}
		g_dir_close(d);
	}
	g_free(path);
}

static void set_exe(game *g, const char *exe)
{
	g_free(g->exe);
	g->exe = g_strdup(exe);
	g_clear_object(&g->icon);
	g->icon_tried = FALSE;
	g->cnc = wants_cnc(exe);
	g->sandbox = TRUE;
	save_game(g);
	refresh();
}

static void exe_picked(GObject *src, GAsyncResult *res, gpointer user)
{
	game *g = find_game(user);
	g_free(user);
	GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);
	if (!f)
		return;
	char *path = g_file_get_path(f);
	if (g && path)
		set_exe(g, path);
	g_free(path);
	g_object_unref(f);
}

static void pick_exe_file(game *g, const char *title)
{
	GtkFileDialog *d = gtk_file_dialog_new();
	gtk_file_dialog_set_title(d, title);
	GtkFileFilter *f = gtk_file_filter_new();
	gtk_file_filter_set_name(f, "Windows programs");
	gtk_file_filter_add_suffix(f, "exe");
	GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
	g_list_store_append(filters, f);
	gtk_file_dialog_set_filters(d, G_LIST_MODEL(filters));
	char *prefix = prefix_of(g);
	char *drive = g_build_filename(prefix, "drive_c", NULL);
	if (g_file_test(drive, G_FILE_TEST_IS_DIR)) {
		GFile *folder = g_file_new_for_path(drive);
		gtk_file_dialog_set_initial_folder(d, folder);
		g_object_unref(folder);
	}
	g_free(drive);
	g_free(prefix);
	gtk_file_dialog_open(d, GTK_WINDOW(win), NULL, exe_picked, g_strdup(g->id));
	g_object_unref(filters);
	g_object_unref(f);
	g_object_unref(d);
}

static void choose_clicked(GtkButton *b, gpointer user)
{
	GtkWidget *w = gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_WINDOW);
	GtkDropDown *dd = g_object_get_data(G_OBJECT(w), "dropdown");
	GPtrArray *found = g_object_get_data(G_OBJECT(w), "found");
	game *g = find_game(user);
	guint i = gtk_drop_down_get_selected(dd);
	if (g && i < found->len) {
		char *prefix = prefix_of(g);
		char *path = g_build_filename(prefix, "drive_c", g_ptr_array_index(found, i), NULL);
		set_exe(g, path);
		g_free(path);
		g_free(prefix);
	}
	gtk_window_destroy(GTK_WINDOW(w));
}

static void other_clicked(GtkButton *b, gpointer user)
{
	GtkWidget *w = gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_WINDOW);
	game *g = find_game(user);
	if (g)
		pick_exe_file(g, "Choose the program that starts the game");
	gtk_window_destroy(GTK_WINDOW(w));
}

static GtkWidget *dialog_window(const char *title)
{
	GtkWidget *w = gtk_window_new();
	gtk_window_set_title(GTK_WINDOW(w), title);
	gtk_window_set_transient_for(GTK_WINDOW(w), GTK_WINDOW(win));
	gtk_window_set_modal(GTK_WINDOW(w), TRUE);
	gtk_window_set_default_size(GTK_WINDOW(w), 460, -1);
	return w;
}

static GtkWidget *dialog_box(GtkWidget *w)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	gtk_widget_set_margin_start(box, 16);
	gtk_widget_set_margin_end(box, 16);
	gtk_widget_set_margin_top(box, 16);
	gtk_widget_set_margin_bottom(box, 16);
	gtk_window_set_child(GTK_WINDOW(w), box);
	return box;
}

static GtkWidget *button_row(GtkWidget *box)
{
	GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_widget_set_halign(row, GTK_ALIGN_END);
	gtk_widget_set_margin_top(row, 6);
	gtk_box_append(GTK_BOX(box), row);
	return row;
}

static GtkWidget *left_label(const char *text)
{
	GtkWidget *l = gtk_label_new(text);
	gtk_label_set_xalign(GTK_LABEL(l), 0);
	gtk_label_set_wrap(GTK_LABEL(l), TRUE);
	return l;
}

typedef struct {
	const char *drive, *name;
} score_ctx;

static char *alnum_lower(const char *s)
{
	GString *o = g_string_new(NULL);
	for (const char *p = s; *p; p++)
		if (g_ascii_isalnum(*p))
			g_string_append_c(o, g_ascii_tolower(*p));
	return g_string_free(o, FALSE);
}

static int exe_score(const char *drive, const char *rel, const char *name)
{
	static const char *weak[] = { "config", "editor", "server", "tool", "help", "readme", "register", "dedicated", NULL };
	char *base = g_path_get_basename(rel);
	char *dot = strrchr(base, '.');
	if (dot)
		*dot = 0;
	char *stem = alnum_lower(base), *nm = alnum_lower(name);
	int score = 0;
	if (strlen(stem) >= 3 && strlen(nm) >= 3 && (strstr(nm, stem) || strstr(stem, nm)))
		score += 1000;
	for (int i = 0; weak[i]; i++)
		if (strstr(stem, weak[i]))
			score -= 300;
	char *path = g_build_filename(drive, rel, NULL);
	GStatBuf st;
	if (g_stat(path, &st) == 0)
		score += (int)MIN(st.st_size / (1024 * 1024), 200);
	g_free(path);
	g_free(nm);
	g_free(stem);
	g_free(base);
	return score;
}

static gint by_score(gconstpointer a, gconstpointer b, gpointer data)
{
	const score_ctx *c = data;
	int x = exe_score(c->drive, *(const char *const *)a, c->name), y = exe_score(c->drive, *(const char *const *)b, c->name);
	return x != y ? y - x : g_strcmp0(*(const char *const *)a, *(const char *const *)b);
}

static gboolean choose_exe(game *g, step *s)
{
	(void)s;
	char *prefix = prefix_of(g);
	char *drive = g_build_filename(prefix, "drive_c", NULL);
	GPtrArray *found = g_ptr_array_new_with_free_func(g_free);
	scan(drive, "", found, 0);
	g_ptr_array_sort_with_data(found, by_score, &(score_ctx){ drive, g->name });
	gboolean clear = found->len > 1 && exe_score(drive, g_ptr_array_index(found, 0), g->name) >= 1000 &&
		exe_score(drive, g_ptr_array_index(found, 1), g->name) < 1000;
	if (found->len == 1 || clear) {
		char *path = g_build_filename(drive, g_ptr_array_index(found, 0), NULL);
		set_exe(g, path);
		g_free(path);
		g_ptr_array_free(found, TRUE);
	} else if (found->len == 0) {
		g_ptr_array_free(found, TRUE);
		pick_exe_file(g, "Choose the program that starts the game");
	} else {
		GtkWidget *w = dialog_window("Which program starts the game?");
		GtkWidget *box = dialog_box(w);
		gtk_box_append(GTK_BOX(box), left_label("The installer finished. Choose the program that starts the game:"));
		GtkStringList *list = gtk_string_list_new(NULL);
		for (guint i = 0; i < found->len; i++)
			gtk_string_list_append(list, g_ptr_array_index(found, i));
		GtkWidget *dd = gtk_drop_down_new(G_LIST_MODEL(list), NULL);
		gtk_box_append(GTK_BOX(box), dd);
		GtkWidget *row = button_row(box);
		GtkWidget *other = gtk_button_new_with_label("Other…");
		GtkWidget *ok = gtk_button_new_with_label("Choose");
		gtk_widget_add_css_class(ok, "suggested-action");
		gtk_box_append(GTK_BOX(row), other);
		gtk_box_append(GTK_BOX(row), ok);
		g_object_set_data(G_OBJECT(w), "dropdown", dd);
		g_object_set_data_full(G_OBJECT(w), "found", found, (GDestroyNotify)g_ptr_array_unref);
		g_signal_connect_data(ok, "clicked", G_CALLBACK(choose_clicked), g_strdup(g->id), free_id, 0);
		g_signal_connect_data(other, "clicked", G_CALLBACK(other_clicked), g_strdup(g->id), free_id, 0);
		gtk_window_present(GTK_WINDOW(w));
	}
	g_free(drive);
	g_free(prefix);
	return TRUE;
}

static gboolean bnet_config(game *g, step *s)
{
	(void)s;
	char *prefix = prefix_of(g);
	char *dir = g_build_filename(prefix, "drive_c", "users", g_get_user_name(), "AppData", "Roaming", "Battle.net", NULL);
	char *path = g_build_filename(dir, "Battle.net.config", NULL);
	g_mkdir_with_parents(dir, 0755);
	if (!g_file_test(path, G_FILE_TEST_EXISTS))
		g_file_set_contents(path, "{\n  \"Client\": {\n    \"GameLaunchWindowBehavior\": \"2\",\n"
			"    \"HardwareAcceleration\": \"false\",\n    \"Sound\": {\n      \"Enabled\": \"false\"\n    },\n"
			"    \"Streaming\": {\n      \"StreamingEnabled\": \"false\"\n    }\n  }\n}\n", -1, NULL);
	g_free(path);
	g_free(dir);
	g_free(prefix);
	return TRUE;
}

static gboolean bnet_done(game *g, step *s)
{
	(void)s;
	char *prefix = prefix_of(g);
	char *exe = g_build_filename(prefix, BNET_EXE, NULL);
	gboolean ok = g_file_test(exe, G_FILE_TEST_EXISTS);
	if (ok) {
		g_free(g->args);
		g->args = g_strdup("--in-process-gpu");
		set_exe(g, exe);
	} else {
		alert("The Battle.net installer did not finish", "Try again with Install Battle.net.");
	}
	g_free(exe);
	g_free(prefix);
	return ok;
}

typedef struct {
	char *plat, *title, *desc, *file, *url, *sha, *run;
} offer;

static const char *platform_order[] = { "dos", "scummvm", "nes", "genesis", "gba", "c64", "chip8", "linux", "windows", "win64", "win32", "win16", NULL };

static const char *platform_label(const char *plat)
{
	static const char *names[][2] = { { "windows", "Windows" }, { "win64", "Windows" }, { "win32", "Windows" }, { "win16", "Windows" }, { "dos", "DOS" },
		{ "scummvm", "ScummVM" }, { "nes", "NES" }, { "genesis", "Genesis" }, { "gba", "Game Boy" }, { "c64", "C64" },
		{ "chip8", "CHIP-8" }, { "linux", "Linux" }, { "snes", "SNES" }, { "tic80", "TIC-80" }, { "sms", "Master System" },
		{ "zx", "ZX Spectrum" } };
	for (guint i = 0; plat && i < G_N_ELEMENTS(names); i++)
		if (strcmp(plat, names[i][0]) == 0)
			return names[i][1];
	return plat ? plat : "";
}

static gboolean have(const char *program)
{
	char *p = g_find_program_in_path(program);
	gboolean ok = p != NULL;
	g_free(p);
	return ok;
}

typedef struct {
	int type;
	const void *next;
	unsigned flags;
	const void *app;
	unsigned layers;
	const char *const *layer_names;
	unsigned extensions;
	const char *const *extension_names;
} vk_instance_info;

static int vulkan_gpus(void)
{
	void *lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
	if (!lib)
		return 0;
	int (*create)(const vk_instance_info *, const void *, void **) = (int (*)(const vk_instance_info *, const void *, void **))dlsym(lib, "vkCreateInstance");
	int (*enumerate)(void *, unsigned *, void **) = (int (*)(void *, unsigned *, void **))dlsym(lib, "vkEnumeratePhysicalDevices");
	void (*properties)(void *, void *) = (void (*)(void *, void *))dlsym(lib, "vkGetPhysicalDeviceProperties");
	void (*destroy)(void *, const void *) = (void (*)(void *, const void *))dlsym(lib, "vkDestroyInstance");
	if (!create || !enumerate || !properties || !destroy)
		return 0;
	vk_instance_info info = { .type = 1 };
	void *instance = NULL;
	if (create(&info, NULL, &instance) || !instance)
		return 0;
	void *devices[16];
	unsigned n = G_N_ELEMENTS(devices);
	int gpus = 0;
	if (enumerate(instance, &n, devices) >= 0) {
		for (unsigned i = 0; i < n; i++) {
			alignas(16) unsigned char props[4096] = { 0 };
			unsigned type;
			properties(devices[i], props);
			memcpy(&type, props + 16, sizeof type);
			if (type >= 1 && type <= 3)
				gpus++;
		}
	}
	destroy(instance, NULL);
	return gpus;
}

static gboolean have_vulkan(void)
{
	static int cached = -1;
	if (cached >= 0)
		return cached;
	cached = 0;
	pid_t pid = fork();
	if (pid == 0) {
		setenv("VK_LOADER_DRIVERS_DISABLE", "*lvp*", 1);
		_exit(vulkan_gpus() > 0 ? 0 : 1);
	}
	int status;
	if (pid > 0 && waitpid(pid, &status, 0) == pid)
		cached = WIFEXITED(status) && WEXITSTATUS(status) == 0;
	return cached;
}

static int wine_state = -1;

static gboolean have_wine(void)
{
	if (wine_state < 0)
		wine_state = g_file_test("/usr/bin/wine", G_FILE_TEST_IS_EXECUTABLE);
	return wine_state;
}

static gboolean offer_fits(const offer *o)
{
	const char *p = o->plat;
	if (strcmp(p, "windows") == 0)
		return have_wine();
	if (strcmp(p, "win64") == 0)
		return have_wine() && is_x86_64();
	if (strcmp(p, "win32") == 0)
		return have_wine() && !is_x86_64();
	if (strcmp(p, "win16") == 0) {
#if defined(__x86_64__) || defined(__i386__)
		return have_wine();
#else
		return FALSE;
#endif
	}
	if (strcmp(p, "dos") == 0)
		return have("tinyhat-dosbox") || have("dosbox-x");
	if (strcmp(p, "scummvm") == 0)
		return have("scummvm");
	if (strcmp(p, "chip8") == 0)
		return have("octo-run");
	if (strcmp(p, "linux") == 0)
		return have("tipi");
	return have("tinyhat-emulate");
}

static gboolean is_windows_plat(const char *p)
{
	return strcmp(p, "windows") == 0 || strcmp(p, "win64") == 0 || strcmp(p, "win32") == 0 || strcmp(p, "win16") == 0;
}

static void offer_free(offer *o)
{
	g_free(o->plat);
	g_free(o->title);
	g_free(o->desc);
	g_free(o->file);
	g_free(o->url);
	g_free(o->sha);
	g_free(o->run);
	g_free(o);
}

static GPtrArray *load_offers(void)
{
	GPtrArray *out = g_ptr_array_new_with_free_func((GDestroyNotify)offer_free);
	const char *path = g_getenv("TINYHAT_GAMES_CATALOG");
	char *text = NULL;
	if (!g_file_get_contents(path ? path : "/usr/share/tinyhat/games.tsv", &text, NULL, NULL))
		return out;
	char **lines = g_strsplit(text, "\n", -1);
	for (int i = 0; lines[i]; i++) {
		char **f = g_strsplit(lines[i], "\t", -1);
		if (g_strv_length(f) >= 7) {
			offer *o = g_new0(offer, 1);
			o->plat = g_strdup(f[0]);
			o->title = g_strdup(f[1]);
			o->desc = g_strdup(f[2]);
			o->file = g_strdup(f[3]);
			o->url = g_strdup(f[4]);
			o->sha = g_strdup(f[5]);
			o->run = g_strdup(f[6]);
			g_ptr_array_add(out, o);
		}
		g_strfreev(f);
	}
	g_strfreev(lines);
	g_free(text);
	return out;
}

static GPtrArray *offers;

typedef struct {
	const char *plat, *romdir, *exts;
} rom_platform;

static const rom_platform rom_platforms[] = {
	{ "snes", "SNES", " sfc smc fig swc " },
	{ "gba", "gba", " gba " },
	{ "genesis", "genesis", " md gen smd bin " },
	{ "c64", "c64", " d64 d71 d81 g64 prg t64 tap crt p00 " },
	{ "dos", "DOS", NULL },
	{ "tic80", "tic80", " tic tic80 " },
	{ "nes", "NES", " nes fds unf unif " },
	{ "sms", "sms", " sms gg " },
	{ "chip8", "chip8", " ch8 c8 sc8 xo8 " },
	{ "zx", "zx", " tap tzx z80 sna szx dsk trd scl " },
	{ "win32", "win32", NULL },
	{ "win64", "win64", NULL },
	{ "win16", "win16", NULL },
};

static const rom_platform *rom_platform_of(const char *plat)
{
	for (guint i = 0; plat && i < G_N_ELEMENTS(rom_platforms); i++)
		if (strcmp(plat, rom_platforms[i].plat) == 0)
			return &rom_platforms[i];
	return NULL;
}

static char *rom_dir_of(const rom_platform *p)
{
	return g_build_filename(g_get_home_dir(), "roms", p->romdir, NULL);
}

static gboolean has_ext(const char *name, const char *exts)
{
	const char *dot = strrchr(name, '.');
	if (!exts || !dot || !dot[1] || strlen(dot) > 8)
		return FALSE;
	char *lower = g_ascii_strdown(dot + 1, -1);
	char *word = g_strdup_printf(" %s ", lower);
	gboolean found = strstr(exts, word) != NULL;
	g_free(word);
	g_free(lower);
	return found;
}

static char *rom_box(const rom_platform *p, const char *path)
{
	char *dir = rom_dir_of(p);
	char *box = NULL;
	if (inside(path, dir) && strlen(path) > strlen(dir) + 1) {
		const char *rel = path + strlen(dir) + 1;
		const char *slash = strchr(rel, '/');
		box = slash ? g_strndup(path, (gsize)(slash - path)) : g_strdup(path);
	}
	g_free(dir);
	return box;
}

static char *rom_title(const rom_platform *p, const char *path)
{
	char *box = rom_box(p, path);
	char *base = g_path_get_basename(box && g_file_test(box, G_FILE_TEST_IS_DIR) ? box : path);
	g_free(box);
	char *dot = strrchr(base, '.');
	if (dot && dot != base && !g_file_test(path, G_FILE_TEST_IS_DIR))
		*dot = '\0';
	GString *s = g_string_new(NULL);
	int depth = 0;
	for (const char *c = base; *c; c++) {
		if (*c == '(' || *c == '[')
			depth++;
		else if ((*c == ')' || *c == ']') && depth)
			depth--;
		else if (!depth)
			g_string_append_c(s, *c == '_' || *c == '.' ? ' ' : *c);
	}
	g_free(base);
	char *t = g_strstrip(g_string_free(s, FALSE));
	gboolean shout = TRUE;
	for (const char *c = t; *c; c++)
		if (g_ascii_islower(*c))
			shout = FALSE;
	if (shout && strlen(t) > 3)
		for (char *c = t + 1; *c; c++)
			if (g_ascii_isalpha(c[-1]))
				*c = g_ascii_tolower(*c);
	if (!*t) {
		g_free(t);
		t = g_path_get_basename(path);
	}
	return t;
}

static void catalog_paths(GHashTable *known)
{
	GPtrArray *all = load_offers();
	for (guint i = 0; i < all->len; i++) {
		offer *o = g_ptr_array_index(all, i);
		const rom_platform *p = rom_platform_of(o->plat);
		if (!p)
			continue;
		char *dir = rom_dir_of(p);
		if (strcmp(p->plat, "dos") == 0) {
			GString *b = g_string_new(NULL);
			for (const char *c = o->title; *c && b->len < 8; c++)
				if (g_ascii_isalnum(*c))
					g_string_append_c(b, g_ascii_toupper(*c));
			g_hash_table_add(known, g_build_filename(dir, b->str, NULL));
			g_string_free(b, TRUE);
		} else {
			g_hash_table_add(known, g_build_filename(dir, o->run, NULL));
		}
		g_free(dir);
	}
	g_ptr_array_free(all, TRUE);
}

static void add_found(GPtrArray *found, const char *plat, const char *path, const char *name)
{
	g_ptr_array_add(found, g_strdup(plat));
	g_ptr_array_add(found, g_strdup(path));
	g_ptr_array_add(found, g_strdup(name));
}

static char *title_case(const char *s)
{
	char *t = g_strstrip(g_strdup(s));
	for (char *c = t; *c; c++)
		if (c == t || c[-1] == ' ')
			*c = g_ascii_toupper(*c);
	return t;
}

static void found_in_index(GPtrArray *found)
{
	char *path = g_build_filename(g_get_user_cache_dir(), "tinyhat-play", "index", NULL);
	char *text = NULL;
	if (g_file_get_contents(path, &text, NULL, NULL)) {
		char **lines = g_strsplit(text, "\n", -1);
		for (char **l = lines; *l; l++) {
			char *tab = strchr(*l, '\t'), *slash = strchr(*l, '/');
			if (!tab || !slash || slash > tab)
				continue;
			char *plat = g_strndup(*l, (gsize)(slash - *l));
			if (rom_platform_of(plat) && g_file_test(tab + 1, G_FILE_TEST_IS_REGULAR)) {
				*tab = '\0';
				char *name = rom_platform_of(plat)->exts ? NULL : title_case(slash + 1);
				add_found(found, plat, tab + 1, name && *name ? name : NULL);
				g_free(name);
			}
			g_free(plat);
		}
		g_strfreev(lines);
	}
	g_free(text);
	g_free(path);
}

static void found_in_roms(GPtrArray *found)
{
	for (guint i = 0; i < G_N_ELEMENTS(rom_platforms); i++) {
		const rom_platform *p = &rom_platforms[i];
		if (!p->exts)
			continue;
		char *dir = rom_dir_of(p);
		GDir *d = g_dir_open(dir, 0, NULL);
		const char *n;
		while (d && (n = g_dir_read_name(d))) {
			char *f = g_build_filename(dir, n, NULL);
			if (n[0] != '.' && has_ext(n, p->exts) && g_file_test(f, G_FILE_TEST_IS_REGULAR))
				add_found(found, p->plat, f, NULL);
			g_free(f);
		}
		if (d)
			g_dir_close(d);
		g_free(dir);
	}
}

static void import_roms(GPtrArray *all)
{
	GHashTable *known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (guint i = 0; i < all->len; i++) {
		game *g = g_ptr_array_index(all, i);
		const rom_platform *p = rom_platform_of(g->platform);
		if (g->exe && *g->exe) {
			g_hash_table_add(known, g_strdup(g->exe));
			char *box = p && g->rom ? rom_box(p, g->exe) : NULL;
			if (box && g_file_test(box, G_FILE_TEST_IS_DIR))
				g_hash_table_add(known, box);
			else
				g_free(box);
		}
	}
	catalog_paths(known);
	GPtrArray *found = g_ptr_array_new_with_free_func(g_free);
	found_in_index(found);
	found_in_roms(found);
	for (guint i = 0; i + 2 < found->len; i += 3) {
		const char *plat = g_ptr_array_index(found, i), *path = g_ptr_array_index(found, i + 1), *name = g_ptr_array_index(found, i + 2);
		const rom_platform *p = rom_platform_of(plat);
		char *box = rom_box(p, path);
		gboolean skip = g_hash_table_contains(known, path) || (box && g_hash_table_contains(known, box));
		if (!skip && box && g_file_test(box, G_FILE_TEST_IS_DIR))
			g_hash_table_add(known, g_strdup(box));
		g_free(box);
		if (skip)
			continue;
		g_hash_table_add(known, g_strdup(path));
		char *title = name ? g_strdup(name) : rom_title(p, path);
		game *g = new_game(title);
		g_free(title);
		if (!g)
			continue;
		g->exe = g_strdup(path);
		g->platform = g_strdup(plat);
		g->rom = !g_str_has_prefix(plat, "win");
		if (save_game(g))
			g_ptr_array_add(all, g);
		else
			game_free(g);
	}
	g_ptr_array_free(found, TRUE);
	g_hash_table_unref(known);
}

static void load_games(void)
{
	if (games)
		g_ptr_array_free(games, TRUE);
	if (gone_games)
		g_ptr_array_free(gone_games, TRUE);
	games = g_ptr_array_new_with_free_func((GDestroyNotify)game_free);
	gone_games = g_ptr_array_new_with_free_func((GDestroyNotify)game_free);
	GPtrArray *all = g_ptr_array_new();
	char *dir = data_dir();
	GDir *d = g_dir_open(dir, 0, NULL);
	if (d) {
		const char *e;
		while ((e = g_dir_read_name(d))) {
			game *g = load_game(dir, e);
			if (g)
				g_ptr_array_add(all, g);
		}
		g_dir_close(d);
	}
	g_free(dir);
	import_roms(all);
	GHashTable *gone_catalog = missing_catalog_games(all);
	for (guint i = 0; i < all->len; i++) {
		game *g = g_ptr_array_index(all, i);
		gboolean gone = files_gone(g, gone_catalog);
		if (gone && g->rom && g->dir && strlen(g->dir) > 1) {
			char *argv[] = { "rm", "-rf", "--", g->dir, NULL };
			GSubprocess *p = g_subprocess_newv((const char *const *)argv, G_SUBPROCESS_FLAGS_NONE, NULL);
			if (p) {
				g_subprocess_wait(p, NULL, NULL);
				g_object_unref(p);
			}
			game_free(g);
			continue;
		}
		g_ptr_array_add(gone ? gone_games : games, g);
	}
	g_hash_table_unref(gone_catalog);
	g_ptr_array_free(all, TRUE);
	g_ptr_array_sort(games, by_name);
}


static gboolean set_exe_step(game *g, step *s)
{
	if (!g_file_test(s->data, G_FILE_TEST_IS_REGULAR)) {
		alert("The game was not where it should be after unpacking", s->data);
		return FALSE;
	}
	set_exe(g, s->data);
	return TRUE;
}

static gboolean find_exe_step(game *g, step *s)
{
	char *prefix = prefix_of(g);
	char *drive = g_build_filename(prefix, "drive_c", NULL);
	GPtrArray *found = g_ptr_array_new_with_free_func(g_free);
	scan(drive, "", found, 0);
	char *hit = NULL;
	for (guint i = 0; i < found->len && !hit; i++) {
		char *base = g_path_get_basename(g_ptr_array_index(found, i));
		if (g_ascii_strcasecmp(base, s->data) == 0)
			hit = g_build_filename(drive, g_ptr_array_index(found, i), NULL);
		g_free(base);
	}
	g_ptr_array_free(found, TRUE);
	g_free(drive);
	g_free(prefix);
	if (!hit)
		return choose_exe(g, s);
	set_exe(g, hit);
	g_free(hit);
	return TRUE;
}

static gboolean remove_download(game *g, step *s)
{
	(void)g;
	char *sum = g_strconcat(s->data, ".sha256", NULL);
	g_unlink(s->data);
	g_unlink(sum);
	g_free(sum);
	return TRUE;
}

static gboolean has_game(const char *name)
{
	for (guint i = 0; games && i < games->len; i++)
		if (g_ascii_strcasecmp(((game *)g_ptr_array_index(games, i))->name, name) == 0)
			return TRUE;
	return FALSE;
}

static void install_windows_offer(game *g, const offer *o)
{
	char *cache = g_build_filename(g_get_user_cache_dir(), "tinyhat-games", "downloads", NULL);
	char *file = g_build_filename(cache, o->file, NULL);
	char *sum = g_strconcat(file, ".sha256", NULL);
	char *line = g_strdup_printf("%s  %s\n", o->sha, file);
	char *lower = g_ascii_strdown(o->file, -1);
	g_mkdir_with_parents(cache, 0755);
	g_file_set_contents(sum, line, -1, NULL);
	char *label = g_strdup_printf("Downloading %s", o->title);
	queue_run(label, TRUE, NULL, NULL, "curl", "-fL", "--retry", "2", "--max-time", "1800", "-o", file, o->url, NULL);
	queue_run("Checking that the download is the expected file", TRUE, NULL, NULL, "sha256sum", "-c", "--status", sum, NULL);
	queue_prefix_setup(g);
	if (g_str_has_suffix(lower, ".zip")) {
		char *dest = g_build_filename(g->dir, "game", NULL);
		char *exe = g_build_filename(dest, o->run, NULL);
		g_mkdir_with_parents(dest, 0755);
		queue_run("Unpacking", TRUE, NULL, NULL, "bsdtar", "-xf", file, "-C", dest, NULL);
		queue_fn("Finishing", set_exe_step, exe);
		g_free(exe);
		g_free(dest);
	} else {
		if (g_str_has_suffix(lower, ".msi"))
			queue_run("Running the installer", FALSE, SETUP_OVERRIDES, cache, "wine", "msiexec", "/i", file, "/qn", NULL);
		else
			queue_run("Running the installer", FALSE, SETUP_OVERRIDES, cache, "wine", file, "/S", NULL);
		char *base = g_path_get_basename(o->run);
		queue_fn("Looking for the game", find_exe_step, base);
		g_free(base);
	}
	queue_fn("Cleaning up", remove_download, file);
	g_free(label);
	g_free(lower);
	g_free(line);
	g_free(sum);
	g_free(file);
	g_free(cache);
}

static gboolean offer_exclusive(const offer *o)
{
	return is_windows_plat(o->plat) || strcmp(o->plat, "linux") == 0;
}

static void discard_game(game *g)
{
	if (g->dir && strlen(g->dir) > 1) {
		char *argv[] = { "rm", "-rf", "--", g->dir, NULL };
		GSubprocess *p = g_subprocess_newv((const char *const *)argv, G_SUBPROCESS_FLAGS_NONE, NULL);
		if (p) {
			g_subprocess_wait(p, NULL, NULL);
			g_object_unref(p);
		}
	}
	g_ptr_array_remove(games, g);
}

static void download_done(GObject *src, GAsyncResult *res, gpointer user)
{
	GError *err = NULL;
	gboolean ok = g_subprocess_wait_check_finish(G_SUBPROCESS(src), res, &err);
	g_object_unref(src);
	game *g = find_game(user);
	downloads--;
	show_busy();
	if (g) {
		g->downloading = FALSE;
		if (ok) {
			g->fresh = FALSE;
		} else {
			g_autofree char *detail = g_strdup_printf("%s could not be downloaded.\n\n%s", g->name, err ? err->message : "");
			alert("Download failed", detail);
			if (g->fresh)
				discard_game(g);
		}
	}
	g_clear_error(&err);
	g_free(user);
	refresh();
}

static void download_offer(game *g, const offer *o)
{
	char *argv[] = { "tinyhat-getgame", "--install", o->title, NULL };
	GError *err = NULL;
	GSubprocess *p = spawn(g, argv, NULL, NULL, TRUE, &err);
	if (!p) {
		alert("Could not download the game", err->message);
		g_error_free(err);
		discard_game(g);
		refresh();
		return;
	}
	g->downloading = TRUE;
	g->fresh = g->played == 0 && g->last == 0;
	downloads++;
	show_busy();
	if (views)
		gtk_stack_set_visible_child_name(GTK_STACK(views), "library");
	g_subprocess_wait_check_async(p, NULL, download_done, g_strdup(g->id));
	refresh();
}

static void install_offer(const offer *o)
{
	if (busy_game && offer_exclusive(o)) {
		alert("Please wait", "Another installation is running.");
		return;
	}
	if (has_game(o->title)) {
		alert("This game is already in your Game Library", o->title);
		return;
	}
	char *what = g_strdup_printf("download %s", o->title);
	gboolean ok = need_online(what);
	g_free(what);
	if (!ok)
		return;
	game *g = take_gone_game(o->title);
	if (g) {
		g_clear_pointer(&g->exe, g_free);
		g_clear_pointer(&g->catalog, g_free);
		g_clear_pointer(&g->platform, g_free);
	} else {
		g = new_game(o->title);
	}
	if (!g)
		return;
	if (is_windows_plat(o->plat)) {
		install_windows_offer(g, o);
	} else {
		g->catalog = g_strdup(o->title);
		g->platform = g_strdup(o->plat);
		if (strcmp(o->plat, "linux") != 0) {
			save_game(g);
			g_ptr_array_insert(games, 0, g);
			download_offer(g, o);
			return;
		}
		char *label = g_strdup_printf("Installing %s", o->title);
		queue_run(label, TRUE, NULL, NULL, "foot", "-T", label, "tinyhat-getgame", "--install", o->title, NULL);
		g_free(label);
	}
	save_game(g);
	g_ptr_array_insert(games, 0, g);
	start_steps(g);
}

static void offer_clicked(GtkButton *b, gpointer user)
{
	(void)b;
	guint i = GPOINTER_TO_UINT(user);
	if (offers && i < offers->len)
		install_offer(g_ptr_array_index(offers, i));
}

static GtkWidget *big_button(const char *icon, const char *title, const char *detail, const char *action);

static void explore_heading(const char *text)
{
	GtkWidget *h = left_label(text);
	gtk_widget_add_css_class(h, "heading");
	gtk_widget_set_margin_top(h, 10);
	gtk_box_append(GTK_BOX(explore_box), h);
}

static void fill_explore(void)
{
	if (!explore_box)
		return;
	GtkWidget *c;
	while ((c = gtk_widget_get_first_child(explore_box)))
		gtk_box_remove(GTK_BOX(explore_box), c);
	if (!offers)
		offers = load_offers();
	GtkWidget *intro = left_label("Classics, homebrew and open source games, picked for Tiny Hat. Each one is downloaded from "
		"its official site, checked against the exact file we tested, and set up with the right emulator or Wine sandbox.");
	gtk_widget_add_css_class(intro, "dim-label");
	gtk_box_append(GTK_BOX(explore_box), intro);
	const char *shown = NULL;
	for (int pi = 0; platform_order[pi]; pi++) {
		GtkWidget *list = NULL;
		for (guint i = 0; i < offers->len; i++) {
			const offer *o = g_ptr_array_index(offers, i);
			if (strcmp(o->plat, platform_order[pi]) != 0 || !offer_fits(o))
				continue;
			if (!list) {
				const char *label = platform_label(o->plat);
				if (!shown || strcmp(shown, label) != 0) {
					explore_heading(label);
					shown = label;
				}
				list = gtk_list_box_new();
				gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
				gtk_widget_add_css_class(list, "boxed-list");
				gtk_box_append(GTK_BOX(explore_box), list);
			}
			GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
			gtk_widget_set_margin_start(row, 12);
			gtk_widget_set_margin_end(row, 12);
			gtk_widget_set_margin_top(row, 8);
			gtk_widget_set_margin_bottom(row, 8);
			GtkWidget *text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
			gtk_widget_set_hexpand(text, TRUE);
			GtkWidget *title = left_label(o->title);
			gtk_widget_add_css_class(title, "heading");
			GtkWidget *about = left_label(o->desc);
			gtk_widget_add_css_class(about, "dim-label");
			gtk_box_append(GTK_BOX(text), title);
			gtk_box_append(GTK_BOX(text), about);
			gtk_box_append(GTK_BOX(row), text);
			gboolean in = has_game(o->title);
			GtkWidget *b = gtk_button_new_with_label(in ? "In your games" : "Install");
			gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
			gtk_widget_set_sensitive(b, !in && !(busy_game && offer_exclusive(o)));
			if (!in)
				gtk_widget_add_css_class(b, "suggested-action");
			g_signal_connect(b, "clicked", G_CALLBACK(offer_clicked), GUINT_TO_POINTER(i));
			gtk_box_append(GTK_BOX(row), b);
			gtk_list_box_append(GTK_LIST_BOX(list), row);
		}
	}
	if (have_wine()) {
		explore_heading("Your own Windows games");
		gtk_box_append(GTK_BOX(explore_box), big_button("media-optical-symbolic", "Install a game",
			"Run its setup program, from a CD, a folder or a download. You can also drop it on this window.", "app.install"));
		gtk_box_append(GTK_BOX(explore_box), big_button("folder-open-symbolic", "Add a game that is already installed",
			"Choose the program that starts it", "app.add"));
		if (is_x86_64())
			gtk_box_append(GTK_BOX(explore_box), big_button("web-browser-symbolic", "Install Battle.net",
				"Blizzard's launcher, downloaded from battle.net", "app.battlenet"));
	}
	if (have("tinyhat-wine")) {
		explore_heading("Wine");
		if (have_wine())
			gtk_box_append(GTK_BOX(explore_box), big_button("user-trash-symbolic", "Remove Wine",
				"Frees disk space. Your games and their Wine folders are kept.", "app.wine"));
		else
			gtk_box_append(GTK_BOX(explore_box), big_button("system-software-install-symbolic", "Install Wine",
				"Play Windows games and write Win32 and Win64 programs in C. Adds Wine, winetricks and two example programs.",
				"app.wine"));
	}
}

static GtkWidget *add_button;

static void fill_add_menu(void)
{
	GMenu *m = g_menu_new();
	if (have_wine()) {
		g_menu_append(m, "Install from a setup program…", "app.install");
		g_menu_append(m, "Add an installed game…", "app.add");
	}
	if (have_wine() && is_x86_64())
		g_menu_append(m, "Install Battle.net", "app.battlenet");
	gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(add_button), G_MENU_MODEL(m));
	g_object_unref(m);
	gtk_widget_set_visible(add_button, have_wine());
}

static void hide_wine_setup(gboolean hide)
{
	char *dir = g_build_filename(g_get_user_data_dir(), "applications", NULL);
	char *path = g_build_filename(dir, "tinyhat-wine.desktop", NULL);
	if (hide) {
		g_mkdir_with_parents(dir, 0755);
		g_file_set_contents(path, "[Desktop Entry]\nType=Application\nName=Set up Wine\nExec=tinyhat-wine\nNoDisplay=true\n", -1, NULL);
	} else {
		g_unlink(path);
	}
	g_free(path);
	g_free(dir);
}

static void wine_installer_done(GPid pid, gint status, gpointer data)
{
	gboolean installing = GPOINTER_TO_INT(data);
	g_spawn_close_pid(pid);
	wine_state = -1;
	if (add_button)
		fill_add_menu();
	fill_explore();
	if (installing && have_wine())
		hide_wine_setup(TRUE);
	else if (!installing && !have_wine())
		hide_wine_setup(FALSE);
	else if (installing)
		alert("Wine was not installed", "Try again when you are online, or run tinyhat-wine in a terminal to see what went wrong.");
}

static void install_wine(void)
{
	gboolean installing = !have_wine();
	char *argv[] = { "tinyhat-wine", installing ? NULL : "--remove", NULL };
	GPid pid;
	GError *err = NULL;
	if (busy_game) {
		alert("Please wait", "A game is being installed.");
		return;
	}
	if (installing && !need_online("install Wine"))
		return;
	if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid, &err)) {
		alert("Could not start the Wine installer", err->message);
		g_error_free(err);
		return;
	}
	g_child_watch_add(pid, wine_installer_done, GINT_TO_POINTER(installing));
}

static void show_explore(void)
{
	if (views)
		gtk_stack_set_visible_child_name(GTK_STACK(views), "explore");
}

static void install_battlenet(void)
{
	if (busy_game) {
		alert("Please wait", "Another installation is running.");
		return;
	}
	if (!need_online("install Battle.net"))
		return;
	game *g = new_game("Battle.net");
	if (!g)
		return;
	g->sandbox = FALSE;
	g->net = TRUE;
	save_game(g);
	g_ptr_array_insert(games, 0, g);
	char *cache = cache_dir();
	char *setup = g_build_filename(cache, "Battle.net-Setup.exe", NULL);
	g_mkdir_with_parents(cache, 0755);
	queue_prefix_setup(g);
	queue_run("Configuring Battle.net", FALSE, NULL, NULL, "wine", "reg", "add", "HKCU\\Software\\Wine\\DllOverrides", "/v", "locationapi", "/d", "", "/f", NULL);
	queue_run("Installing fonts and the Visual C++ runtime", FALSE, NULL, NULL, "winetricks", "-q", "corefonts", "tahoma", "vcrun2022", NULL);
	if (have("setup_dxvk") && have_vulkan())
		queue_run("Setting up DXVK, so Battle.net draws with Vulkan", FALSE, NULL, NULL, "setup_dxvk", "install", NULL);
	queue_fn("Configuring Battle.net", bnet_config, NULL);
	queue_run("Downloading Battle.net", TRUE, NULL, NULL, "curl", "-fL", "--max-time", "600", "-o", setup, BNET_URL, NULL);
	queue_run("Running the Battle.net installer: log in or close the login window when it appears", FALSE, SETUP_OVERRIDES, cache, "wine", setup, NULL);
	queue_run("Waiting for the Battle.net installer", FALSE, NULL, NULL, "wineserver", "-w", NULL);
	queue_fn("Finishing", bnet_done, NULL);
	g_free(setup);
	g_free(cache);
	start_steps(g);
}

typedef struct {
	char *name, *file;
	gboolean existing, extras;
} pending;

static void pending_free(pending *p)
{
	g_free(p->name);
	g_free(p->file);
	g_free(p);
}

static void do_install(pending *p)
{
	if (busy_game) {
		alert("Please wait", "Another installation is running.");
		pending_free(p);
		return;
	}
	if (p->extras && !need_online("install the core fonts and the Visual C++ 6 runtime")) {
		pending_free(p);
		return;
	}
	game *g = new_game(p->name);
	if (!g) {
		pending_free(p);
		return;
	}
	save_game(g);
	g_ptr_array_insert(games, 0, g);
	queue_prefix_setup(g);
	if (p->extras)
		queue_run("Installing the core fonts and the Visual C++ 6 runtime", FALSE, NULL, NULL, "winetricks", "-q", "corefonts", "vcrun6", NULL);
	if (p->existing) {
		g->exe = g_strdup(p->file);
		g->cnc = wants_cnc(p->file);
		g->sandbox = TRUE;
		save_game(g);
	} else {
		char *dir = g_path_get_dirname(p->file);
		char *lower = g_utf8_strdown(p->file, -1);
		if (g_str_has_suffix(lower, ".msi"))
			queue_run("Running the installer", FALSE, SETUP_OVERRIDES, dir, "wine", "msiexec", "/i", p->file, NULL);
		else
			queue_run("Running the installer", FALSE, SETUP_OVERRIDES, dir, "wine", p->file, NULL);
		queue_run("Waiting for the installer to finish", FALSE, NULL, NULL, "wineserver", "-w", NULL);
		queue_fn("Looking for the game", choose_exe, NULL);
		g_free(lower);
		g_free(dir);
	}
	pending_free(p);
	start_steps(g);
}

static void dos_answer(GObject *src, GAsyncResult *res, gpointer user)
{
	char *path = user;
	if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL) == 1) {
		char *found = g_find_program_in_path("tinyhat-dosbox");
		char *dir = g_path_get_dirname(path);
		char *argv[] = { found ? found : "dosbox-x", path, NULL };
		GError *err = NULL;
		if (!g_spawn_async(dir, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &err)) {
			alert("Could not start DOSBox-X", err->message);
			g_error_free(err);
		}
		g_free(dir);
		g_free(found);
	}
	g_free(path);
}

static gboolean fits_this_pc(const char *path)
{
	exe_facts e = exe_inspect(path);
	char *base = g_path_get_basename(path);
	gboolean ok = TRUE;
	if (e.kind == EXE_PE && e.machine == 0x8664 && !is_x86_64()) {
		char *t = g_strdup_printf("%s needs a 64-bit computer", base);
		alert(t, "This is a 64-bit Windows program, and this is the 32-bit edition of Tiny Hat. "
			"Look for a 32-bit version of the game, or use the 64-bit edition of Tiny Hat.");
		g_free(t);
		ok = FALSE;
	} else if (e.kind == EXE_PE && e.machine != 0x14c && e.machine != 0x8664) {
		char *t = g_strdup_printf("%s is not for this kind of computer", base);
		alert(t, "Wine runs Windows programs made for Intel and AMD processors, and this one is made for another kind (like ARM).");
		g_free(t);
		ok = FALSE;
	} else if (e.kind == EXE_DOS) {
		GtkAlertDialog *d = gtk_alert_dialog_new("%s is a DOS program", base);
		gtk_alert_dialog_set_detail(d, "DOS games run best in DOSBox-X, not in Wine.");
		const char *buttons[] = { "Cancel", "Open in DOSBox-X", NULL };
		gtk_alert_dialog_set_buttons(d, buttons);
		gtk_alert_dialog_set_cancel_button(d, 0);
		gtk_alert_dialog_set_default_button(d, 1);
		gtk_alert_dialog_choose(d, GTK_WINDOW(win), NULL, dos_answer, g_strdup(path));
		g_object_unref(d);
		ok = FALSE;
	}
	g_free(base);
	g_free(e.product);
	return ok;
}

static void install_clicked(GtkButton *b, gpointer user)
{
	(void)user;
	GtkWidget *w = gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_WINDOW);
	GtkEditable *name = g_object_get_data(G_OBJECT(w), "name");
	GtkCheckButton *extras = g_object_get_data(G_OBJECT(w), "extras");
	gboolean existing = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "existing"));
	char *text = g_strstrip(g_strdup(gtk_editable_get_text(name)));
	if (!setup_file || !*text) {
		alert(existing ? "Choose the game's program and a name" : "Choose the setup program and a name", NULL);
		g_free(text);
		return;
	}
	pending *p = g_new0(pending, 1);
	p->name = text;
	p->file = g_strdup(setup_file);
	p->existing = existing;
	p->extras = gtk_check_button_get_active(extras);
	gtk_window_destroy(GTK_WINDOW(w));
	do_install(p);
}

static char *suggest_name(const char *path, gboolean existing)
{
	exe_facts e = exe_inspect(path);
	if (e.product)
		return e.product;
	if (existing) {
		char *stem = g_path_get_basename(path);
		char *dot = strrchr(stem, '.');
		if (dot)
			*dot = 0;
		return stem;
	}
	char *parent = g_path_get_dirname(path);
	char *pbase = g_path_get_basename(parent);
	g_free(parent);
	return pbase;
}

static void file_chosen(GObject *src, GAsyncResult *res, gpointer user)
{
	GtkWidget *w = user;
	GFile *f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);
	if (f) {
		char *chosen = g_file_get_path(f);
		if (!chosen || !fits_this_pc(chosen)) {
			g_free(chosen);
			g_object_unref(f);
			gtk_window_destroy(GTK_WINDOW(w));
			g_object_unref(w);
			return;
		}
		g_free(setup_file);
		setup_file = chosen;
		GtkButton *b = g_object_get_data(G_OBJECT(w), "filebutton");
		char *base = g_file_get_basename(f);
		gtk_button_set_label(b, base);
		GtkEditable *name = g_object_get_data(G_OBJECT(w), "name");
		if (!*gtk_editable_get_text(name)) {
			char *suggested = suggest_name(setup_file, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "existing")));
			gtk_editable_set_text(name, suggested);
			g_free(suggested);
		}
		g_free(base);
		g_object_unref(f);
	}
	g_object_unref(w);
}

static void choose_file(GtkButton *b, gpointer user)
{
	(void)user;
	GtkWidget *w = gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_WINDOW);
	gboolean existing = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "existing"));
	GtkFileDialog *d = gtk_file_dialog_new();
	gtk_file_dialog_set_title(d, existing ? "Choose the game's program" : "Choose the setup program");
	GtkFileFilter *f = gtk_file_filter_new();
	gtk_file_filter_set_name(f, "Windows programs");
	gtk_file_filter_add_suffix(f, "exe");
	if (!existing)
		gtk_file_filter_add_suffix(f, "msi");
	GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
	g_list_store_append(filters, f);
	gtk_file_dialog_set_filters(d, G_LIST_MODEL(filters));
	gtk_file_dialog_open(d, GTK_WINDOW(w), NULL, file_chosen, g_object_ref(w));
	g_object_unref(filters);
	g_object_unref(f);
	g_object_unref(d);
}

static void show_add(gboolean existing, const char *file)
{
	g_clear_pointer(&setup_file, g_free);
	GtkWidget *w = dialog_window(existing ? "Add an installed game" : "Install a game");
	GtkWidget *box = dialog_box(w);
	g_object_set_data(G_OBJECT(w), "existing", GINT_TO_POINTER(existing));
	gtk_box_append(GTK_BOX(box), left_label(existing
		? "Choose the program (.exe) that starts a game that is already installed or needs no installation."
		: "Choose the game's setup program (setup.exe or .msi), for example from a CD or a download. "
		  "The game gets its own Wine folder."));
	GtkWidget *fb = gtk_button_new_with_label(existing ? "Choose the program…" : "Choose the setup program…");
	g_signal_connect(fb, "clicked", G_CALLBACK(choose_file), NULL);
	gtk_box_append(GTK_BOX(box), fb);
	gtk_box_append(GTK_BOX(box), left_label("Name"));
	GtkWidget *name = gtk_entry_new();
	gtk_box_append(GTK_BOX(box), name);
	GtkWidget *extras = gtk_check_button_new_with_label("Install the core fonts and the Visual C++ 6 runtime");
	gtk_box_append(GTK_BOX(box), extras);
	GtkWidget *row = button_row(box);
	GtkWidget *cancel = gtk_button_new_with_label("Cancel");
	GtkWidget *ok = gtk_button_new_with_label(existing ? "Add" : "Install");
	gtk_widget_add_css_class(ok, "suggested-action");
	gtk_box_append(GTK_BOX(row), cancel);
	gtk_box_append(GTK_BOX(row), ok);
	g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy), w);
	g_signal_connect(ok, "clicked", G_CALLBACK(install_clicked), NULL);
	g_object_set_data(G_OBJECT(w), "filebutton", fb);
	g_object_set_data(G_OBJECT(w), "name", name);
	g_object_set_data(G_OBJECT(w), "extras", extras);
	if (file) {
		setup_file = g_canonicalize_filename(file, NULL);
		char *base = g_path_get_basename(setup_file);
		gtk_button_set_label(GTK_BUTTON(fb), base);
		char *suggested = suggest_name(setup_file, existing);
		gtk_editable_set_text(GTK_EDITABLE(name), suggested);
		g_free(suggested);
		g_free(base);
	}
	gtk_window_present(GTK_WINDOW(w));
}

static char *exe_dir(game *g)
{
	return g_path_get_dirname(g->exe);
}

static gboolean cnc_verify(game *g, step *s)
{
	(void)g;
	char *data = NULL;
	gsize len = 0;
	gboolean ok = g_file_get_contents(s->data, &data, &len, NULL);
	if (ok) {
		char *sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)data, len);
		ok = strcmp(sum, CNC_SUM) == 0;
		g_free(sum);
	}
	g_free(data);
	if (!ok) {
		g_unlink(s->data);
		alert("Could not download cnc-ddraw", "The game starts without it. Older DirectDraw games may show wrong colours.");
	}
	return TRUE;
}

static gboolean slow_gpu(void)
{
	char *path = g_build_filename(g_get_user_runtime_dir(), "tinyhat", "gpu", NULL);
	char *data = NULL;
	gboolean slow = FALSE;
	if (g_file_get_contents(path, &data, NULL, NULL))
		slow = strstr(data, "slow=1\n") != NULL;
	g_free(data);
	g_free(path);
	return slow;
}

static void cnc_gpu_settings(game *g)
{
	if (!slow_gpu())
		return;
	char *dir = exe_dir(g);
	char *ini = g_build_filename(dir, "ddraw.ini", NULL);
	char *data = NULL;
	if (g_file_get_contents(ini, &data, NULL, NULL)) {
		GString *out = g_string_new(NULL);
		char **lines = g_strsplit(data, "\n", -1);
		gboolean section = FALSE;
		for (int i = 0; lines[i]; i++) {
			char *l = lines[i];
			const char *cr = g_str_has_suffix(l, "\r") ? "\r" : "";
			if (l[0] == '[')
				section = g_str_has_prefix(l, "[ddraw]");
			if (section && g_str_has_prefix(l, "renderer="))
				g_string_append_printf(out, "renderer=opengl%s", cr);
			else if (section && g_str_has_prefix(l, "shader="))
				g_string_append_printf(out, "shader=%s", cr);
			else if (section && g_str_has_prefix(l, "windowed="))
				g_string_append_printf(out, "windowed=false%s", cr);
			else
				g_string_append(out, l);
			if (lines[i + 1])
				g_string_append_c(out, '\n');
		}
		if (strcmp(out->str, data) != 0)
			g_file_set_contents(ini, out->str, out->len, NULL);
		g_string_free(out, TRUE);
		g_strfreev(lines);
	}
	g_free(data);
	g_free(ini);
	g_free(dir);
}

static gboolean cnc_copy(game *g, step *s)
{
	char *src = g_build_filename(s->data, "ddraw.dll", NULL);
	char *dir = exe_dir(g);
	char *dll = g_build_filename(dir, "ddraw.dll", NULL);
	char *ini = g_build_filename(dir, "ddraw.ini", NULL);
	char *srcini = g_build_filename(s->data, "ddraw.ini", NULL);
	char *data = NULL;
	if (g_file_test(src, G_FILE_TEST_EXISTS) && !g_file_test(dll, G_FILE_TEST_EXISTS)) {
		gsize len;
		if (g_file_get_contents(src, &data, &len, NULL))
			g_file_set_contents(dll, data, len, NULL);
		g_clear_pointer(&data, g_free);
		if (!g_file_test(ini, G_FILE_TEST_EXISTS) && g_file_get_contents(srcini, &data, NULL, NULL)) {
			GString *out = g_string_new(NULL);
			char **lines = g_strsplit(data, "\n", -1);
			gboolean section = FALSE;
			for (int i = 0; lines[i]; i++) {
				char *l = lines[i];
				if (l[0] == '[')
					section = g_str_has_prefix(l, "[ddraw]");
				if (section && (g_str_has_prefix(l, "fullscreen=") || g_str_has_prefix(l, "windowed=") || g_str_has_prefix(l, "maintas=")))
					g_string_append_printf(out, "%.*s=true%s", (int)(strchr(l, '=') - l), l, g_str_has_suffix(l, "\r") ? "\r" : "");
				else if (section && g_str_has_prefix(l, "savesettings="))
					g_string_append_printf(out, "savesettings=0%s", g_str_has_suffix(l, "\r") ? "\r" : "");
				else
					g_string_append(out, l);
				if (lines[i + 1])
					g_string_append_c(out, '\n');
			}
			g_file_set_contents(ini, out->str, out->len, NULL);
			g_string_free(out, TRUE);
			g_strfreev(lines);
		}
	}
	g_free(data);
	g_free(srcini);
	g_free(ini);
	g_free(dll);
	g_free(dir);
	g_free(src);
	cnc_gpu_settings(g);
	return TRUE;
}

static gboolean play_step(game *g, step *s)
{
	(void)s;
	play_now(g);
	return TRUE;
}

static void open_log(game *g)
{
	char *path = g_build_filename(g->dir, "log.txt", NULL);
	GFile *f = g_file_new_for_path(path);
	GtkFileLauncher *l = gtk_file_launcher_new(f);
	gtk_file_launcher_launch(l, GTK_WINDOW(win), NULL, NULL, NULL);
	g_object_unref(l);
	g_object_unref(f);
	g_free(path);
}

static void play(game *g);

static void stopped_early_answer(GObject *src, GAsyncResult *res, gpointer user)
{
	int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL);
	game *g = find_game(user);
	g_free(user);
	if (!g)
		return;
	if (choice == 1) {
		open_log(g);
	} else if (choice == 2) {
		g->unsandboxed_once = TRUE;
		play(g);
	}
}

static void stopped_early(game *g, gint64 seconds)
{
	GtkAlertDialog *d = gtk_alert_dialog_new("%s stopped right away", g->name);
	GString *detail = g_string_new(NULL);
	g_string_append_printf(detail, "It ran for %" G_GINT64_FORMAT " second%s.", seconds, seconds == 1 ? "" : "s");
	if (g->ran_sandboxed)
		g_string_append(detail, " Some games need files or devices outside their sandbox: try once without it. "
			"If that works, turn off Sandbox in the game's settings.");
	else
		g_string_append(detail, " The log may say why.");
	g_string_append(detail, " In the settings, a window size like 800x600 helps games that change the screen mode, "
		"and cnc-ddraw helps older DirectDraw games.");
	gtk_alert_dialog_set_detail(d, detail->str);
	const char *with[] = { "Close", "Show log", "Try without sandbox", NULL };
	const char *without[] = { "Close", "Show log", NULL };
	gtk_alert_dialog_set_buttons(d, g->ran_sandboxed ? with : without);
	gtk_alert_dialog_set_cancel_button(d, 0);
	gtk_alert_dialog_set_default_button(d, g->ran_sandboxed ? 2 : 0);
	gtk_alert_dialog_choose(d, GTK_WINDOW(win), NULL, stopped_early_answer, g_strdup(g->id));
	g_object_unref(d);
	g_string_free(detail, TRUE);
}

static void play_done(GObject *src, GAsyncResult *res, gpointer user)
{
	g_subprocess_wait_finish(G_SUBPROCESS(src), res, NULL);
	g_object_unref(src);
	game *g = find_game(user);
	g_free(user);
	if (g) {
		g->running = FALSE;
		g_clear_object(&g->proc);
		gint64 seconds = g->started ? (g_get_monotonic_time() - g->started) / G_USEC_PER_SEC : -1;
		if (g->started) {
			g->played += seconds;
			g->started = 0;
			save_game(g);
		}
		update_play(g);
		char *result = g_build_filename(g->dir, "last-run.txt", NULL);
		char *text = NULL;
		int status = 0, ran = -1;
		if (g_file_get_contents(result, &text, NULL, NULL) && sscanf(text, "%d %d", &status, &ran) == 2 && ran >= 0 && ran < 10 && !g->stopping)
			stopped_early(g, ran);
		g_free(text);
		g_free(result);
		g->stopping = FALSE;
	}
}

static void achieve_launch(game *g)
{
	char *name = g_utf8_strdown(g->name ? g->name : "", -1);
	if (strstr(name, "cave story")) {
		char *argv[] = { "tinyhat-achieve", "cavestory", NULL };
		g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
	} else if (strstr(name, "beneath a steel sky")) {
		char *argv[] = { "tinyhat-achieve", "steelsky", NULL };
		g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
	}
	g_free(name);
}

static GPtrArray *play_argv(game *g)
{
	GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
	if (g->catalog) {
		g_ptr_array_add(a, g_strdup("tinyhat-getgame"));
		g_ptr_array_add(a, g_strdup("--run"));
		g_ptr_array_add(a, g_strdup(g->catalog));
	} else if (g->rom) {
		const char *plat = g->platform ? g->platform : "";
		if (strcmp(plat, "dos") == 0)
			g_ptr_array_add(a, g_strdup("tinyhat-dosbox"));
		else if (strcmp(plat, "chip8") == 0)
			g_ptr_array_add(a, g_strdup("octo-run"));
		else if (strcmp(plat, "tic80") == 0)
			g_ptr_array_add(a, g_strdup("tic80"));
		else {
			g_ptr_array_add(a, g_strdup("tinyhat-emulate"));
			g_ptr_array_add(a, g_strdup(plat));
		}
		g_ptr_array_add(a, g_strdup(g->exe));
	} else {
		g_ptr_array_add(a, g_strdup("wine"));
		if (g->desktop && *g->desktop) {
			g_ptr_array_add(a, g_strdup("explorer"));
			g_ptr_array_add(a, g_strdup_printf("/desktop=%s,%s", g->id, g->desktop));
		}
		g_ptr_array_add(a, g_strdup(g->exe));
	}
	char **extra = NULL;
	if (g->args && *g->args && g_shell_parse_argv(g->args, NULL, &extra, NULL))
		for (int i = 0; extra[i]; i++)
			g_ptr_array_add(a, g_strdup(extra[i]));
	g_strfreev(extra);
	g_ptr_array_add(a, NULL);
	return a;
}

static void play_now(game *g)
{
	GPtrArray *a = play_argv(g);
	char *dir = exe_dir(g);
	GError *err = NULL;
	g->ran_sandboxed = (g->sandbox && !g->unsandboxed_once) || g->sandboxed_once;
	char *result = g_build_filename(g->dir, "last-run.txt", NULL);
	g_unlink(result);
	g_free(result);
	GSubprocess *p = spawn(g, (char **)a->pdata, dir, g->cnc ? "winemenubuilder.exe=d;winedbg.exe=d;ddraw=n,b" : NULL, TRUE, &err);
	g->unsandboxed_once = FALSE;
	g->sandboxed_once = FALSE;
	if (p) {
		g->running = TRUE;
		g->stopping = FALSE;
		g->started = g_get_monotonic_time();
		g->last = g_get_real_time() / G_USEC_PER_SEC;
		save_game(g);
		g->proc = g_object_ref(p);
		g_subprocess_wait_async(p, NULL, play_done, g_strdup(g->id));
		achieve_launch(g);
	} else {
		alert("Could not start the game", err->message);
		g_error_free(err);
	}
	g_free(dir);
	g_ptr_array_free(a, TRUE);
	update_play(g);
}

static void play(game *g)
{
	if (g->catalog) {
		play_now(g);
		return;
	}
	if (g->rom) {
		if (g_file_test(g->exe, G_FILE_TEST_EXISTS))
			play_now(g);
		else
			alert("The game's file is gone", g->exe);
		return;
	}
	if (!g->exe || !*g->exe || !g_file_test(g->exe, G_FILE_TEST_EXISTS)) {
		pick_exe_file(g, "Choose the program that starts the game");
		return;
	}
	char *dir = exe_dir(g);
	char *dll = g_build_filename(dir, "ddraw.dll", NULL);
	gboolean need_cnc = !g->catalog && g->cnc && !g_file_test(dll, G_FILE_TEST_EXISTS);
	g_free(dll);
	g_free(dir);
	if (!need_cnc) {
		if (g->cnc)
			cnc_gpu_settings(g);
		play_now(g);
		return;
	}
	if (busy_game) {
		alert("Please wait", "An installation is running.");
		return;
	}
	char *cache = cache_dir();
	char *zip = g_build_filename(cache, "cnc-ddraw.zip", NULL);
	char *out = g_build_filename(cache, "cnc-ddraw", NULL);
	char *outdll = g_build_filename(out, "ddraw.dll", NULL);
	g_mkdir_with_parents(out, 0755);
	if (!g_file_test(outdll, G_FILE_TEST_EXISTS)) {
		queue_run("Downloading cnc-ddraw, for older DirectDraw games", FALSE, NULL, NULL, "curl", "-fsSL", "--max-time", "120", "-o", zip, CNC_URL, NULL);
		queue_fn("Checking cnc-ddraw", cnc_verify, zip);
		queue_run("Unpacking cnc-ddraw", FALSE, NULL, NULL, "bsdtar", "-xf", zip, "-C", out, "ddraw.dll", "ddraw.ini", "Shaders", NULL);
	}
	queue_fn("Adding cnc-ddraw to the game", cnc_copy, out);
	char *shaders = g_build_filename(out, "Shaders", NULL);
	char *gdir = exe_dir(g);
	char *gshaders = g_build_filename(gdir, "Shaders", NULL);
	if (!g_file_test(gshaders, G_FILE_TEST_EXISTS))
		queue_run("Adding cnc-ddraw to the game", FALSE, NULL, NULL, "cp", "-r", shaders, gdir, NULL);
	queue_fn("Starting the game", play_step, NULL);
	g_free(gshaders);
	g_free(gdir);
	g_free(shaders);
	g_free(outdll);
	g_free(out);
	g_free(zip);
	g_free(cache);
	start_steps(g);
}

static void stop(game *g)
{
	g->stopping = TRUE;
	if (g->proc)
		g_subprocess_force_exit(g->proc);
}

static void play_clicked(GtkButton *b, gpointer user)
{
	(void)b;
	game *g = find_game(user);
	if (!g)
		return;
	if (g->running)
		stop(g);
	else
		play(g);
}

static void settings_save(GtkButton *b, gpointer user)
{
	GtkWidget *w = gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_WINDOW);
	game *g = find_game(user);
	if (g) {
		const char *name = gtk_editable_get_text(g_object_get_data(G_OBJECT(w), "name"));
		if (*name) {
			g_free(g->name);
			g->name = g_strdup(name);
		}
		if (g_object_get_data(G_OBJECT(w), "desktop")) {
			const char *desk = gtk_editable_get_text(g_object_get_data(G_OBJECT(w), "desktop"));
			int dw = 0, dh = 0;
			if (*desk && (sscanf(desk, "%dx%d", &dw, &dh) != 2 || dw < 320 || dh < 200)) {
				alert("The virtual desktop size should look like 800x600", NULL);
				return;
			}
			g_free(g->args);
			g->args = g_strdup(gtk_editable_get_text(g_object_get_data(G_OBJECT(w), "args")));
			g_free(g->desktop);
			g->desktop = g_strdup(desk);
			g->cnc = gtk_switch_get_active(g_object_get_data(G_OBJECT(w), "cnc"));
			g->net = gtk_switch_get_active(g_object_get_data(G_OBJECT(w), "net"));
			g->sandbox = gtk_switch_get_active(g_object_get_data(G_OBJECT(w), "sandbox"));
		}
		save_game(g);
		if (has_shortcut(g))
			write_shortcut(g);
		refresh();
	}
	gtk_window_destroy(GTK_WINDOW(w));
}

static void settings_exe(GtkButton *b, gpointer user)
{
	GtkWidget *w = gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_WINDOW);
	game *g = find_game(user);
	if (g)
		pick_exe_file(g, "Choose the program that starts the game");
	gtk_window_destroy(GTK_WINDOW(w));
}

static GtkWidget *grid_row(GtkWidget *grid, int row, const char *label, GtkWidget *child)
{
	GtkWidget *l = left_label(label);
	gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
	gtk_widget_set_hexpand(child, TRUE);
	gtk_grid_attach(GTK_GRID(grid), child, 1, row, 1, 1);
	return child;
}

static char *dos_game_dir(game *g)
{
	if (g_strcmp0(g->platform, "dos") != 0)
		return NULL;
	char *root = g_build_filename(g_get_home_dir(), "roms", "DOS", NULL);
	char *dir = NULL;
	if (g->catalog) {
		GString *b = g_string_new(NULL);
		for (const char *c = g->catalog; *c && b->len < 8; c++)
			if (g_ascii_isalnum(*c))
				g_string_append_c(b, g_ascii_toupper(*c));
		dir = g_build_filename(root, b->str, NULL);
		g_string_free(b, TRUE);
	} else if (g->exe && *g->exe) {
		dir = g_path_get_dirname(g->exe);
	}
	if (dir && (strcmp(dir, root) == 0 || !g_file_test(dir, G_FILE_TEST_IS_DIR)))
		g_clear_pointer(&dir, g_free);
	g_free(root);
	return dir;
}

static gint by_basename(gconstpointer a, gconstpointer b)
{
	return g_ascii_strcasecmp(*(const char *const *)a, *(const char *const *)b);
}

static GPtrArray *dos_setup_programs(const char *dir)
{
	static const char *starts[] = { "setup", "install", "setsound", "sndsetup", "soundset", "sound", "config", "setmain", "setblast", NULL };
	GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
	GDir *d = dir ? g_dir_open(dir, 0, NULL) : NULL;
	const char *n;
	while (d && (n = g_dir_read_name(d))) {
		char *lower = g_ascii_strdown(n, -1);
		gboolean prog = g_str_has_suffix(lower, ".exe") || g_str_has_suffix(lower, ".com") || g_str_has_suffix(lower, ".bat");
		for (int i = 0; prog && starts[i]; i++) {
			if (g_str_has_prefix(lower, starts[i])) {
				g_ptr_array_add(out, g_strdup(n));
				break;
			}
		}
		g_free(lower);
	}
	if (d)
		g_dir_close(d);
	g_ptr_array_sort(out, by_basename);
	return out;
}

static void run_dosbox(GtkButton *b, gpointer user)
{
	(void)b;
	char *dir = g_file_test(user, G_FILE_TEST_IS_DIR) ? g_strdup(user) : g_path_get_dirname(user);
	char *argv[] = { "tinyhat-dosbox", user, NULL };
	GError *err = NULL;
	if (!g_spawn_async(dir, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &err)) {
		alert("Could not start DOSBox-X", err->message);
		g_error_free(err);
	}
	g_free(dir);
}

static void dos_prompt(game *g)
{
	char *dir = dos_game_dir(g);
	if (!dir)
		dir = g_build_filename(g_get_home_dir(), "roms", "DOS", NULL);
	g_mkdir_with_parents(dir, 0755);
	run_dosbox(NULL, dir);
	g_free(dir);
}

static void show_settings(game *g)
{
	GtkWidget *w = dialog_window(g->name);
	GtkWidget *box = dialog_box(w);
	GtkWidget *grid = gtk_grid_new();
	gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
	gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
	gtk_box_append(GTK_BOX(box), grid);
	GtkWidget *name = gtk_entry_new();
	gtk_editable_set_text(GTK_EDITABLE(name), g->name);
	grid_row(grid, 0, "Name", name);
	g_object_set_data(G_OBJECT(w), "name", name);
	char *dosdir = dos_game_dir(g);
	if (g_strcmp0(g->platform, "dos") == 0) {
		GPtrArray *progs = dos_setup_programs(dosdir);
		GtkWidget *setups = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
		for (guint i = 0; i < progs->len; i++) {
			const char *prog = g_ptr_array_index(progs, i);
			char *upper = g_ascii_strup(prog, -1);
			GtkWidget *run = gtk_button_new_with_label(upper);
			gtk_widget_set_tooltip_text(run, "Run this setup program in DOSBox-X, for example to choose the sound card");
			g_signal_connect_data(run, "clicked", G_CALLBACK(run_dosbox), g_build_filename(dosdir, prog, NULL), free_id, 0);
			gtk_box_append(GTK_BOX(setups), run);
			g_free(upper);
		}
		if (!progs->len) {
			GtkWidget *none = left_label(dosdir ? "No setup program came with this game" : "Play the game once to download it");
			gtk_widget_add_css_class(none, "dim-label");
			gtk_box_append(GTK_BOX(setups), none);
		}
		grid_row(grid, 1, "Setup", setups);
		g_ptr_array_free(progs, TRUE);
	} else if (is_wine_game(g)) {
		GtkWidget *exe = gtk_button_new_with_label(g->exe && *g->exe ? g->exe : "Choose…");
		gtk_widget_set_tooltip_text(exe, "The program that starts the game");
		gtk_label_set_ellipsize(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(exe))), PANGO_ELLIPSIZE_START);
		g_signal_connect_data(exe, "clicked", G_CALLBACK(settings_exe), g_strdup(g->id), free_id, 0);
		grid_row(grid, 1, "Program", exe);
		GtkWidget *args = gtk_entry_new();
		gtk_editable_set_text(GTK_EDITABLE(args), g->args ? g->args : "");
		grid_row(grid, 2, "Arguments", args);
		GtkWidget *desk = gtk_entry_new();
		gtk_entry_set_placeholder_text(GTK_ENTRY(desk), "Off, or a size like 800x600");
		gtk_editable_set_text(GTK_EDITABLE(desk), g->desktop ? g->desktop : "");
		grid_row(grid, 3, "Window", desk);
		GtkWidget *cnc = gtk_switch_new();
		gtk_switch_set_active(GTK_SWITCH(cnc), g->cnc);
		gtk_widget_set_halign(cnc, GTK_ALIGN_START);
		gtk_widget_set_tooltip_text(cnc, "Better colours and scaling for older DirectDraw games, like StarCraft and Diablo (downloaded once)");
		grid_row(grid, 4, "cnc-ddraw", cnc);
		GtkWidget *net = gtk_switch_new();
		gtk_switch_set_active(GTK_SWITCH(net), g->net);
		gtk_widget_set_halign(net, GTK_ALIGN_START);
		gtk_widget_set_tooltip_text(net, "Let the game use the internet and the local network, for example for multiplayer. "
			"The game runs in a sandbox and can only see its own files either way.");
		grid_row(grid, 5, "Internet", net);
		GtkWidget *box_sw = gtk_switch_new();
		gtk_switch_set_active(GTK_SWITCH(box_sw), g->sandbox);
		gtk_widget_set_halign(box_sw, GTK_ALIGN_START);
		gtk_widget_set_tooltip_text(box_sw, "Run the game in a sandbox where it can only see its own folder. "
			"Turn this off only for games that need more, like access to a CD drive or your documents.");
		grid_row(grid, 6, "Sandbox", box_sw);
		g_object_set_data(G_OBJECT(w), "args", args);
		g_object_set_data(G_OBJECT(w), "desktop", desk);
		g_object_set_data(G_OBJECT(w), "cnc", cnc);
		g_object_set_data(G_OBJECT(w), "net", net);
		g_object_set_data(G_OBJECT(w), "sandbox", box_sw);
	}
	g_free(dosdir);
	GtkWidget *row = button_row(box);
	GtkWidget *cancel = gtk_button_new_with_label("Cancel");
	GtkWidget *ok = gtk_button_new_with_label("Save");
	gtk_widget_add_css_class(ok, "suggested-action");
	gtk_box_append(GTK_BOX(row), cancel);
	gtk_box_append(GTK_BOX(row), ok);
	g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy), w);
	g_signal_connect_data(ok, "clicked", G_CALLBACK(settings_save), g_strdup(g->id), free_id, 0);
	gtk_window_present(GTK_WINDOW(w));
}

static guint64 disk_usage(const char *path)
{
	GStatBuf st;
	guint64 total = 0;
	if (g_lstat(path, &st) != 0)
		return 0;
	if (S_ISREG(st.st_mode))
		return (guint64)st.st_blocks * 512;
	if (!S_ISDIR(st.st_mode))
		return 0;
	GDir *d = g_dir_open(path, 0, NULL);
	const char *n;
	while (d && (n = g_dir_read_name(d))) {
		char *c = g_build_filename(path, n, NULL);
		total += disk_usage(c);
		g_free(c);
	}
	if (d)
		g_dir_close(d);
	return total;
}

static gboolean owned_path(const char *path)
{
	if (!path || !g_path_is_absolute(path) || g_str_has_suffix(path, "/"))
		return FALSE;
	char **parts = g_strsplit(path + 1, "/", -1);
	gboolean clean = TRUE;
	for (char **p = parts; *p; p++)
		if (!**p || strcmp(*p, ".") == 0 || strcmp(*p, "..") == 0)
			clean = FALSE;
	g_strfreev(parts);
	if (!clean)
		return FALSE;
	const char *home = g_get_home_dir();
	char *roms = g_build_filename(home, "roms", NULL);
	char *box = NULL;
	if (inside(path, roms) && strlen(path) > strlen(roms)) {
		const char *slash = strchr(path + strlen(roms) + 1, '/');
		if (slash && slash[1])
			box = g_strndup(path, (gsize)(slash - path));
	} else {
		char *fixed[] = {
			g_build_filename(g_get_user_data_dir(), "tinyhat", "scummvm", NULL),
			g_build_filename(home, ".local", "share", "tinyhat", "retro", NULL),
			g_build_filename(g_get_user_cache_dir(), "tinyhat", "dos-setup", NULL),
		};
		for (guint i = 0; i < G_N_ELEMENTS(fixed); i++) {
			if (!box && inside(path, fixed[i]) && strcmp(path, fixed[i]) != 0)
				box = g_strdup(fixed[i]);
			g_free(fixed[i]);
		}
	}
	gboolean ok = FALSE;
	GStatBuf st;
	if (box && g_lstat(path, &st) == 0) {
		char *parent = g_path_get_dirname(path);
		char *rp = realpath(parent, NULL), *rb = realpath(box, NULL), *rh = realpath(home, NULL);
		ok = rp && rb && rh && strcmp(rb, "/") != 0 && !inside(rh, rb) && inside(rp, rb);
		free(rp);
		free(rb);
		free(rh);
		g_free(parent);
	}
	g_free(box);
	g_free(roms);
	return ok;
}

static char *getgame_output(const char *what, const char *title)
{
	char *argv[] = { "tinyhat-getgame", (char *)what, (char *)title, NULL };
	char *out = NULL;
	if (!g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, NULL, NULL))
		return g_strdup("");
	return out ? out : g_strdup("");
}

static GPtrArray *game_files(game *g, guint *refused)
{
	GPtrArray *files = g_ptr_array_new_with_free_func(g_free);
	*refused = 0;
	char *out = getgame_output("--files", g->catalog);
	char **lines = g_strsplit(out, "\n", -1);
	for (char **l = lines; *l; l++) {
		if (!**l)
			continue;
		if (owned_path(*l)) {
			g_ptr_array_add(files, g_strdup(*l));
		} else {
			g_printerr("tinyhat-games: not removing %s, it is outside the game folders\n", *l);
			(*refused)++;
		}
	}
	g_strfreev(lines);
	g_free(out);
	return files;
}

static char *game_packages(game *g)
{
	if (g_strcmp0(g->platform, "linux") != 0)
		return g_strdup("");
	char *out = getgame_output("--packages", g->catalog);
	char **words = g_strsplit_set(out, " \t\n", -1);
	GString *s = g_string_new(NULL);
	for (char **w = words; *w; w++)
		if (**w)
			g_string_append_printf(s, "%s%s", s->len ? " " : "", *w);
	g_strfreev(words);
	g_free(out);
	return g_string_free(s, FALSE);
}

static void forget_scummvm(GPtrArray *files)
{
	char *ini = g_build_filename(g_get_user_config_dir(), "scummvm", "scummvm.ini", NULL);
	GKeyFile *k = g_key_file_new();
	if (g_key_file_load_from_file(k, ini, G_KEY_FILE_KEEP_COMMENTS, NULL)) {
		gboolean changed = FALSE;
		char **groups = g_key_file_get_groups(k, NULL);
		for (char **gr = groups; *gr; gr++) {
			char *path = g_key_file_get_value(k, *gr, "path", NULL);
			for (guint i = 0; path && i < files->len; i++) {
				if (inside(path, g_ptr_array_index(files, i))) {
					g_key_file_remove_group(k, *gr, NULL);
					changed = TRUE;
					break;
				}
			}
			g_free(path);
		}
		g_strfreev(groups);
		if (changed && !g_key_file_save_to_file(k, ini, NULL))
			g_printerr("tinyhat-games: could not update %s\n", ini);
	}
	g_key_file_unref(k);
	g_free(ini);
}

static gboolean delete_paths(GPtrArray *paths)
{
	if (!paths->len)
		return TRUE;
	GPtrArray *argv = g_ptr_array_new();
	g_ptr_array_add(argv, "rm");
	g_ptr_array_add(argv, "-rf");
	g_ptr_array_add(argv, "--one-file-system");
	g_ptr_array_add(argv, "--");
	for (guint i = 0; i < paths->len; i++)
		g_ptr_array_add(argv, g_ptr_array_index(paths, i));
	g_ptr_array_add(argv, NULL);
	GError *err = NULL;
	GSubprocess *p = g_subprocess_newv((const char *const *)argv->pdata, G_SUBPROCESS_FLAGS_NONE, &err);
	g_ptr_array_free(argv, TRUE);
	gboolean ok = p && g_subprocess_wait_check(p, NULL, &err);
	if (!ok) {
		alert("Could not remove the game", err ? err->message : NULL);
		g_clear_error(&err);
	}
	g_clear_object(&p);
	return ok;
}

static void forget_game(game *g)
{
	GPtrArray *dir = g_ptr_array_new();
	g_ptr_array_add(dir, g->dir);
	gboolean ok = delete_paths(dir);
	g_ptr_array_free(dir, TRUE);
	if (!ok)
		return;
	remove_shortcut(g);
	g_ptr_array_remove(games, g);
}

static gboolean uninstalled_step(game *g, step *s)
{
	(void)s;
	busy_game = NULL;
	forget_game(g);
	return TRUE;
}

static void remove_answer(GObject *src, GAsyncResult *res, gpointer user)
{
	int choice = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, NULL);
	game *g = find_game(user);
	g_free(user);
	if (choice != 1 || !g)
		return;
	if (installing(g)) {
		alert("Please wait", "The game is being installed.");
		return;
	}
	if (g->running)
		stop(g);
	if (!g->catalog) {
		GPtrArray *files = rom_files(g);
		gboolean ok = delete_paths(files);
		g_ptr_array_free(files, TRUE);
		if (!ok)
			return;
	}
	if (g->catalog) {
		char *pkgs = game_packages(g);
		if (*pkgs && busy_game) {
			alert("Please wait", "Another installation is running.");
			g_free(pkgs);
			return;
		}
		if (*pkgs) {
			char *label = g_strdup_printf("Uninstalling %s", g->name);
			queue_run(label, TRUE, NULL, NULL, "foot", "-T", label, "tinyhat-getgame", "--uninstall", g->catalog, NULL);
			queue_fn(label, uninstalled_step, NULL);
			g_free(label);
			g_free(pkgs);
			g->fresh = FALSE;
			busy_game = g;
			refresh();
			run_next();
			return;
		}
		g_free(pkgs);
		guint refused;
		GPtrArray *files = game_files(g, &refused);
		gboolean ok = delete_paths(files);
		if (ok && g_strcmp0(g->platform, "scummvm") == 0)
			forget_scummvm(files);
		g_ptr_array_free(files, TRUE);
		if (!ok)
			return;
	}
	forget_game(g);
	refresh();
}

static GPtrArray *rom_files(game *g)
{
	GPtrArray *files = g_ptr_array_new_with_free_func(g_free);
	const rom_platform *p = rom_platform_of(g->platform);
	char *box = p && g->exe ? rom_box(p, g->exe) : NULL;
	if (box && owned_path(box) && g_file_test(box, G_FILE_TEST_EXISTS))
		g_ptr_array_add(files, box);
	else
		g_free(box);
	if (g->rom && g->exe) {
		char *base = g_path_get_basename(g->exe);
		const char *ext[] = { ".srm", ".state" };
		for (guint i = 0; i < G_N_ELEMENTS(ext); i++) {
			char *f = g_strconcat(g_get_home_dir(), "/.local/share/tinyhat/retro/", base, ext[i], NULL);
			if (g_file_test(f, G_FILE_TEST_IS_REGULAR))
				g_ptr_array_add(files, f);
			else
				g_free(f);
		}
		g_free(base);
	}
	return files;
}

static char *remove_detail(game *g)
{
	if (!g->catalog) {
		GPtrArray *files = rom_files(g);
		guint64 total = g->rom ? 0 : disk_usage(g->dir);
		for (guint i = 0; i < files->len; i++)
			total += disk_usage(g_ptr_array_index(files, i));
		char *size = g_format_size(total);
		g_ptr_array_free(files, TRUE);
		if (g->rom) {
			char *detail = g_strdup_printf("This deletes the game's files from the roms folder, with its saved games. That frees %s.", size);
			g_free(size);
			return detail;
		}
		char *detail = g_strdup_printf("This deletes the game's Wine folder, with everything installed in it and its saved games. "
			"That frees %s.", size);
		g_free(size);
		return detail;
	}
	char *pkgs = game_packages(g);
	if (*pkgs) {
		char *detail = g_strdup_printf("This uninstalls %s, in a terminal that may ask for your password. "
			"Its settings and saved games in your home folder stay.", pkgs);
		g_free(pkgs);
		return detail;
	}
	g_free(pkgs);
	if (g_strcmp0(g->platform, "linux") == 0)
		return g_strdup("This removes it from the Game Library. The game itself stays installed, since the Game Library did not install it.");
	guint refused;
	GPtrArray *files = game_files(g, &refused);
	guint64 total = 0;
	for (guint i = 0; i < files->len; i++)
		total += disk_usage(g_ptr_array_index(files, i));
	char *size = g_format_size(total);
	char *detail;
	if (!files->len && !refused)
		detail = g_strdup("This removes it from the Game Library. Its files are already gone.");
	else if (g_strcmp0(g->platform, "scummvm") == 0)
		detail = g_strdup_printf("This deletes the game's files, with its saved games. That frees %s.", size);
	else
		detail = g_strdup_printf("This deletes the game's files from the roms folder, with its saved games. That frees %s.", size);
	if (refused) {
		char *more = g_strdup_printf("%s Some of its files are outside the folders where Tiny Hat keeps games, so they stay.", detail);
		g_free(detail);
		detail = more;
	}
	g_free(size);
	g_ptr_array_free(files, TRUE);
	return detail;
}

static void ask_remove(game *g)
{
	GtkAlertDialog *d = gtk_alert_dialog_new("Remove %s?", g->name);
	char *detail = remove_detail(g);
	gtk_alert_dialog_set_detail(d, detail);
	g_free(detail);
	const char *buttons[] = { "Cancel", "Remove", NULL };
	gtk_alert_dialog_set_buttons(d, buttons);
	gtk_alert_dialog_set_cancel_button(d, 0);
	gtk_alert_dialog_set_default_button(d, 0);
	gtk_alert_dialog_choose(d, GTK_WINDOW(win), NULL, remove_answer, g_strdup(g->id));
	g_object_unref(d);
}

static void open_folder(game *g)
{
	char *dir = g->exe && *g->exe ? exe_dir(g) : prefix_of(g);
	GFile *f = g_file_new_for_path(dir);
	GtkFileLauncher *l = gtk_file_launcher_new(f);
	gtk_file_launcher_launch(l, GTK_WINDOW(win), NULL, NULL, NULL);
	g_object_unref(l);
	g_object_unref(f);
	g_free(dir);
}

static void controllers(game *g)
{
	char *argv[] = { "wine", "control", "joy.cpl", NULL };
	GError *err = NULL;
	GSubprocess *p = spawn(g, argv, NULL, NULL, FALSE, &err);
	if (p)
		g_object_unref(p);
	else {
		alert("Could not open the game controller settings", err->message);
		g_error_free(err);
	}
}

static void winecfg(game *g)
{
	char *argv[] = { "winecfg", NULL };
	GError *err = NULL;
	GSubprocess *p = spawn(g, argv, NULL, NULL, FALSE, &err);
	if (p)
		g_object_unref(p);
	else {
		alert("Could not start winecfg", err->message);
		g_error_free(err);
	}
}

static void game_action(GSimpleAction *a, GVariant *param, gpointer user)
{
	(void)user;
	game *g = find_game(g_variant_get_string(param, NULL));
	if (!g)
		return;
	const char *name = g_action_get_name(G_ACTION(a));
	if (strcmp(name, "settings") == 0)
		show_settings(g);
	else if (strcmp(name, "folder") == 0)
		open_folder(g);
	else if (strcmp(name, "dosprompt") == 0)
		dos_prompt(g);
	else if (strcmp(name, "controllers") == 0)
		controllers(g);
	else if (strcmp(name, "winecfg") == 0)
		winecfg(g);
	else if (strcmp(name, "stop") == 0)
		stop(g);
	else if (strcmp(name, "remove") == 0)
		ask_remove(g);
	else if (strcmp(name, "playalt") == 0) {
		if (g->running)
			return;
		if (g->sandbox)
			g->unsandboxed_once = TRUE;
		else
			g->sandboxed_once = TRUE;
		play(g);
	} else if (strcmp(name, "favorite") == 0) {
		g->favorite = !g->favorite;
		save_game(g);
		g_ptr_array_sort(games, by_name);
		refresh();
	} else if (strcmp(name, "shortcut") == 0) {
		if (has_shortcut(g))
			remove_shortcut(g);
		else
			write_shortcut(g);
		refresh();
	}
}

static void menu_item(GMenu *m, const char *label, const char *action, const char *id)
{
	GMenuItem *i = g_menu_item_new(label, NULL);
	g_menu_item_set_action_and_target_value(i, action, g_variant_new_string(id));
	g_menu_append_item(m, i);
	g_object_unref(i);
}


static GdkTexture *game_icon(game *g)
{
	if (!g->icon_tried && g->exe && *g->exe) {
		g->icon_tried = TRUE;
		g->icon = exe_icon(g->exe);
	}
	return g->icon;
}

static char *last_played(gint64 last)
{
	GDateTime *now = g_date_time_new_now_local(), *then = g_date_time_new_from_unix_local(last);
	GDateTime *today = g_date_time_new_local(g_date_time_get_year(now), g_date_time_get_month(now), g_date_time_get_day_of_month(now), 0, 0, 0);
	gint64 days = then ? (g_date_time_difference(today, then) + G_TIME_SPAN_DAY - 1) / G_TIME_SPAN_DAY : -1;
	char *s = days < 0 ? g_strdup("") : days == 0 ? g_strdup("today") : days == 1 ? g_strdup("yesterday")
		: days < 7 ? g_strdup_printf("%" G_GINT64_FORMAT " days ago", days) : g_date_time_format(then, "%-d %b %Y");
	g_date_time_unref(today);
	if (then)
		g_date_time_unref(then);
	g_date_time_unref(now);
	return s;
}

static char *play_time(game *g)
{
	gint64 m = g->played / 60;
	char *amount, *when, *s;
	if (g->played <= 0 && g->last <= 0)
		return g_strdup("Not played yet");
	if (m < 1)
		amount = g_strdup("< 1 min");
	else if (m < 60)
		amount = g_strdup_printf("%" G_GINT64_FORMAT " min", m);
	else
		amount = g_strdup_printf("%" G_GINT64_FORMAT " h %" G_GINT64_FORMAT " min", m / 60, m % 60);
	when = g->last > 0 ? last_played(g->last) : g_strdup("");
	s = *when ? g_strdup_printf("%s · %s", amount, when) : g_strdup_printf("Played %s", amount);
	g_free(amount);
	g_free(when);
	return s;
}

static char *shortcut_path(game *g)
{
	char *name = g_strdup_printf("tinyhat-games-%s.desktop", g->id);
	char *path = g_build_filename(g_get_user_data_dir(), "applications", name, NULL);
	g_free(name);
	return path;
}

static void write_shortcut(game *g)
{
	char *path = shortcut_path(g);
	char *dir = g_path_get_dirname(path);
	char *icon = g_build_filename(g->dir, "icon.png", NULL);
	GdkTexture *t = game_icon(g);
	gboolean has_icon = t && gdk_texture_save_to_png(t, icon);
	char *text = g_strdup_printf("[Desktop Entry]\nType=Application\nName=%s\nComment=Play %s with Wine (Game Library)\n"
		"Exec=tinyhat-games --play %s\nIcon=%s\nTerminal=false\nCategories=Game;\n",
		g->name, g->name, g->id, has_icon ? icon : "applications-games");
	g_mkdir_with_parents(dir, 0755);
	if (!g_file_set_contents(path, text, -1, NULL))
		alert("Could not add the game to the app menu", path);
	g_free(text);
	g_free(icon);
	g_free(dir);
	g_free(path);
}

static gboolean has_shortcut(game *g)
{
	char *path = shortcut_path(g);
	gboolean has = g_file_test(path, G_FILE_TEST_EXISTS);
	g_free(path);
	return has;
}

static void remove_shortcut(game *g)
{
	char *path = shortcut_path(g);
	g_unlink(path);
	g_free(path);
}

static const char *platform_icon_name(game *g)
{
	const char *plat = g->platform ? g->platform : "";
	static const char *known[] = { "dos", "win16", "win32", "win64", "nes", "snes", "genesis", "sms", "gba", "c64", "chip8", "tic80", "zx",
		"linux", "scummvm", NULL };
	if (!*plat || g_str_has_prefix(plat, "win") || strcmp(plat, "dos") == 0) {
		exe_facts e = g->exe && *g->exe ? exe_inspect(g->exe) : (exe_facts){ EXE_OTHER, 0, FALSE, NULL };
		g_free(e.product);
		if (e.kind == EXE_WIN16)
			return "win16";
		if (e.kind == EXE_PE)
			return e.machine == 0x8664 || e.machine == 0xaa64 ? "win64" : "win32";
		if (e.kind == EXE_DOS && strcmp(plat, "dos") == 0)
			return "dos";
		if (!*plat || strcmp(plat, "windows") == 0)
			return "win32";
	}
	for (int i = 0; known[i]; i++)
		if (strcmp(plat, known[i]) == 0)
			return known[i];
	return "game";
}

static GdkTexture *platform_icon(game *g)
{
	static GHashTable *cache;
	if (!cache)
		cache = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_object_unref);
	const char *name = platform_icon_name(g);
	GdkTexture *t = g_hash_table_lookup(cache, name);
	if (t)
		return t;
	char *path = g_strdup_printf("/usr/share/tinyhat/platforms/%s.png", name);
	t = gdk_texture_new_from_filename(path, NULL);
	g_free(path);
	int w = t ? gdk_texture_get_width(t) : 0, h = t ? gdk_texture_get_height(t) : 0, k = w > 0 && h > 0 ? 64 / MAX(w, h) : 0;
	if (k > 1) {
		gsize stride = (gsize)w * 4, out_stride = stride * k;
		guchar *src = g_malloc((gsize)h * stride), *dst = g_malloc((gsize)h * k * out_stride);
		gdk_texture_download(t, src, stride);
		for (int y = 0; y < h * k; y++)
			for (int x = 0; x < w * k; x++)
				memcpy(dst + (gsize)y * out_stride + (gsize)x * 4, src + (gsize)(y / k) * stride + (gsize)(x / k) * 4, 4);
		GBytes *b = g_bytes_new_take(dst, (gsize)h * k * out_stride);
		g_object_unref(t);
		t = gdk_memory_texture_new(w * k, h * k, GDK_MEMORY_DEFAULT, b, out_stride);
		g_bytes_unref(b);
		g_free(src);
	}
	if (t)
		g_hash_table_insert(cache, (gpointer)name, t);
	return t;
}

static GtkWidget *make_card(game *g)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	gtk_widget_set_size_request(box, 170, -1);
	gtk_widget_add_css_class(box, "card");
	gtk_widget_set_margin_start(box, 6);
	gtk_widget_set_margin_end(box, 6);
	gtk_widget_set_margin_top(box, 6);
	gtk_widget_set_margin_bottom(box, 6);
	GdkTexture *t = game_icon(g);
	GdkTexture *fallback = t ? NULL : platform_icon(g);
	GtkWidget *icon = t ? gtk_image_new_from_paintable(GDK_PAINTABLE(t))
		: fallback ? gtk_image_new_from_paintable(GDK_PAINTABLE(fallback)) : gtk_image_new_from_icon_name("applications-games");
	gtk_image_set_pixel_size(GTK_IMAGE(icon), 64);
	gtk_widget_set_size_request(icon, 64, 64);
	gtk_widget_set_margin_top(icon, 10);
	gtk_box_append(GTK_BOX(box), icon);
	GtkWidget *name = gtk_label_new(g->name);
	gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
	gtk_label_set_max_width_chars(GTK_LABEL(name), 18);
	gtk_widget_add_css_class(name, "heading");
	gtk_box_append(GTK_BOX(box), name);
	GtkWidget *caption = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
	gtk_widget_set_halign(caption, GTK_ALIGN_CENTER);
	g->shield = gtk_image_new();
	gtk_image_set_pixel_size(GTK_IMAGE(g->shield), 12);
	gtk_widget_add_css_class(g->shield, "dim-label");
	g->timelabel = gtk_label_new(NULL);
	gtk_widget_add_css_class(g->timelabel, "dim-label");
	gtk_widget_add_css_class(g->timelabel, "caption");
	if (g->favorite) {
		GtkWidget *star = gtk_image_new_from_icon_name("starred-symbolic");
		gtk_image_set_pixel_size(GTK_IMAGE(star), 12);
		gtk_widget_set_tooltip_text(star, "Favorite");
		gtk_box_append(GTK_BOX(caption), star);
	}
	gtk_box_append(GTK_BOX(caption), g->shield);
	gtk_box_append(GTK_BOX(caption), g->timelabel);
	gtk_box_append(GTK_BOX(box), caption);
	GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
	gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
	gtk_widget_set_margin_bottom(row, 10);
	gboolean busy = installing(g);
	GtkWidget *play = gtk_button_new();
	g->play = play;
	update_play(g);
	g_signal_connect_data(play, "clicked", G_CALLBACK(play_clicked), g_strdup(g->id), free_id, 0);
	gtk_box_append(GTK_BOX(row), play);
	GMenu *m = g_menu_new();
	if (is_wine_game(g))
		menu_item(m, g->sandbox ? "Play without sandbox" : "Play in sandbox", "win.playalt", g->id);
	menu_item(m, g->favorite ? "Remove from favorites" : "Add to favorites", "win.favorite", g->id);
	menu_item(m, "Settings", "win.settings", g->id);
	menu_item(m, has_shortcut(g) ? "Remove from the app menu" : "Add to the app menu", "win.shortcut", g->id);
	menu_item(m, "Open folder", "win.folder", g->id);
	if (g_strcmp0(g->platform, "dos") == 0)
		menu_item(m, "DOSBox-X Prompt", "win.dosprompt", g->id);
	if (is_wine_game(g))
		menu_item(m, "Wine settings", "win.winecfg", g->id);
	if (is_wine_game(g))
		menu_item(m, "Game controllers", "win.controllers", g->id);
	menu_item(m, "Stop all its programs", "win.stop", g->id);
	menu_item(m, "Remove", "win.remove", g->id);
	GtkWidget *more = gtk_menu_button_new();
	gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(more), "open-menu-symbolic");
	gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(more), G_MENU_MODEL(m));
	gtk_widget_set_sensitive(more, !busy);
	g_object_unref(m);
	gtk_box_append(GTK_BOX(row), more);
	gtk_box_append(GTK_BOX(box), row);
	g->card = box;
	return box;
}

static void update_play(game *g)
{
	if (!g->play)
		return;
	gboolean busy = installing(g);
	gtk_button_set_label(GTK_BUTTON(g->play), busy ? "Installing…" : g->running ? "Stop" : "Play");
	gtk_widget_set_sensitive(g->play, !busy);
	if (g->timelabel) {
		char *when = play_time(g);
		gtk_label_set_text(GTK_LABEL(g->timelabel), when);
		g_free(when);
	}
	if (g->shield && !is_wine_game(g)) {
		char *tip = g_strdup_printf("%s game, played with the emulator or program that Tiny Hat uses for it", platform_label(g->platform));
		gtk_image_set_from_icon_name(GTK_IMAGE(g->shield), "media-floppy-symbolic");
		gtk_widget_set_tooltip_text(g->shield, tip);
		g_free(tip);
	} else if (g->shield) {
		gtk_image_set_from_icon_name(GTK_IMAGE(g->shield), g->sandbox ? "security-high-symbolic" : "security-low-symbolic");
		gtk_widget_set_tooltip_text(g->shield, g->sandbox ? "Runs in a sandbox: the game only sees its own folder"
			: "Runs without a sandbox: the game can see all your files");
	}
	gtk_widget_remove_css_class(g->play, g->running ? "suggested-action" : "destructive-action");
	gtk_widget_add_css_class(g->play, g->running ? "destructive-action" : "suggested-action");
}

static void refresh(void)
{
	if (!flow)
		return;
	GtkWidget *c;
	while ((c = gtk_widget_get_first_child(flow)))
		gtk_flow_box_remove(GTK_FLOW_BOX(flow), c);
	for (guint i = 0; i < games->len; i++)
		gtk_flow_box_append(GTK_FLOW_BOX(flow), make_card(g_ptr_array_index(games, i)));
	gtk_stack_set_visible_child_name(GTK_STACK(stack), games->len ? "games" : "empty");
	fill_explore();
}

static GtkWidget *search;

static gboolean card_visible(GtkFlowBoxChild *child, gpointer user)
{
	const char *text = search ? gtk_editable_get_text(GTK_EDITABLE(search)) : "";
	int i = gtk_flow_box_child_get_index(child);
	if (!*text || i < 0 || (guint)i >= games->len)
		return TRUE;
	game *g = g_ptr_array_index(games, i);
	char *needle = g_utf8_casefold(text, -1), *hay = g_utf8_casefold(g->name, -1);
	gboolean hit = strstr(hay, needle) != NULL;
	g_free(needle);
	g_free(hay);
	return hit;
}

static void search_changed(GtkSearchEntry *e, gpointer user)
{
	gtk_flow_box_invalidate_filter(GTK_FLOW_BOX(flow));
}

static void search_activate(GtkSearchEntry *e, gpointer user)
{
	const char *text = gtk_editable_get_text(GTK_EDITABLE(e));
	for (guint i = 0; *text && i < games->len; i++) {
		GtkFlowBoxChild *c = gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(flow), (int)i);
		if (c && card_visible(c, NULL)) {
			game *g = g_ptr_array_index(games, i);
			if (!g->running && !installing(g))
				play(g);
			return;
		}
	}
}

static void child_activated(GtkFlowBox *box, GtkFlowBoxChild *child, gpointer user)
{
	(void)box;
	(void)user;
	int i = gtk_flow_box_child_get_index(child);
	if (i >= 0 && (guint)i < games->len) {
		game *g = g_ptr_array_index(games, i);
		if (!g->running && !installing(g))
			play(g);
	}
}

static void app_action(GSimpleAction *a, GVariant *param, gpointer user)
{
	(void)param;
	(void)user;
	const char *name = g_action_get_name(G_ACTION(a));
	if (strcmp(name, "install") == 0)
		show_add(FALSE, NULL);
	else if (strcmp(name, "add") == 0)
		show_add(TRUE, NULL);
	else if (strcmp(name, "battlenet") == 0)
		install_battlenet();
	else if (strcmp(name, "explore") == 0)
		show_explore();
	else if (strcmp(name, "wine") == 0)
		install_wine();
}

static GtkWidget *big_button(const char *icon, const char *title, const char *detail, const char *action)
{
	GtkWidget *b = gtk_button_new();
	gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
	GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
	gtk_widget_set_margin_start(row, 10);
	gtk_widget_set_margin_end(row, 10);
	gtk_widget_set_margin_top(row, 8);
	gtk_widget_set_margin_bottom(row, 8);
	GtkWidget *img = gtk_image_new_from_icon_name(icon);
	gtk_image_set_pixel_size(GTK_IMAGE(img), 24);
	gtk_box_append(GTK_BOX(row), img);
	GtkWidget *text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
	GtkWidget *t = left_label(title);
	gtk_widget_add_css_class(t, "heading");
	GtkWidget *d = left_label(detail);
	gtk_label_set_max_width_chars(GTK_LABEL(d), 46);
	gtk_widget_add_css_class(d, "dim-label");
	gtk_box_append(GTK_BOX(text), t);
	gtk_box_append(GTK_BOX(text), d);
	gtk_box_append(GTK_BOX(row), text);
	gtk_button_set_child(GTK_BUTTON(b), row);
	return b;
}

static GtkWidget *welcome_page(void)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
	gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
	gtk_widget_set_margin_start(box, 24);
	gtk_widget_set_margin_end(box, 24);
	GtkWidget *title = gtk_label_new("Welcome to your Game Library");
	gtk_widget_add_css_class(title, "title-1");
	gtk_box_append(GTK_BOX(box), title);
	GtkWidget *sub = gtk_label_new("Your games will be here. Explore games for Windows, DOS, retro consoles, ScummVM and Linux, "
		"or drop a game or its setup program on this window. Windows games run in a sandbox that can only see their own folder.");
	gtk_label_set_wrap(GTK_LABEL(sub), TRUE);
	gtk_label_set_max_width_chars(GTK_LABEL(sub), 52);
	gtk_label_set_justify(GTK_LABEL(sub), GTK_JUSTIFY_CENTER);
	gtk_widget_add_css_class(sub, "dim-label");
	gtk_widget_set_margin_bottom(sub, 8);
	gtk_box_append(GTK_BOX(box), sub);
	gtk_box_append(GTK_BOX(box), big_button("system-search-symbolic", "Explore games",
		"Classics, homebrew and open source games, set up for you", "app.explore"));
	return box;
}

static void open_program(const char *path, gboolean existing)
{
	if (fits_this_pc(path))
		show_add(existing, path);
}

static gboolean guess_existing(const char *path)
{
	char *lower = g_utf8_strdown(path, -1);
	char *base = g_path_get_basename(lower);
	gboolean setup = g_str_has_suffix(lower, ".msi") || strstr(base, "setup") || strstr(base, "install");
	g_free(base);
	g_free(lower);
	return !setup;
}

static gboolean dropped(GtkDropTarget *target, const GValue *value, double x, double y, gpointer user)
{
	(void)target;
	(void)x;
	(void)y;
	(void)user;
	GSList *list = gdk_file_list_get_files(g_value_get_boxed(value));
	char *path = list ? g_file_get_path(list->data) : NULL;
	g_slist_free(list);
	if (!path)
		return FALSE;
	char *lower = g_utf8_strdown(path, -1);
	char *base = g_path_get_basename(lower);
	gboolean ok = g_str_has_suffix(lower, ".exe") || g_str_has_suffix(lower, ".msi");
	gboolean setup = g_str_has_suffix(lower, ".msi") || strstr(base, "setup") || strstr(base, "install");
	if (ok)
		open_program(path, !setup);
	else
		alert("The Game Library can only use Windows programs", "Drop a setup program (.exe or .msi) or the program that starts a game (.exe).");
	g_free(base);
	g_free(lower);
	g_free(path);
	return ok;
}

static void activate(GtkApplication *a, gpointer user)
{
	(void)user;
	if (win) {
		gtk_window_present(GTK_WINDOW(win));
		return;
	}
	load_games();
	win = gtk_application_window_new(a);
	gtk_window_set_title(GTK_WINDOW(win), "Game Library");
	gtk_window_set_default_size(GTK_WINDOW(win), 760, 520);
	static const GActionEntry wins[] = {
		{ "settings", game_action, "s", NULL, NULL, { 0 } },
		{ "folder", game_action, "s", NULL, NULL, { 0 } },
		{ "dosprompt", game_action, "s", NULL, NULL, { 0 } },
		{ "winecfg", game_action, "s", NULL, NULL, { 0 } },
		{ "controllers", game_action, "s", NULL, NULL, { 0 } },
		{ "stop", game_action, "s", NULL, NULL, { 0 } },
		{ "remove", game_action, "s", NULL, NULL, { 0 } },
		{ "favorite", game_action, "s", NULL, NULL, { 0 } },
		{ "shortcut", game_action, "s", NULL, NULL, { 0 } },
		{ "playalt", game_action, "s", NULL, NULL, { 0 } },
	};
	g_action_map_add_action_entries(G_ACTION_MAP(win), wins, G_N_ELEMENTS(wins), NULL);
	static const GActionEntry apps[] = {
		{ "install", app_action, NULL, NULL, NULL, { 0 } },
		{ "add", app_action, NULL, NULL, NULL, { 0 } },
		{ "battlenet", app_action, NULL, NULL, NULL, { 0 } },
		{ "explore", app_action, NULL, NULL, NULL, { 0 } },
		{ "wine", app_action, NULL, NULL, NULL, { 0 } },
	};
	g_action_map_add_action_entries(G_ACTION_MAP(a), apps, G_N_ELEMENTS(apps), NULL);
	GtkWidget *header = gtk_header_bar_new();
	add_button = gtk_menu_button_new();
	gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(add_button), "list-add-symbolic");
	gtk_widget_set_tooltip_text(add_button, "Add a game");
	fill_add_menu();
	gtk_header_bar_pack_start(GTK_HEADER_BAR(header), add_button);
	views = gtk_stack_new();
	gtk_stack_set_transition_type(GTK_STACK(views), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
	GtkWidget *switcher = gtk_stack_switcher_new();
	gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(switcher), GTK_STACK(views));
	gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), switcher);
	gtk_window_set_titlebar(GTK_WINDOW(win), header);
	GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	stack = gtk_stack_new();
	gtk_widget_set_vexpand(stack, TRUE);
	gtk_stack_add_named(GTK_STACK(stack), welcome_page(), "empty");
	flow = gtk_flow_box_new();
	gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
	gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(flow), TRUE);
	gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 8);
	gtk_flow_box_set_activate_on_single_click(GTK_FLOW_BOX(flow), FALSE);
	gtk_widget_set_valign(flow, GTK_ALIGN_START);
	gtk_widget_set_margin_start(flow, 8);
	gtk_widget_set_margin_end(flow, 8);
	gtk_widget_set_margin_top(flow, 8);
	g_signal_connect(flow, "child-activated", G_CALLBACK(child_activated), NULL);
	gtk_flow_box_set_filter_func(GTK_FLOW_BOX(flow), card_visible, NULL, NULL);
	GtkWidget *scroll = gtk_scrolled_window_new();
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), flow);
	gtk_widget_set_vexpand(scroll, TRUE);
	search = gtk_search_entry_new();
	gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search), "Type to search your games");
	gtk_search_entry_set_key_capture_widget(GTK_SEARCH_ENTRY(search), win);
	gtk_widget_set_margin_start(search, 14);
	gtk_widget_set_margin_end(search, 14);
	gtk_widget_set_margin_top(search, 10);
	g_signal_connect(search, "search-changed", G_CALLBACK(search_changed), NULL);
	g_signal_connect(search, "activate", G_CALLBACK(search_activate), NULL);
	GtkWidget *library = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_box_append(GTK_BOX(library), search);
	gtk_box_append(GTK_BOX(library), scroll);
	gtk_stack_add_named(GTK_STACK(stack), library, "games");
	gtk_stack_add_titled(GTK_STACK(views), stack, "library", "Games");
	explore_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
	gtk_widget_set_margin_start(explore_box, 18);
	gtk_widget_set_margin_end(explore_box, 18);
	gtk_widget_set_margin_top(explore_box, 12);
	gtk_widget_set_margin_bottom(explore_box, 18);
	GtkWidget *clamp = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_halign(clamp, GTK_ALIGN_CENTER);
	gtk_widget_set_size_request(clamp, 560, -1);
	gtk_box_append(GTK_BOX(clamp), explore_box);
	GtkWidget *escroll = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(escroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(escroll), clamp);
	gtk_stack_add_titled(GTK_STACK(views), escroll, "explore", "Explore");
	gtk_widget_set_vexpand(views, TRUE);
	gtk_box_append(GTK_BOX(outer), views);
	busybar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_widget_set_margin_start(busybar, 10);
	gtk_widget_set_margin_end(busybar, 10);
	gtk_widget_set_margin_top(busybar, 6);
	gtk_widget_set_margin_bottom(busybar, 6);
	spinner = gtk_spinner_new();
	busylabel = gtk_label_new(NULL);
	gtk_label_set_ellipsize(GTK_LABEL(busylabel), PANGO_ELLIPSIZE_END);
	gtk_box_append(GTK_BOX(busybar), spinner);
	gtk_box_append(GTK_BOX(busybar), busylabel);
	gtk_widget_set_visible(busybar, FALSE);
	gtk_box_append(GTK_BOX(outer), busybar);
	gtk_window_set_child(GTK_WINDOW(win), outer);
	GtkDropTarget *drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
	g_signal_connect(drop, "drop", G_CALLBACK(dropped), NULL);
	gtk_widget_add_controller(win, GTK_EVENT_CONTROLLER(drop));
	refresh();
	gtk_stack_set_visible_child_name(GTK_STACK(views), games->len ? "library" : "explore");
	gtk_window_present(GTK_WINDOW(win));
}

static int list_games(void)
{
	load_games();
	for (guint i = 0; i < games->len; i++) {
		game *g = g_ptr_array_index(games, i);
		g_print("%s\t%s\t%s\n", g->id, g->name, g->exe ? g->exe : "");
	}
	return 0;
}

static void cli_play_done(GObject *src, GAsyncResult *res, gpointer user)
{
	g_subprocess_wait_finish(G_SUBPROCESS(src), res, NULL);
	g_main_loop_quit(user);
}

static int play_game(const char *id)
{
	load_games();
	game *g = find_game(id);
	for (guint i = 0; !g && i < gone_games->len; i++)
		if (strcmp(((game *)g_ptr_array_index(gone_games, i))->id, id) == 0) {
			g_printerr("tinyhat-games: the files of %s are gone; install it again in the Game Library\n", id);
			return 1;
		}
	if (!g || !g->exe || !*g->exe) {
		g_printerr("tinyhat-games: no game with the id %s (see tinyhat-games --list)\n", id);
		return 1;
	}
	if (is_wine_game(g) && g->cnc)
		cnc_gpu_settings(g);
	GPtrArray *a = play_argv(g);
	char *dir = exe_dir(g);
	GError *err = NULL;
	GSubprocess *p = spawn(g, (char **)a->pdata, dir, g->cnc ? "winemenubuilder.exe=d;winedbg.exe=d;ddraw=n,b" : NULL, FALSE, &err);
	g_free(dir);
	g_ptr_array_free(a, TRUE);
	if (!p) {
		g_printerr("tinyhat-games: %s\n", err->message);
		g_error_free(err);
		return 1;
	}
	achieve_launch(g);
	GMainLoop *loop = g_main_loop_new(NULL, FALSE);
	g_subprocess_wait_async(p, NULL, cli_play_done, loop);
	g_main_loop_run(loop);
	int status = g_subprocess_get_if_exited(p) ? g_subprocess_get_exit_status(p) : 1;
	g_object_unref(p);
	g_main_loop_unref(loop);
	return status;
}

static int command_line(GApplication *a, GApplicationCommandLine *cl, gpointer user)
{
	int argc;
	char **argv = g_application_command_line_get_arguments(cl, &argc);
	activate(GTK_APPLICATION(a), user);
	const char *arg = NULL;
	gboolean existing = FALSE, known = FALSE;
	if (argc == 3 && (strcmp(argv[1], "--install") == 0 || strcmp(argv[1], "--add") == 0)) {
		arg = argv[2];
		existing = strcmp(argv[1], "--add") == 0;
		known = TRUE;
	} else if (argc == 2 && argv[1][0] != '-') {
		arg = argv[1];
	} else if (argc > 1) {
		g_application_command_line_printerr(cl, "tinyhat-games: unknown arguments, see tinyhat-games --help\n");
	}
	int status = 0;
	if (arg) {
		GFile *f = g_application_command_line_create_file_for_arg(cl, arg);
		char *path = g_file_get_path(f);
		if (path && g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
			open_program(path, known ? existing : guess_existing(path));
		} else {
			g_application_command_line_printerr(cl, "tinyhat-games: %s is not a file\n", arg);
			status = 1;
		}
		g_free(path);
		g_object_unref(f);
	}
	g_strfreev(argv);
	return status;
}

int main(int argc, char **argv)
{
	migrate_old_name();
	if (argc == 2 && (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0)) {
		g_print("tinyhat-games " VERSION "\n");
		return 0;
	}
	if (argc == 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
		g_print("Usage: tinyhat-games [FILE.EXE | --install SETUP.EXE | --add GAME.EXE | --list | --play ID | --version]\n"
			"Install and play Windows games with Wine, each in its own Wine folder under %s/tinyhat-games.\n",
			g_get_user_data_dir());
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "--list") == 0)
		return list_games();
	if (argc == 3 && strcmp(argv[1], "--play") == 0)
		return play_game(argv[2]);
	app = gtk_application_new("org.tinyhat.Games", G_APPLICATION_HANDLES_COMMAND_LINE);
	g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
	g_signal_connect(app, "command-line", G_CALLBACK(command_line), NULL);
	int status = g_application_run(G_APPLICATION(app), argc, argv);
	g_object_unref(app);
	return status;
}
