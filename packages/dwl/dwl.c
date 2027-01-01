/*
 * See LICENSE file for copyright and license details.
 */
#define _DEFAULT_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <libinput.h>
#include <dlfcn.h>
#include <glob.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <linux/joystick.h>
#include <math.h>
#include <libdrm/drm_fourcc.h>
#include <signal.h>
#include <stdio.h>
#include <malloc.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/libinput.h>
#include <wlr/render/allocator.h>
#include <wlr/render/egl.h>
#include <wlr/render/gles2.h>
#include <wlr/backend/drm.h>
#include <xf86drmMode.h>
#include <wlr/render/pixman.h>
#include <wlr/render/swapchain.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_alpha_modifier_v1.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_drm.h>
#include <wlr/types/wlr_export_dmabuf_v1.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_ext_foreign_toplevel_list_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_keyboard_group.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_linux_dmabuf_v1.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_output_power_management_v1.h>
#include <wlr/types/wlr_output_swapchain_manager.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_toplevel_icon_v1.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/util/log.h>
#include <wlr/util/region.h>
#include <xkbcommon/xkbcommon.h>
#ifdef XWAYLAND
#include <wlr/xwayland.h>
#include <xcb/xcb.h>
#include <xcb/xcb_icccm.h>
#endif

#include "xdg-shell-protocol.h"
#include "util.h"
#include <tomlc17.h>

#ifndef SYSCONFDIR
#define SYSCONFDIR "/etc"
#endif
#include "drwl.h"
#include <png.h>

/* macros */
#define CLEANMASK(mask)         (mask & (WLR_MODIFIER_SHIFT|WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT|WLR_MODIFIER_LOGO))
#define VISIBLEON(C, M)         ((M) && (C)->mon == (M) && ((C)->tags & (M)->tagset[(M)->seltags]) && !(C)->isminimized)
#define TAGMASK                 ((1u << LENGTH(tags)) - 1)
#define NTAGS                   (onetag ? 0 : LENGTH(tags))
#define LISTEN(E, L, H)         wl_signal_add((E), ((L)->notify = (H), (L)))
#define LISTEN_STATIC(E, H)     do { struct wl_listener *_l = ecalloc(1, sizeof(*_l)); _l->notify = (H); wl_signal_add((E), _l); } while (0)
#define TEXTW(mon, text)        (drwl_font_getwidth(mon->drw, text) + mon->lrpad)
#define TINY(mon)               (MAX((mon)->wlr_output->width, (mon)->wlr_output->height) <= 400)
#define LONGER(mon)             MAX((mon)->m.width, (mon)->m.height)
#define SMALL(mon)              (LONGER(mon) < 512)
#define COMPACT(mon)            (LONGER(mon) < 720)
#define MENUW(mon)              ((mon)->b.height * (COMPACT(mon) ? 5 : 6) / 4)
#define LAYOUTW(mon)            ((mon)->b.height * (COMPACT(mon) ? 5 : 6) / 4)
#define TAGW(mon, text)         (COMPACT(mon) ? MAX(TEXTW(mon, text) - (mon)->lrpad / 2, (int)(mon)->b.height * 3 / 4) : TEXTW(mon, text))

/* enums */
enum { SchemeNorm, SchemeSel, SchemeUrg, SchemeTask, SchemeTaskSel, SchemeTaskHover, SchemeTaskMin, SchemeStatus }; /* color schemes */
enum { CurNormal, CurPressed, CurMove, CurResize }; /* cursor */
enum { TabTop, TabBottom, TabText, TabLight, TabShadow, TabFrame, TabBorder };
enum { XDGShell, LayerShell, X11 }; /* client types */
enum { LyrBg, LyrBottom, LyrTile, LyrFloat, LyrTop, LyrFS, LyrUnmanaged, LyrOverlay,
	LyrIMPopup, LyrBlock, NUM_LAYERS }; /* scene layers */
enum { AxisUp, AxisRight, AxisDown, AxisLeft };
enum { ClkTagBar, ClkLtSymbol, ClkStatus, ClkTitle, ClkClient, ClkRoot, ClkMenu, ClkTab, ClkBorder, ClkNone }; /* clicks */

typedef union {
	int i;
	uint32_t ui;
	float f;
	const void *v;
} Arg;

typedef struct {
	unsigned int mod;
	unsigned int dir;
	void (*func)(const Arg *);
	const Arg arg;
} Axis;

typedef struct {
	unsigned int click;
	unsigned int mod;
	unsigned int button;
	void (*func)(const Arg *);
	const Arg arg;
} Button;

typedef struct Monitor Monitor;
typedef struct {
	/* Must keep this field first */
	unsigned int type; /* XDGShell or X11* */

	Monitor *mon;
	struct wlr_scene_tree *scene;
	struct wlr_scene_rect *border[4]; /* top, bottom, left, right */
	struct wlr_scene_tree *scene_surface;
	struct wl_list link;
	struct wl_list flink;
	struct wlr_box geom; /* layout-relative, includes border */
	struct wlr_box prev; /* layout-relative, includes border */
	struct wlr_box floatgeom;
	struct wlr_box bounds; /* only width and height are used */
	union {
		struct wlr_xdg_surface *xdg;
		struct wlr_xwayland_surface *xwayland;
	} surface;
	struct wlr_xdg_toplevel_decoration_v1 *decoration;
	struct wlr_ext_foreign_toplevel_handle_v1 *foreign_toplevel_handle;
	struct wlr_scene *image_capture_scene;
	struct wlr_ext_image_capture_source_v1 *image_capture_source;
	union {
		struct wlr_scene_tree *image_capture_tree;
		struct wlr_scene_surface *image_capture_scene_surface;
	} capture;
	struct wl_listener commit;
	struct wl_listener map;
	struct wl_listener maximize;
	struct wl_listener request_move;
	struct wl_listener request_resize;
	long long maptime;
	struct wl_listener unmap;
	struct wl_listener destroy;
	struct wl_listener set_title;
	struct wl_listener fullscreen;
	struct wl_listener set_decoration_mode;
	struct wl_listener destroy_decoration;
#ifdef XWAYLAND
	struct wl_listener activate;
	struct wl_listener associate;
	struct wl_listener dissociate;
	struct wl_listener configure;
	struct wl_listener set_geometry;
	struct wl_listener set_hints;
#endif
	unsigned int bw;
	uint32_t tags;
	int isfloating, isurgent, isfullscreen, isminimized, desktophidden, wasfullscreen;
	int rulesize, ownsize, smallfull;
	struct wlr_box presnap, startgeom;
	int issnapped, ismaximized, maxfloating, isrulefloat, nofocus;
	long long closeasked;
	long long flipt0;
	int flips, nogamemode, usermoved, placew, placeh, automax, selfsized, mapping, recenter;
	float renderscale;
	int boostable, boosted, savednice, savedgroup;
	struct wlr_scene_buffer *tab;
	char tabtitle[256];
	int winetitle, tabscheme, tabnat, tabbw, tabw, tabh, taboff, tabpress, tabpressed, tabclosex, tabzoomx;
	float tabscale;
	Fnt *tabfont;
} Client;

typedef struct {
	uint32_t mod;
	xkb_keysym_t keysym;
	void (*func)(const Arg *);
	const Arg arg;
} Key;

typedef struct {
	struct wlr_keyboard_group *wlr_group;
	struct wlr_keyboard *virtual_keyboard;

	xkb_keysym_t keysyms[2];
	uint32_t mods;
	struct wl_event_source *key_repeat_source;

	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
} KeyboardGroup;

typedef struct {
	/* Must keep this field first */
	unsigned int type; /* LayerShell */

	Monitor *mon;
	struct wlr_scene_tree *scene;
	struct wlr_scene_tree *popups;
	struct wlr_scene_layer_surface_v1 *scene_layer;
	struct wl_list link;
	int mapped;
	struct wlr_layer_surface_v1 *layer_surface;

	struct wl_listener destroy;
	struct wl_listener unmap;
	struct wl_listener surface_commit;
} LayerSurface;

typedef struct {
	const char *symbol;
	void (*arrange)(Monitor *);
} Layout;

typedef struct {
	struct wlr_buffer base;
	struct wl_listener release;
	bool busy;
	Img *image;
	uint32_t data[];
} Buffer;

struct Monitor {
	struct wlr_output_mode *vgamode;
	struct wl_list link;
	struct wlr_output *wlr_output;
	struct wlr_scene_output *scene_output;
	struct wlr_scene_buffer *scene_buffer; /* bar buffer */
	struct wlr_scene_rect *fullscreen_bg; /* See createmon() for info */
	struct wlr_scene_rect *sides[2];
	int boxed;
	struct wlr_output_mode *gamesaved;
	Client *gameclient;
	struct wl_event_source *gametimer;
	long long gamelast;
	float rulescale;
	struct wl_listener frame;
	struct wl_listener destroy;
	struct wl_listener request_state;
	struct wl_listener destroy_lock_surface;
	struct wlr_session_lock_surface_v1 *lock_surface;
	struct wlr_box m; /* monitor area, layout-relative */
	struct {
		int width, height, top, zoom;
		int real_width, real_height; /* non-scaled */
		float scale;
		int tiny;
	} b; /* bar area */
	struct wlr_box w; /* window area, layout-relative */
	struct wl_list layers[4]; /* LayerSurface.link */
	const Layout *lt[2];
	unsigned int seltags;
	uint32_t manytags;
	unsigned int sellt;
	uint32_t tagset[2];
	float mfact;
	int gamma_lut_changed;
	int nmaster;
	char ltsymbol[16];
	int layoutchosen;
	Client *tasks[32];
	int taskx[33], ntasks, taskhover, titlex0, titlex1;
	int volx0, volx1;
	int btx0, btx1;
	int sshx0, sshx1;
	int guardx0, guardx1;
	int wifix0, wifix1;
	int notex0, notex1;
	int padx0, padx1;
	int clockx0, clockx1;
	int quietx0, quietx1;
	int fanx0, fanx1;
	int launchx[9], nlaunch;
	int trayx[17], ntray;
	int tipx[16][2], ntips;
	char tips[16][128];
	int asleep;
	Drwl *drw;
	Buffer *pool[2];
	int lrpad;
};

#define FIREPARTS 700
#define FIREPOINTS 2048
typedef struct {
	float x, y, xo, xi, yi, life, fade, size, grow, r, g, b;
} FirePart;

static struct {
	int active, count, shape, huecycle, pixel, rainbow, lastw, lasth, lastx, lasty;
	double x0, y0, px, py;
	Monitor *m;
	struct wlr_scene_buffer *node;
	uint32_t seed;
	struct wl_event_source *timer, *shapetimer;
	int shapepending;
	FirePart part[FIREPARTS];
	int nparts, npoints, firstpoint, strokepoints;
	struct { float x, y; int age; } points[FIREPOINTS];
	struct { float x, y; } stroke[FIREPOINTS];
	int nstroke, fdir;
	float fx, fy, fsize;
	float *acc;
	size_t accsize;
} doodle;

typedef struct {
	const char *name;
	float mfact;
	int nmaster;
	float scale;
	const Layout *lt;
	enum wl_output_transform rr;
	int x, y;
} MonitorRule;

typedef struct {
	struct wlr_pointer_constraint_v1 *constraint;
	struct wl_listener destroy;
} PointerConstraint;

typedef struct {
	const char *id;
	const char *title;
	uint32_t tags;
	int isfloating;
	int monitor;
} Rule;

typedef struct {
	struct wlr_scene_tree *scene;

	struct wlr_session_lock_v1 *lock;
	struct wl_listener new_surface;
	struct wl_listener unlock;
	struct wl_listener destroy;
} SessionLock;

/* function declarations */
static void applybounds(Client *c, struct wlr_box *bbox);
static void applyrules(Client *c);
static void arrange(Monitor *m);
static void arrangelayer(Monitor *m, struct wl_list *list,
		struct wlr_box *usable_area, int exclusive);
static void arrangelayers(Monitor *m);
static void axisnotify(struct wl_listener *listener, void *data);
static bool baracceptsinput(struct wlr_scene_buffer *buffer, double *sx, double *sy);
static void bufdestroy(struct wlr_buffer *buffer);
static bool bufdatabegin(struct wlr_buffer *buffer, uint32_t flags,
		void **data, uint32_t *format, size_t *stride);
static void bufdataend(struct wlr_buffer *buffer);
static Buffer *bufmon(Monitor *m);
static void bufrelease(struct wl_listener *listener, void *data);
static void buttonpress(struct wl_listener *listener, void *data);
static void capturerequest(struct wl_listener *listener, void *data);
static void checkidleinhibitor(struct wlr_surface *exclude);
static void cleanup(void);
static void cleanupmon(struct wl_listener *listener, void *data);
static void cleanuplisteners(void);
static void closemon(Monitor *m);
static void commitlayersurfacenotify(struct wl_listener *listener, void *data);
static void commitnotify(struct wl_listener *listener, void *data);
static void fsoffset(Client *c);
static void commitpopup(struct wl_listener *listener, void *data);
static void createdecoration(struct wl_listener *listener, void *data);
static void createidleinhibitor(struct wl_listener *listener, void *data);
static void createkeyboard(struct wlr_keyboard *keyboard);
static KeyboardGroup *createkeyboardgroup(void);
static void createlayersurface(struct wl_listener *listener, void *data);
static void createlocksurface(struct wl_listener *listener, void *data);
static void createmon(struct wl_listener *listener, void *data);
static void savedrotation(const char *name, struct wlr_output_state *state);
static int usablemode(struct wlr_output *wlr_output, struct wlr_output_state *state);
static void createnotify(struct wl_listener *listener, void *data);
static void createpointer(struct wlr_pointer *pointer);
static void createpointerconstraint(struct wl_listener *listener, void *data);
static void createpopup(struct wl_listener *listener, void *data);
static void cursorconstrain(struct wlr_pointer_constraint_v1 *constraint);
static void cursorframe(struct wl_listener *listener, void *data);
static void cursorwarptohint(void);
static void gpuprobe(void);
static void destroydecoration(struct wl_listener *listener, void *data);
static void destroydragicon(struct wl_listener *listener, void *data);
static void destroyidleinhibitor(struct wl_listener *listener, void *data);
static void destroylayersurfacenotify(struct wl_listener *listener, void *data);
static void destroylock(SessionLock *lock, int unlocked);
static void destroylocksurface(struct wl_listener *listener, void *data);
static void destroynotify(struct wl_listener *listener, void *data);
static void trimheap(void *data);
static void destroypointerconstraint(struct wl_listener *listener, void *data);
static void destroysessionlock(struct wl_listener *listener, void *data);
static void destroykeyboardgroup(struct wl_listener *listener, void *data);
static Monitor *dirtomon(enum wlr_direction dir);
static void drawbar(Monitor *m);
static void drawlayout(Monitor *m, int x, int w);
static void drawbars(void);
static int statusw(Monitor *m);
static void focusclient(Client *c, int lift);
static void focusmon(const Arg *arg);
static void altab(const Arg *arg);
static void drawtasks(Monitor *m, int x, int w);
static void drawpill(Monitor *m, int x, int y, int w, int h, int r);
static void roundtop(Monitor *m, int x, int y, int w, int r);
static void drawroundtag(Monitor *m, int x, int w, const char *text);
static void minimize(const Arg *arg);
static void showdesktop(const Arg *arg);
static void taskclick(const Arg *arg);
static void taskclose(const Arg *arg);
static void taskmaximize(const Arg *arg);
static void togglemaximize(const Arg *arg);
static void setmaximized(Client *c, int maximized);
static void client_set_maximized(Client *c, int maximized);
static void taskhover(void);
static void tipupdate(void);
static void dothide(void);
static int dothit(void);
static void dotupdate(Client *c, struct wlr_surface *surface);
static void doodledraw(void);
static void doodleend(void);
static int doodleclassify(void);
static void glitchstart(Monitor *m);
static void heartstart(Monitor *m);
static void pixelstart(Monitor *m, float x, float y, float size);
static void hypnostart(Monitor *m, float x, float y, int dir);
static void fxmongone(Monitor *m);
static void doodlestop(void);
static void wallupdate(void);
static void togglelayout(const Arg *arg);
static void focusstack(const Arg *arg);
static Client *focustop(Monitor *m);
static void fullscreennotify(struct wl_listener *listener, void *data);
static void gpureset(struct wl_listener *listener, void *data);
static void handlesig(int signo);
static int reloadkeymap(int signo, void *data);
static void destroymemberkb(struct wl_listener *listener, void *data);
static void memberkey(struct wl_listener *listener, void *data);
static void nextbackground(const Arg *arg);
static void rootright(const Arg *arg);
static void setfilter(struct wlr_scene_buffer *buffer, int sx, int sy, void *data);
static void unblocksignals(void);
static void incnmaster(const Arg *arg);
static void inputdevice(struct wl_listener *listener, void *data);
static const Key *keybinding(uint32_t mods, xkb_keysym_t sym);
static int iswine(Client *c);
static void keypress(struct wl_listener *listener, void *data);
static void keypressmod(struct wl_listener *listener, void *data);
static int keyrepeat(void *data);
static void killclient(const Arg *arg);
static LayerSurface *launcher(void);
static void locksession(struct wl_listener *listener, void *data);
static void mapnotify(struct wl_listener *listener, void *data);
static int isgame(Client *c);
static int hasenv(Client *c, const char *prefix);
static void shownotice(const char *text, int ms);
static float clientrenderscale(Client *c);
static int reducedscale(Client *c);
static void nearestbuffer(struct wlr_scene_buffer *buffer, int sx, int sy, void *data);
static void setboost(Client *c, int on);
static int gamelocked(Client *c);
static pid_t clientpid(Client *c);
static void notefocus(void);
static int soletiled(Client *c);
static int toobig(Client *c, int w, int h);
static int lowdpi(Monitor *m);
static void maximizenotify(struct wl_listener *listener, void *data);
static void motionabsolute(struct wl_listener *listener, void *data);
static void motionnotify(uint32_t time, struct wlr_input_device *device, double sx,
		double sy, double sx_unaccel, double sy_unaccel);
static void motionrelative(struct wl_listener *listener, void *data);
static void moveresize(const Arg *arg);
static void movestart(Client *c, unsigned int mode);
static void outputmgrapply(struct wl_listener *listener, void *data);
static void outputmgrapplyortest(struct wlr_output_configuration_v1 *config, int test);
static void outputmgrtest(struct wl_listener *listener, void *data);
static void pointerfocus(Client *c, LayerSurface* l, struct wlr_surface *surface,
		double sx, double sy, uint32_t time);
static void powermgrsetmode(struct wl_listener *listener, void *data);
static void quit(const Arg *arg);
static void rendermon(struct wl_listener *listener, void *data);
static void requestdecorationmode(struct wl_listener *listener, void *data);
static void requeststartdrag(struct wl_listener *listener, void *data);
static void requestmonstate(struct wl_listener *listener, void *data);
static void resize(Client *c, struct wlr_box geo, int interact);
static void run(char *startup_cmd);
static void setcursor(struct wl_listener *listener, void *data);
static void setcursorshape(struct wl_listener *listener, void *data);
static void setfloating(Client *c, int floating);
static void setfullscreen(Client *c, int fullscreen);
static void setlayout(const Arg *arg);
static void autolayout(Monitor *m);
static void setmfact(const Arg *arg);
static void setmon(Client *c, Monitor *m, uint32_t newtags);
static void setpsel(struct wl_listener *listener, void *data);
static int snapbox(double x, double y, struct wlr_box *box);
static void snappreview(void);
static void setsel(struct wl_listener *listener, void *data);
static void settabs(int on);
static void setup(void);
static void spawn(const Arg *arg);
static void unprotect(void);
static void execscoped(char **argv);
static int menunotice(void *data);
static int recenter(Client *c);
static void startnote(Client *c);
static void startrestore(Client *c);
static void trayclick(int i, uint32_t button);
static void trayclicklast(const Arg *arg);
static void startdrag(struct wl_listener *listener, void *data);
static int statusin(int fd, unsigned int mask, void *data);
static bool tabacceptsinput(struct wlr_scene_buffer *buffer, double *sx, double *sy);
static int tabbed(Client *c);
static int tabheight(Monitor *m);
static int tabhitbox(Client *c);
static void tabplace(Client *c);
static void tabpress(const Arg *arg);
static void tabrelease(void);
static void tabslide(const Arg *arg);
static struct wlr_box tabslot(Client *c, struct wlr_box b);
static void tabsupdate(void);
static void tabupdate(Client *c, Client *sel);
static void selborder(Client *c);
static void tag(const Arg *arg);
static void tagmon(const Arg *arg);
static void tile(Monitor *m);
static void togglebar(const Arg *arg);
static int loadtick(void *data);
static void togglehatload(const Arg *arg);
static void togglefloating(const Arg *arg);
static int cursoroutside;
static int stickgone;
static struct wl_event_source *sticktimer;
static void togglefullscreen(const Arg *arg);
static void toggletag(const Arg *arg);
static void toggleview(const Arg *arg);
static void toggletagstyle(const Arg *arg);
static void toggletabs(const Arg *arg);
static Client *borderat(double x, double y);
static void viewstep(const Arg *arg);
static void tagstep(const Arg *arg);
static void snapside(const Arg *arg);
static void volumestep(const Arg *arg);
static void unlocksession(struct wl_listener *listener, void *data);
static void unmaplayersurfacenotify(struct wl_listener *listener, void *data);
static void unmapnotify(struct wl_listener *listener, void *data);
static void updatemons(struct wl_listener *listener, void *data);
static void updatebar(Monitor *m);
static void updatetitle(struct wl_listener *listener, void *data);
static void urgent(struct wl_listener *listener, void *data);
static void requestmove(struct wl_listener *listener, void *data);
static void requestresize(struct wl_listener *listener, void *data);
static void view(const Arg *arg);
static void virtualkeyboard(struct wl_listener *listener, void *data);
static void virtualpointer(struct wl_listener *listener, void *data);
static Monitor *xytomon(double x, double y);
static int ondesktop(double x, double y);
static int inbar(double x, double y);
static void xytonode(double x, double y, struct wlr_surface **psurface,
		Client **pc, LayerSurface **pl, double *nx, double *ny);
static void zoom(const Arg *arg);

/* variables */
static pid_t child_pid = -1;
static int oneprogram;
static int gameswitching;
static int locked;
static void *exclusive_focus;
static Client *focused_client;
static struct wl_display *dpy;
static struct wl_event_loop *event_loop;
static int hatload;
static double loadlevel, loadtarget, loadphase;
static struct wl_event_source *loadtimer;
static int hatframe, launchframe, launchpressed = -1, iconwhite, iconlift, heartlogo, logoflip;
static struct wl_event_source *hattimer, *launchtimer, *menutimer, *shaketimer;
static Monitor *shakemon;
static int64_t shakestart;
static int menupending;
static struct wlr_backend *backend;
static struct wlr_scene *scene;
static struct wlr_scene_tree *layers[NUM_LAYERS];
static struct wlr_scene_tree *snapframe;
static struct wlr_scene_rect *snaprects[5];
static struct wlr_scene_tree *drag_icon;
/* Map from ZWLR_LAYER_SHELL_* constants to Lyr* enum */
static const int layermap[] = { LyrBg, LyrBottom, LyrTop, LyrOverlay };
static struct wlr_renderer *drw;
static int gpuslow;
static struct wlr_allocator *alloc;
static struct wlr_compositor *compositor;
static struct wlr_session *session;

static struct wlr_xdg_shell *xdg_shell;
static struct wlr_xdg_activation_v1 *activation;
static struct wlr_xdg_decoration_manager_v1 *xdg_decoration_mgr;
static struct wl_list clients; /* tiling order */
static struct wl_list fstack;  /* focus order */
static struct wlr_idle_notifier_v1 *idle_notifier;
static struct wlr_idle_inhibit_manager_v1 *idle_inhibit_mgr;
static struct wlr_layer_shell_v1 *layer_shell;
static struct wlr_output_manager_v1 *output_mgr;
static struct wlr_virtual_keyboard_manager_v1 *virtual_keyboard_mgr;
static struct wlr_virtual_pointer_manager_v1 *virtual_pointer_mgr;
static struct wlr_cursor_shape_manager_v1 *cursor_shape_mgr;
static struct wlr_output_power_manager_v1 *power_mgr;
static struct wlr_ext_foreign_toplevel_list_v1 *foreign_toplevel_list;
static struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1 *ext_foreign_toplevel_image_capture_source_manager_v1;

static struct wlr_pointer_constraints_v1 *pointer_constraints;
static struct wlr_relative_pointer_manager_v1 *relative_pointer_mgr;
static struct wlr_pointer_constraint_v1 *active_constraint;

static struct wlr_cursor *cursor;
static struct wlr_xcursor_manager *cursor_mgr;

static struct wlr_scene_rect *root_bg;
static struct wlr_scene_tree *wall_tree;
static int wallflat;
static char wallmode[16], wallpath[PATH_MAX], helppath[PATH_MAX];
static uint32_t wallrgb;
static int wallsmalldown;
static struct wlr_session_lock_manager_v1 *session_lock_mgr;
static struct wlr_scene_rect *locked_bg;
static struct wlr_session_lock_v1 *cur_lock;

static struct wlr_seat *seat;
static KeyboardGroup *kb_group;
static unsigned int cursor_mode;
static Client *grabc;
static int grabcx, grabcy; /* client-relative */
static int grableft, grabtop;
static struct wlr_box grabgeom;
static int wintabs;
static struct {
	Client *c, *last;
	double x, y;
	int slide, off, box;
	long long lastms;
} tabdrag;

static struct wlr_output_layout *output_layout;
static struct wlr_box sgeom;
static struct wl_list mons;
static Monitor *selmon;
static int consumed[KEY_MAX + 1];
static int hotkeyclicked;
static int hotkeyclick(double x, double y);

static char stext[256];
enum { DotOut = 4, DotIn = 17, DotW = DotIn + DotOut, DotH = DotW, DotReach = 11, DotZone = 28 };
static struct {
	struct wlr_scene_buffer *node;
	Client *c;
} dot;
static char notice[512];
static char timednotice[sizeof(notice)];
static struct wl_event_source *noticetimer;
static Client *closingclient;
static struct {
	char key[330], title[128];
	pixman_image_t *img;
} trayicons[16];
static int ntrayicons;
static int live;
static struct wl_event_source *status_event_source;

static const struct wlr_buffer_impl buffer_impl = {
    .destroy = bufdestroy,
    .begin_data_ptr_access = bufdatabegin,
    .end_data_ptr_access = bufdataend,
};

/* global event handlers */
static struct wl_listener cursor_axis = {.notify = axisnotify};
static struct wl_listener cursor_button = {.notify = buttonpress};
static struct wl_listener cursor_frame = {.notify = cursorframe};
static struct wl_listener cursor_motion = {.notify = motionrelative};
static struct wl_listener cursor_motion_absolute = {.notify = motionabsolute};
static struct wl_listener gpu_reset = {.notify = gpureset};
static struct wl_listener layout_change = {.notify = updatemons};
static struct wl_listener new_idle_inhibitor = {.notify = createidleinhibitor};
static struct wl_listener new_input_device = {.notify = inputdevice};
static int samenumlock(struct wlr_keyboard *kb);
static struct wlr_keyboard *seatkeyboard(void);
static struct wl_listener new_virtual_keyboard = {.notify = virtualkeyboard};
static struct wl_listener new_virtual_pointer = {.notify = virtualpointer};
static struct wl_listener new_pointer_constraint = {.notify = createpointerconstraint};
static struct wl_listener new_output = {.notify = createmon};
static struct wl_listener new_xdg_toplevel = {.notify = createnotify};
static struct wl_listener new_xdg_popup = {.notify = createpopup};
static struct wl_listener new_xdg_decoration = {.notify = createdecoration};
static struct wl_listener new_layer_surface = {.notify = createlayersurface};
static struct wl_listener output_mgr_apply = {.notify = outputmgrapply};
static struct wl_listener output_mgr_test = {.notify = outputmgrtest};
static struct wl_listener output_power_mgr_set_mode = {.notify = powermgrsetmode};
static struct wl_listener request_activate = {.notify = urgent};
static struct wl_listener request_cursor = {.notify = setcursor};
static struct wl_listener request_set_psel = {.notify = setpsel};
static struct wl_listener request_set_sel = {.notify = setsel};
static struct wl_listener request_set_cursor_shape = {.notify = setcursorshape};
static struct wl_listener request_start_drag = {.notify = requeststartdrag};
static struct wl_listener start_drag = {.notify = startdrag};
static struct wl_listener new_session_lock = {.notify = locksession};
static struct wl_listener new_foreign_toplevel_capture_request = {.notify = capturerequest};

#ifdef XWAYLAND
static void activatex11(struct wl_listener *listener, void *data);
static void associatex11(struct wl_listener *listener, void *data);
static void commitx11(struct wl_listener *listener, void *data);
static void configurex11(struct wl_listener *listener, void *data);
static void createnotifyx11(struct wl_listener *listener, void *data);
static void dissociatex11(struct wl_listener *listener, void *data);
static void setgeometryx11(struct wl_listener *listener, void *data);
static void sethints(struct wl_listener *listener, void *data);
static void xwaylandready(struct wl_listener *listener, void *data);
static struct wl_listener new_xwayland_surface = {.notify = createnotifyx11};
static struct wl_listener xwayland_ready = {.notify = xwaylandready};
static struct wlr_xwayland *xwayland;
#endif

/* configuration, allows nested code to access above variables */
#include "config.h"
#include "burnfont.h"

typedef struct {
	Key key;
	char *argv[4];
	char *cmd;
	char *desktop;
	char *hotkey;
	char *shown;
	char *description;
	char *brief;
	int separator;
	int bound;
	int removed;
} ConfKey;

typedef struct {
	char *desktop, *icon, *tooltip, *right;
	pixman_image_t *img;
} Launcher;

typedef struct {
	char *appid, *title;
	uint32_t tags;
	int isfloating;
	int size;
	int nofocus;
	int ownsize;
	int smallfull;
} ConfRule;

typedef struct {
	char *wallpaper, *mode;
	uint32_t color;
	int smalldown;
} Background;

typedef struct {
	struct wl_list link;
	struct libinput_device *device;
	struct wl_listener destroy;
} PointerDev;

typedef struct {
	struct wlr_keyboard *keyboard;
	struct wl_listener destroy;
	struct wl_listener key;
	struct wl_list link;
	int letters, arrows, controller;
} MemberKb;

typedef struct {
	ConfKey *keys;
	int n;
	Launcher launch[8];
	int nlaunch;
	ConfRule *rules;
	int nrules;
	int layout, nmaster, border, gap, sloppy, showbar, topbar, rate, delay, winsize, tabs;
	int maccel, mnatural, lefthanded, tap, tnatural, dwt, numlock;
	double mfact, mspeed, tspeed, scale;
	char *kblayout, *kbvariant, *kboptions;
	char *title, *footer, *gameres;
	char **padhelp;
	int npadhelp;
	Background *bgs;
	int nbgs;
} Conf;

static Conf conf;
static int bgindex;
static int helpshown, infoicon;
static int swapab;
static void toggleswapab(void);
static struct {
	int sloppy, border, gap, showbar, topbar, rate, delay;
} confdef;
static struct wl_list pointerdevs;
static struct wl_list memberkbs = { &memberkbs, &memberkbs };
static pixman_image_t *wallload(const char *path);
static int confloaded;
static char *helptextbuf, *padhelpbuf, *shorthelpbuf;
static size_t helpfooter;
static int conffd = -1;
static int handheld = -1, lastinput, padwatchfd = -1, npads;
static int monunplugged;
static struct {
	int fd, num;
	struct wl_event_source *src;
} pads[8];
static int onetag;
static struct wl_event_source *onetagtimer;
static void handheldupdate(void);
static void writestate(const char *name, const char *text);
static int onetagupdate(void *data);
static void onetagcheck(void);
static int padbuttons(const char *namepath);
static int padcheck(void);
static void padinit(void);
static void inputseen(int kind);

static int
hasletters(MemberKb *m)
{
	return m->letters && !(m->controller && npads > 0);
}

static int
kbletters(void)
{
	MemberKb *m;
	wl_list_for_each(m, &memberkbs, link)
		if (hasletters(m))
			return 1;
	return 0;
}

static int
havekeypad(void)
{
	MemberKb *m;
	wl_list_for_each(m, &memberkbs, link)
		if (m->arrows && !hasletters(m))
			return 1;
	return 0;
}

static const struct {
	const char *name;
	void (*func)(const Arg *);
	char type;
} confactions[] = {
	{ "close", killclient, 0 },
	{ "fullscreen", togglefullscreen, 0 },
	{ "float", togglefloating, 0 },
	{ "maximize", togglemaximize, 0 },
	{ "zoom", zoom, 0 },
	{ "minimize", minimize, 0 },
	{ "showdesktop", showdesktop, 0 },
	{ "alttab", altab, 'i' },
	{ "focusstack", focusstack, 'i' },
	{ "incnmaster", incnmaster, 'i' },
	{ "mfact", setmfact, 'f' },
	{ "view", view, 't' },
	{ "toggleview", toggleview, 't' },
	{ "toggletagstyle", toggletagstyle, 0 },
	{ "viewstep", viewstep, 'i' },
	{ "tagstep", tagstep, 'i' },
	{ "snap", snapside, 'd' },
	{ "volumestep", volumestep, 'i' },
	{ "tag", tag, 't' },
	{ "toggletag", toggletag, 't' },
	{ "layout", setlayout, 'l' },
	{ "togglelayout", togglelayout, 0 },
	{ "tabs", toggletabs, 0 },
	{ "focusmon", focusmon, 'd' },
	{ "tagmon", tagmon, 'd' },
	{ "next_background", nextbackground, 0 },
	{ "quit", quit, 0 },
};

static void
confunset(Conf *c)
{
	memset(c, 0, sizeof(*c));
	c->layout = c->nmaster = c->border = c->gap = c->sloppy = c->showbar = c->topbar = c->winsize = c->tabs = -1;
	c->rate = c->delay = c->maccel = c->mnatural = c->lefthanded = c->tap = c->tnatural = c->dwt = c->numlock = -1;
	c->mfact = c->mspeed = c->tspeed = NAN;
	c->scale = 0;
}

static void
conffree(Conf *c)
{
	for (int i = 0; i < c->n; i++) {
		free(c->keys[i].cmd);
		free(c->keys[i].desktop);
		free(c->keys[i].hotkey);
		free(c->keys[i].shown);
		free(c->keys[i].description);
	}
	free(c->keys);
	for (int i = 0; i < c->nlaunch; i++) {
		free(c->launch[i].desktop);
		free(c->launch[i].icon);
		free(c->launch[i].tooltip);
		free(c->launch[i].right);
		if (c->launch[i].img)
			pixman_image_unref(c->launch[i].img);
	}
	for (int i = 0; i < c->nrules; i++) {
		free(c->rules[i].appid);
		free(c->rules[i].title);
	}
	free(c->rules);
	free(c->kblayout);
	free(c->kbvariant);
	free(c->kboptions);
	free(c->title);
	free(c->footer);
	free(c->gameres);
	for (int i = 0; i < c->npadhelp; i++)
		free(c->padhelp[i]);
	free(c->padhelp);
	for (int i = 0; i < c->nbgs; i++) {
		free(c->bgs[i].wallpaper);
		free(c->bgs[i].mode);
	}
	free(c->bgs);
	confunset(c);
}

static char *
tomlstr(toml_datum_t t, const char *key)
{
	toml_datum_t d = toml_get(t, key);
	return d.type == TOML_STRING ? strdup(d.u.s) : NULL;
}

static int
ismodel(const char *name)
{
	char model[128] = "";
	int not = name[0] == '!';
	size_t len = strlen(name + not);
	FILE *f = fopen("/proc/device-tree/model", "r");
	if (!f)
		return not;
	if (!fgets(model, sizeof(model), f))
		model[0] = '\0';
	fclose(f);
	if (len && name[not + len - 1] == '*')
		return !strncmp(model, name + not, len - 1) != not;
	return !strcmp(model, name + not) != not;
}

static void
confreplace(char **dst, toml_datum_t t, const char *key)
{
	toml_datum_t d = toml_seek(t, key);
	if (d.type == TOML_STRING) {
		free(*dst);
		*dst = strdup(d.u.s);
	}
}

static void
confint(int *dst, toml_datum_t t, const char *key)
{
	toml_datum_t d = toml_seek(t, key);
	if (d.type == TOML_INT64)
		*dst = (int)d.u.int64;
	else if (d.type == TOML_BOOLEAN)
		*dst = d.u.boolean;
}

static void
confnum(double *dst, toml_datum_t t, const char *key)
{
	toml_datum_t d = toml_seek(t, key);
	if (d.type == TOML_FP64)
		*dst = d.u.fp64;
	else if (d.type == TOML_INT64)
		*dst = (double)d.u.int64;
}

static int
confchoice(int *dst, toml_datum_t t, const char *key, const char *a, const char *b, char *err, size_t errlen)
{
	toml_datum_t d = toml_seek(t, key);
	if (d.type == TOML_UNKNOWN)
		return 1;
	if (d.type == TOML_STRING && (!strcmp(d.u.s, a) || !strcmp(d.u.s, b))) {
		*dst = !strcmp(d.u.s, b);
		return 1;
	}
	snprintf(err, errlen, "line %d: %s must be \"%s\" or \"%s\"", d.lineno, key, a, b);
	return 0;
}

static int
conflayout(int *dst, toml_datum_t t, char *err, size_t errlen)
{
	toml_datum_t d = toml_seek(t, "windows.layout");
	if (d.type == TOML_UNKNOWN)
		return 1;
	if (d.type == TOML_STRING && !strcmp(d.u.s, "auto")) {
		*dst = -1;
		return 1;
	}
	if (d.type == TOML_STRING && (!strcmp(d.u.s, "float") || !strcmp(d.u.s, "tile"))) {
		*dst = !strcmp(d.u.s, "tile");
		return 1;
	}
	snprintf(err, errlen, "line %d: windows.layout must be \"auto\", \"float\" or \"tile\"", d.lineno);
	return 0;
}

static int
confscale(double *dst, toml_datum_t t, const char *key, char *err, size_t errlen)
{
	toml_datum_t d = toml_seek(t, key);
	double v = d.type == TOML_FP64 ? d.u.fp64 : d.type == TOML_INT64 ? (double)d.u.int64 : NAN;
	if (d.type == TOML_UNKNOWN)
		return 1;
	if (d.type == TOML_STRING && !strcmp(d.u.s, "auto")) {
		*dst = 0;
		return 1;
	}
	if (v >= 0.5 && v <= 4) {
		*dst = v;
		return 1;
	}
	snprintf(err, errlen, "line %d: %s must be \"auto\" or a number from 0.5 to 4", d.lineno, key);
	return 0;
}

static int
confhotkey(const char *spec, uint32_t *mod, xkb_keysym_t *sym)
{
	char buf[128], *tok, *save = NULL, *last = NULL;
	snprintf(buf, sizeof(buf), "%s", spec);
	*mod = 0;
	for (tok = strtok_r(buf, "+", &save); tok; tok = strtok_r(NULL, "+", &save)) {
		if (last) {
			if (!strcasecmp(last, "Ctrl") || !strcasecmp(last, "Control"))
				*mod |= WLR_MODIFIER_CTRL;
			else if (!strcasecmp(last, "Alt"))
				*mod |= WLR_MODIFIER_ALT;
			else if (!strcasecmp(last, "Shift"))
				*mod |= WLR_MODIFIER_SHIFT;
			else if (!strcasecmp(last, "Win") || !strcasecmp(last, "Super") || !strcasecmp(last, "Logo"))
				*mod |= WLR_MODIFIER_LOGO;
			else if (!strcasecmp(last, "AltGr"))
				*mod |= WLR_MODIFIER_MOD5;
			else
				return 0;
		}
		last = tok;
	}
	if (!last)
		return 0;
	if (!strcasecmp(last, "Enter"))
		last = "Return";
	else if (!strcasecmp(last, "Esc"))
		last = "Escape";
	else if (!strcasecmp(last, "Del"))
		last = "Delete";
	else if (!strcasecmp(last, "PgUp"))
		last = "Prior";
	else if (!strcasecmp(last, "PgDn"))
		last = "Next";
	if (!(*sym = xkb_keysym_from_name(last, XKB_KEYSYM_NO_FLAGS)))
		*sym = xkb_keysym_from_name(last, XKB_KEYSYM_CASE_INSENSITIVE);
	*sym = xkb_keysym_to_lower(*sym);
	return *sym != XKB_KEY_NoSymbol;
}

static FILE *
opendesktop(const char *name)
{
	const char *dirs = getenv("XDG_DATA_DIRS"), *home = getenv("XDG_DATA_HOME");
	char path[PATH_MAX], list[PATH_MAX * 4];
	FILE *f = NULL;

	if (home && *home)
		snprintf(list, sizeof(list), "%s:%s", home, dirs && *dirs ? dirs : "/usr/local/share:/usr/share");
	else
		snprintf(list, sizeof(list), "%s/.local/share:%s", getenv("HOME") ? getenv("HOME") : "",
				dirs && *dirs ? dirs : "/usr/local/share:/usr/share");
	for (char *save = NULL, *d = strtok_r(list, ":", &save); d && !f; d = strtok_r(NULL, ":", &save)) {
		snprintf(path, sizeof(path), "%s/applications/%s", d, name);
		f = fopen(path, "r");
	}
	return f;
}

static void
spawndesktop(const Arg *arg)
{
	const char *name = arg->v;
	char line[1024], cmd[1024] = "";
	FILE *f = opendesktop(name);
	int section = 0;

	if (!f) {
		snprintf(notice, sizeof(notice), "dwl.toml: %s not found", name);
		drawbars();
		return;
	}
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = '\0';
		if (line[0] == '[')
			section = !strcmp(line, "[Desktop Entry]");
		else if (section && !strncmp(line, "Exec=", 5)) {
			size_t o = 0;
			for (const char *s = line + 5; *s && o + 1 < sizeof(cmd); s++) {
				if (*s == '%' && s[1]) {
					if (s[1] == '%')
						cmd[o++] = '%';
					s++;
				} else {
					cmd[o++] = *s;
				}
			}
			cmd[o] = '\0';
			break;
		}
	}
	fclose(f);
	if (cmd[0])
		spawn(&(Arg){ .v = (const char *[]){ "/bin/sh", "-c", cmd, NULL } });
}

static int
confentry(ConfKey *k, toml_datum_t t, char *err, size_t errlen)
{
	toml_datum_t sep = toml_get(t, "separator"), act = toml_get(t, "action"), arg = toml_get(t, "arg");
	void (*func)(const Arg *) = NULL;
	Arg a = { 0 };
	uint32_t mod = 0;
	xkb_keysym_t sym = XKB_KEY_NoSymbol;

	memset(k, 0, sizeof(*k));
	if (sep.type == TOML_BOOLEAN && sep.u.boolean) {
		k->separator = 1;
		return 1;
	}
	k->hotkey = tomlstr(t, "hotkey");
	k->shown = tomlstr(t, "shown");
	k->description = tomlstr(t, "description");
	k->brief = tomlstr(t, "short");
	k->cmd = tomlstr(t, "run");
	k->desktop = tomlstr(t, "desktop");
	if (k->hotkey && !confhotkey(k->hotkey, &mod, &sym)) {
		snprintf(err, errlen, "line %d: unknown hotkey \"%s\"", t.lineno, k->hotkey);
		return 0;
	}
	if (act.type == TOML_STRING) {
		size_t i;
		for (i = 0; i < LENGTH(confactions) && strcmp(confactions[i].name, act.u.s); i++);
		if (i == LENGTH(confactions)) {
			snprintf(err, errlen, "line %d: unknown action \"%s\"", t.lineno, act.u.s);
			return 0;
		}
		func = confactions[i].func;
		switch (confactions[i].type) {
		case 'i':
			a.i = arg.type == TOML_INT64 ? (int)arg.u.int64 : 1;
			break;
		case 'u':
			a.ui = arg.type == TOML_INT64 ? (uint32_t)arg.u.int64 : 1;
			break;
		case 'f':
			a.f = arg.type == TOML_FP64 ? (float)arg.u.fp64 : arg.type == TOML_INT64 ? (float)arg.u.int64 : 0.05f;
			break;
		case 't':
			if (arg.type == TOML_INT64)
				a.ui = arg.u.int64 <= 0 ? ~0u : 1u << (arg.u.int64 - 1);
			break;
		case 'l':
			if (arg.type == TOML_STRING)
				a.v = !strcmp(arg.u.s, "float") ? &layouts[0] : &layouts[LENGTH(layouts) - 1];
			break;
		case 'd':
			a.i = arg.type != TOML_STRING ? WLR_DIRECTION_RIGHT : !strcmp(arg.u.s, "left") ? WLR_DIRECTION_LEFT
				: !strcmp(arg.u.s, "up") ? WLR_DIRECTION_UP : !strcmp(arg.u.s, "down") ? WLR_DIRECTION_DOWN : WLR_DIRECTION_RIGHT;
			break;
		}
	} else if (k->cmd && *k->cmd) {
		func = spawn;
		k->argv[0] = "/bin/sh";
		k->argv[1] = "-c";
		k->argv[2] = k->cmd;
		a.v = k->argv;
	} else if (k->desktop && *k->desktop) {
		func = spawndesktop;
		a.v = k->desktop;
	}
	if (k->hotkey) {
		k->bound = func != NULL;
		k->removed = func == NULL;
		memcpy(&k->key, &(Key){ mod, sym, func, a }, sizeof(Key));
	} else if (func) {
		snprintf(err, errlen, "line %d: an entry with an action needs a hotkey", t.lineno);
		return 0;
	}
	return 1;
}

static int
confsame(const ConfKey *a, const ConfKey *b)
{
	if (a->hotkey && b->hotkey)
		return a->key.mod == b->key.mod && a->key.keysym == b->key.keysym;
	if (!a->hotkey && !b->hotkey && a->shown && b->shown)
		return !strcmp(a->shown, b->shown);
	return 0;
}

static int
confparse(Conf *c, const char *path, char *err, size_t errlen)
{
	toml_result_t r;
	toml_datum_t list;
	FILE *f;

	if (!(f = fopen(path, "r")))
		return 1;
	r = toml_parse_file_named(f, path);
	fclose(f);
	if (!r.ok) {
		snprintf(err, errlen, "%s", r.errmsg);
		toml_free(r);
		return 0;
	}
	confreplace(&c->title, r.toptab, "title");
	confreplace(&c->footer, r.toptab, "help_footer");
	confreplace(&c->gameres, r.toptab, "windows.game_resolution");
	list = toml_get(r.toptab, "background");
	if (list.type == TOML_ARRAY) {
		for (int i = 0; i < c->nbgs; i++) {
			free(c->bgs[i].wallpaper);
			free(c->bgs[i].mode);
		}
		free(c->bgs);
		c->bgs = NULL;
		c->nbgs = 0;
		for (int i = 0; i < list.u.arr.size; i++) {
			toml_datum_t t = list.u.arr.elem[i], col;
			Background *b;
			if (t.type != TOML_TABLE)
				continue;
			c->bgs = realloc(c->bgs, (c->nbgs + 1) * sizeof(*c->bgs));
			b = &c->bgs[c->nbgs++];
			b->wallpaper = tomlstr(t, "wallpaper");
			b->mode = tomlstr(t, "mode");
			col = toml_get(t, "small_screen_down");
			b->smalldown = col.type == TOML_INT64 ? (int)col.u.int64 : 0;
			col = toml_get(t, "color");
			b->color = col.type == TOML_STRING ? (uint32_t)strtoul(col.u.s + (col.u.s[0] == '#'), NULL, 16) & 0xffffff
				: (uint32_t)(rootcolor[0] * 255) << 16 | (uint32_t)(rootcolor[1] * 255) << 8 | (uint32_t)(rootcolor[2] * 255);
		}
	}
	if (!conflayout(&c->layout, r.toptab, err, errlen)
			|| !confchoice(&c->topbar, r.toptab, "bar.position", "bottom", "top", err, errlen)
			|| !confscale(&c->scale, r.toptab, "display.scale", err, errlen)) {
		toml_free(r);
		return 0;
	}
	confnum(&c->mfact, r.toptab, "windows.master_size");
	confint(&c->nmaster, r.toptab, "windows.master_count");
	confint(&c->border, r.toptab, "windows.border");
	confint(&c->gap, r.toptab, "windows.gap");
	confint(&c->winsize, r.toptab, "windows.window_size");
	confint(&c->sloppy, r.toptab, "windows.focus_follows_mouse");
	confint(&c->tabs, r.toptab, "windows.tabs");
	confint(&c->showbar, r.toptab, "bar.show");
	confreplace(&c->kblayout, r.toptab, "keyboard.layout");
	confreplace(&c->kbvariant, r.toptab, "keyboard.variant");
	confreplace(&c->kboptions, r.toptab, "keyboard.options");
	confint(&c->rate, r.toptab, "keyboard.repeat_rate");
	confint(&c->delay, r.toptab, "keyboard.repeat_delay");
	confint(&c->numlock, r.toptab, "keyboard.numlock");
	confnum(&c->mspeed, r.toptab, "mouse.speed");
	confint(&c->maccel, r.toptab, "mouse.acceleration");
	confint(&c->mnatural, r.toptab, "mouse.natural_scrolling");
	confint(&c->lefthanded, r.toptab, "mouse.left_handed");
	confnum(&c->tspeed, r.toptab, "touchpad.speed");
	confint(&c->tap, r.toptab, "touchpad.tap_to_click");
	confint(&c->tnatural, r.toptab, "touchpad.natural_scrolling");
	confint(&c->dwt, r.toptab, "touchpad.disable_while_typing");
	list = toml_get(r.toptab, "rule");
	for (int i = 0; list.type == TOML_ARRAY && i < list.u.arr.size; i++) {
		toml_datum_t t = list.u.arr.elem[i], fl, dk, sz, fo, os, sf;
		ConfRule *nr;
		if (t.type != TOML_TABLE)
			continue;
		c->rules = realloc(c->rules, (c->nrules + 1) * sizeof(*c->rules));
		nr = &c->rules[c->nrules++];
		nr->appid = tomlstr(t, "app_id");
		nr->title = tomlstr(t, "title");
		fl = toml_get(t, "float");
		dk = toml_get(t, "desktop");
		sz = toml_get(t, "size");
		fo = toml_get(t, "focus");
		os = toml_get(t, "own_size");
		nr->ownsize = os.type == TOML_BOOLEAN && os.u.boolean;
		sf = toml_get(t, "small_screen_fullscreen");
		nr->smallfull = sf.type == TOML_BOOLEAN && sf.u.boolean;
		nr->nofocus = fo.type == TOML_BOOLEAN && !fo.u.boolean;
		nr->isfloating = fl.type == TOML_BOOLEAN ? fl.u.boolean : 0;
		nr->tags = dk.type == TOML_INT64 && dk.u.int64 > 0 ? 1u << (dk.u.int64 - 1) : 0;
		nr->size = sz.type == TOML_INT64 && sz.u.int64 > 0 && sz.u.int64 <= 100 ? (int)sz.u.int64 : 0;
	}
	list = toml_get(r.toptab, "launcher");
	if (list.type == TOML_ARRAY) {
		for (int i = 0; i < c->nlaunch; i++) {
			free(c->launch[i].desktop);
			free(c->launch[i].icon);
			free(c->launch[i].tooltip);
			free(c->launch[i].right);
		}
		c->nlaunch = 0;
		for (int i = 0; i < list.u.arr.size; i++) {
			toml_datum_t t = list.u.arr.elem[i];
			char *desktop = t.type == TOML_TABLE ? tomlstr(t, "desktop") : NULL;
			if (!desktop) {
				snprintf(err, errlen, "line %d: a [[launcher]] needs a desktop file", t.lineno);
				toml_free(r);
				return 0;
			}
			FILE *df = c->nlaunch < (int)LENGTH(c->launch) ? opendesktop(desktop) : NULL;
			if (!df) {
				free(desktop);
				continue;
			}
			fclose(df);
			c->launch[c->nlaunch].desktop = desktop;
			c->launch[c->nlaunch].tooltip = tomlstr(t, "tooltip");
			c->launch[c->nlaunch].right = tomlstr(t, "right");
			c->launch[c->nlaunch++].icon = tomlstr(t, "icon");
		}
	}
	list = toml_get(r.toptab, "pad");
	if (list.type == TOML_ARRAY) {
		for (int i = 0; i < c->npadhelp; i++)
			free(c->padhelp[i]);
		free(c->padhelp);
		c->padhelp = NULL;
		c->npadhelp = 0;
		for (int i = 0; i < list.u.arr.size; i++) {
			toml_datum_t t = list.u.arr.elem[i], sep;
			char *button, *desc, *line = NULL, *model;
			if (t.type != TOML_TABLE)
				continue;
			if ((model = tomlstr(t, "model"))) {
				int other = !ismodel(model);
				free(model);
				if (other)
					continue;
			}
			sep = toml_get(t, "separator");
			button = tomlstr(t, "button");
			desc = tomlstr(t, "description");
			if (sep.type == TOML_BOOLEAN && sep.u.boolean)
				line = strdup("");
			else if (button && desc && asprintf(&line, "%s\t%s", button, desc) < 0)
				line = NULL;
			free(button);
			free(desc);
			if (!line)
				continue;
			c->padhelp = realloc(c->padhelp, (c->npadhelp + 1) * sizeof(*c->padhelp));
			c->padhelp[c->npadhelp++] = line;
		}
	}
	list = toml_get(r.toptab, "key");
	for (int i = 0; list.type == TOML_ARRAY && i < list.u.arr.size; i++) {
		ConfKey k;
		int j;
		if (list.u.arr.elem[i].type != TOML_TABLE || !confentry(&k, list.u.arr.elem[i], err, errlen)) {
			if (!err[0])
				snprintf(err, errlen, "line %d: [[key]] must be a table", list.u.arr.elem[i].lineno);
			toml_free(r);
			return 0;
		}
		for (j = 0; !k.separator && j < c->n && !(!c->keys[j].removed && confsame(&c->keys[j], &k)); j++);
		if (!k.separator && j < c->n) {
			ConfKey *old = &c->keys[j];
			free(old->cmd);
			free(old->desktop);
			free(old->hotkey);
			free(old->shown);
			free(old->description);
			free(old->brief);
			memcpy(old, &k, sizeof(k));
			if (!k.hotkey && (!k.description || !*k.description))
				old->removed = 1;
			continue;
		}
		c->keys = realloc(c->keys, (c->n + 1) * sizeof(*c->keys));
		memcpy(&c->keys[c->n++], &k, sizeof(k));
	}
	toml_free(r);
	return 1;
}

static void
confhelp(void)
{
	size_t len = 0, cap = 4096;
	int described = 0, gap = 0;
	char *b = malloc(cap);

	size_t titlelen = 0;

	free(helptextbuf);
	helptextbuf = NULL;
	free(padhelpbuf);
	padhelpbuf = NULL;
	free(shorthelpbuf);
	shorthelpbuf = NULL;
	if (!b)
		return;
	b[0] = '\0';
#define APPEND(...) do { \
		int need = snprintf(NULL, 0, __VA_ARGS__); \
		while (len + need + 1 > cap) \
			b = realloc(b, cap *= 2); \
		len += sprintf(b + len, __VA_ARGS__); \
	} while (0)
	if (conf.title) {
		char ver[64] = "", line[128];
		const char *v = strstr(conf.title, "%v");
		FILE *f;
		if (v && (f = fopen("/etc/os-release", "r"))) {
			while (fgets(line, sizeof(line), f))
				if (sscanf(line, "VERSION=\"%63[^\"]\"", ver) == 1 || sscanf(line, "VERSION=%63s", ver) == 1)
					break;
			fclose(f);
		}
		if (v) {
			int pre = (int)(v - conf.title);
			while (!ver[0] && pre > 0 && conf.title[pre - 1] == ' ')
				pre--;
			APPEND("%.*s%s%s\n", pre, conf.title, ver[0] ? ver : "", v + 2);
		} else {
			APPEND("%s\n", conf.title);
		}
	}
	titlelen = len;
	if (conf.npadhelp) {
		size_t need = titlelen + 1;
		for (int i = 0; i < conf.npadhelp; i++)
			need += strlen(conf.padhelp[i]) + 1;
		if ((padhelpbuf = malloc(need))) {
			char *p = padhelpbuf + titlelen;
			memcpy(padhelpbuf, b, titlelen);
			for (int i = 0; i < conf.npadhelp; i++)
				p += sprintf(p, "%s\n", conf.padhelp[i]);
		}
	}
	for (int i = 0; i < conf.n; i++) {
		ConfKey *k = &conf.keys[i];
		gap |= k->separator;
		if (!k->removed && k->brief && *k->brief) {
			if (gap)
				APPEND("\n");
			gap = 0;
			APPEND("%s\t%s\n", k->shown ? k->shown : k->hotkey ? k->hotkey : "", k->brief);
			described = 1;
		}
	}
	if (described)
		shorthelpbuf = strdup(b);
	described = 0;
	len = titlelen;
	b[len] = '\0';
	for (int i = 0; i < conf.n; i++) {
		ConfKey *k = &conf.keys[i];
		if (k->removed)
			continue;
		if (k->separator)
			APPEND("\n");
		else if (k->description && *k->description) {
			APPEND("%s\t%s\n", k->shown ? k->shown : k->hotkey ? k->hotkey : "", k->description);
			described = 1;
		}
	}
	helpfooter = len;
	if (conf.footer)
		APPEND("%s%s", conf.footer, len && conf.footer[0] && conf.footer[strlen(conf.footer) - 1] != '\n' ? "\n" : "");
#undef APPEND
	if (described)
		helptextbuf = b;
	else
		free(b);
}

static void
statefile(char *path, size_t len, const char *name)
{
	const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	if (state && *state)
		snprintf(path, len, "%s/tinyhat/%s", state, name);
	else
		snprintf(path, len, "%s/.local/state/tinyhat/%s", home ? home : "", name);
}

static void
bgstate(char *path, size_t len)
{
	statefile(path, len, "background");
}

static void
statewrite(const char *name, int value)
{
	char path[PATH_MAX], dir[PATH_MAX];
	FILE *f;
	statefile(path, sizeof(path), name);
	snprintf(dir, sizeof(dir), "%s", path);
	for (char *s = dir + 1; (s = strchr(s, '/')); s++) {
		*s = '\0';
		mkdir(dir, 0755);
		*s = '/';
	}
	if ((f = fopen(path, "w"))) {
		fprintf(f, "%d\n", value);
		fclose(f);
	}
}

static int
stateread(const char *name, int fallback)
{
	char path[PATH_MAX];
	FILE *f;
	int value;
	statefile(path, sizeof(path), name);
	if (!(f = fopen(path, "r")))
		return fallback;
	if (fscanf(f, "%d", &value) != 1)
		value = fallback;
	fclose(f);
	return value;
}

static int
nohelppath(char *path, size_t len)
{
	const char *home = getenv("HOME"), *config = getenv("XDG_CONFIG_HOME");
	if (config && *config == '/')
		snprintf(path, len, "%s/tinyhat/no-first-help", config);
	else if (home && *home)
		snprintf(path, len, "%s/.config/tinyhat/no-first-help", home);
	else
		return 0;
	return 1;
}

static int
firsthelp(void)
{
	char path[PATH_MAX];
	return nohelppath(path, sizeof(path)) && access(path, F_OK);
}

static void
bgapply(void)
{
	Background *b;
	helpshown = stateread("hotkey-overview", 1);
	snprintf(helppath, sizeof(helppath), "%s", helpshown ? "on" : "");
	if (!conf.nbgs)
		return;
	bgindex = (bgindex % conf.nbgs + conf.nbgs) % conf.nbgs;
	b = &conf.bgs[bgindex];
	wallrgb = b->color;
	wallsmalldown = b->smalldown;
	if (b->wallpaper && *b->wallpaper) {
		snprintf(wallmode, sizeof(wallmode), "%s", b->mode && *b->mode ? b->mode : "fill");
		snprintf(wallpath, sizeof(wallpath), "%s", b->wallpaper);
	} else {
		wallmode[0] = wallpath[0] = '\0';
	}
}

static void
togglehotkeys(void)
{
	statewrite("hotkey-overview", !helpshown);
	bgapply();
	wallupdate();
	drawbars();
}

static void
padhelpoffer(void)
{
	if (handheld <= 0 || helpshown || !padhelpbuf || stateread("pad-help-offered", 0))
		return;
	statewrite("pad-help-offered", 1);
	togglehotkeys();
}

static int
doodlereset(void)
{
	if (!doodle.active && !doodle.count && !doodle.node)
		return 0;
	doodle.active = 0;
	doodlestop();
	if (doodle.shapetimer)
		wl_event_source_timer_update(doodle.shapetimer, 0);
	doodle.shapepending = 0;
	doodle.count = 0;
	doodle.huecycle = 0;
	doodle.pixel = 0;
	doodle.rainbow = 0;
	return 1;
}

static void
rootright(const Arg *arg)
{
	if (doodlereset())
		return;
	nextbackground(arg);
}

static void
nextbackground(const Arg *arg)
{
	doodle.count = 0;
	doodle.huecycle = 0;
	doodle.pixel = 0;
	doodle.rainbow = 0;
	if (!conf.nbgs)
		return;
	bgindex++;
	bgapply();
	statewrite("background", bgindex);
	wallupdate();
}

static void
confpath(char *path, size_t len, const char *rel)
{
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && *xdg)
		snprintf(path, len, "%s%s", xdg, rel);
	else
		snprintf(path, len, "%s/.config%s", home ? home : "", rel);
}

static int
confkeymap(struct xkb_rule_names *names, char *buf, size_t len)
{
	char path[PATH_MAX], user[PATH_MAX], *variant;
	struct stat kst, ust;
	FILE *f;

	*names = xkb_rules;
	if (conf.kblayout && *conf.kblayout)
		names->layout = conf.kblayout;
	if (conf.kbvariant && *conf.kbvariant)
		names->variant = conf.kbvariant;
	if (conf.kboptions && *conf.kboptions)
		names->options = conf.kboptions;
	confpath(path, sizeof(path), "/tinyhat/keyboard");
	confpath(user, sizeof(user), "/tinyhat/dwl.toml");
	if (stat(path, &kst) || (conf.kblayout && *conf.kblayout && !stat(user, &ust) && ust.st_mtime > kst.st_mtime) || !(f = fopen(path, "r")))
		return 0;
	if (!fgets(buf, (int)len, f))
		buf[0] = '\0';
	fclose(f);
	buf[strcspn(buf, "\r\n")] = '\0';
	if (!buf[0])
		return 0;
	names->variant = NULL;
	if ((variant = strchr(buf, ' '))) {
		*variant++ = '\0';
		names->variant = variant;
	}
	names->layout = buf;
	return 1;
}

static void
exportkeymap(const struct xkb_rule_names *names)
{
	if (names->layout && *names->layout)
		setenv("XKB_DEFAULT_LAYOUT", names->layout, 1);
	else
		unsetenv("XKB_DEFAULT_LAYOUT");
	if (names->variant && *names->variant)
		setenv("XKB_DEFAULT_VARIANT", names->variant, 1);
	else
		unsetenv("XKB_DEFAULT_VARIANT");
}

static void
configpointer(struct libinput_device *device)
{
	int touchpad = libinput_device_config_tap_get_finger_count(device) > 0;
	int natural = touchpad ? (conf.tnatural >= 0 ? conf.tnatural : natural_scrolling)
		: (conf.mnatural >= 0 ? conf.mnatural : natural_scrolling);
	double speed = touchpad ? (isnan(conf.tspeed) ? accel_speed : conf.tspeed)
		: (isnan(conf.mspeed) ? accel_speed : conf.mspeed);
	enum libinput_config_accel_profile profile = !touchpad && conf.maccel >= 0
		? (conf.maccel ? LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE : LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT) : accel_profile;

	if (touchpad) {
		libinput_device_config_tap_set_enabled(device, conf.tap >= 0 ? conf.tap : tap_to_click);
		libinput_device_config_tap_set_drag_enabled(device, tap_and_drag);
		libinput_device_config_tap_set_drag_lock_enabled(device, drag_lock);
		libinput_device_config_tap_set_button_map(device, button_map);
	}
	if (libinput_device_config_scroll_has_natural_scroll(device))
		libinput_device_config_scroll_set_natural_scroll_enabled(device, natural);
	if (libinput_device_config_dwt_is_available(device))
		libinput_device_config_dwt_set_enabled(device, conf.dwt >= 0 ? conf.dwt : disable_while_typing);
	if (libinput_device_config_left_handed_is_available(device))
		libinput_device_config_left_handed_set(device, conf.lefthanded >= 0 ? conf.lefthanded : left_handed);
	if (libinput_device_config_middle_emulation_is_available(device))
		libinput_device_config_middle_emulation_set_enabled(device, middle_button_emulation);
	if (libinput_device_config_scroll_get_methods(device) != LIBINPUT_CONFIG_SCROLL_NO_SCROLL)
		libinput_device_config_scroll_set_method(device, scroll_method);
	if (libinput_device_config_click_get_methods(device) != LIBINPUT_CONFIG_CLICK_METHOD_NONE)
		libinput_device_config_click_set_method(device, click_method);
	if (libinput_device_config_send_events_get_modes(device))
		libinput_device_config_send_events_set_mode(device, send_events_mode);
	if (libinput_device_config_accel_is_available(device)) {
		libinput_device_config_accel_set_profile(device, profile);
		libinput_device_config_accel_set_speed(device, MAX(-1.0, MIN(1.0, speed)));
	}
}

static void
confmon(Monitor *m)
{
	m->layoutchosen = 0;
	autolayout(m);
	if (conf.layout >= 0) {
		m->lt[0] = &layouts[conf.layout ? LENGTH(layouts) - 1 : 0];
		m->lt[1] = &layouts[conf.layout ? 0 : LENGTH(layouts) - 1];
		m->sellt = 0;
		strncpy(m->ltsymbol, m->lt[0]->symbol, sizeof(m->ltsymbol) - 1);
	}
	if (!isnan(conf.mfact))
		m->mfact = (float)MAX(0.05, MIN(0.95, conf.mfact));
	if (conf.nmaster >= 0)
		m->nmaster = conf.nmaster;
}

static double
physdpi(struct wlr_output *o, int w, int h)
{
	double pw = o->phys_width, ph = o->phys_height;
	if (w <= 0 || h <= 0 || pw < 50 || ph < 50 || pw > 1500 || ph > 1500
			|| (pw == 160 && (ph == 90 || ph == 100))
			|| fabs(log(pw / ph * h / w)) > 0.25)
		return 0;
	return hypot(w, h) * 25.4 / hypot(pw, ph);
}

static float
monscale(Monitor *m, int w, int h)
{
	if (conf.scale > 0)
		return (float)conf.scale;
	if (m->rulescale > 0)
		return m->rulescale;
	return physdpi(m->wlr_output, w, h) >= 170 && MAX(w, h) / 2 >= 1024 && MIN(w, h) / 2 >= 600 ? 2 : 1;
}

static void
monrescale(Monitor *m)
{
	struct wlr_output_state state;
	float s = monscale(m, m->wlr_output->width, m->wlr_output->height);
	if (!m->wlr_output->enabled || s == m->wlr_output->scale)
		return;
	wlr_output_state_init(&state);
	wlr_output_state_set_scale(&state, s);
	if (!wlr_output_commit_state(m->wlr_output, &state))
		wlr_log(WLR_ERROR, "could not set scale %.2f on %s", s, m->wlr_output->name);
	wlr_output_state_finish(&state);
}

static void
confsettings(const Conf *old)
{
	unsigned int oldborder = borderpx;
	int barchanged, winchanged, kbchanged;
	Monitor *m;
	Client *c;
	PointerDev *p;

	sloppyfocus = conf.sloppy >= 0 ? conf.sloppy : confdef.sloppy;
	borderpx = conf.border >= 0 ? (unsigned int)conf.border : (unsigned int)confdef.border;
	gappx = conf.gap >= 0 ? (unsigned int)conf.gap : (unsigned int)confdef.gap;
	barchanged = showbar != (conf.showbar >= 0 ? conf.showbar : confdef.showbar)
		|| topbar != (conf.topbar >= 0 ? conf.topbar : confdef.topbar);
	showbar = !oneprogram && (conf.showbar >= 0 ? conf.showbar : confdef.showbar);
	topbar = conf.topbar >= 0 ? conf.topbar : confdef.topbar;
	kbchanged = repeat_rate != (conf.rate >= 0 ? conf.rate : confdef.rate)
		|| repeat_delay != (conf.delay >= 0 ? conf.delay : confdef.delay);
	repeat_rate = conf.rate >= 0 ? conf.rate : confdef.rate;
	repeat_delay = conf.delay >= 0 ? conf.delay : confdef.delay;
	if (!kb_group) {
		wintabs = conf.tabs > 0;
		return;
	}
	if (old->tabs != conf.tabs)
		settabs(conf.tabs > 0);
	if (old->scale != conf.scale) {
		wl_list_for_each(m, &mons, link)
			monrescale(m);
		updatemons(NULL, NULL);
	}
	winchanged = old->layout != conf.layout || old->nmaster != conf.nmaster
		|| (isnan(old->mfact) ? !isnan(conf.mfact) : old->mfact != conf.mfact);
	wl_list_for_each(m, &mons, link) {
		if (winchanged)
			confmon(m);
		if (barchanged)
			wlr_scene_node_set_enabled(&m->scene_buffer->node, m->wlr_output->enabled ? showbar : 0);
	}
	if (oldborder != borderpx)
		wl_list_for_each(c, &clients, link)
			if (c->bw == oldborder)
				c->bw = borderpx;
	wl_list_for_each(m, &mons, link) {
		arrangelayers(m);
		arrange(m);
	}
	if (kbchanged)
		wlr_keyboard_set_repeat_info(&kb_group->wlr_group->keyboard, repeat_rate, repeat_delay);
	reloadkeymap(0, NULL);
	wl_list_for_each(p, &pointerdevs, link)
		configpointer(p->device);
}

static void
destroypointerdev(struct wl_listener *listener, void *data)
{
	PointerDev *p = wl_container_of(listener, p, destroy);
	wl_list_remove(&p->link);
	wl_list_remove(&p->destroy.link);
	free(p);
	handheldupdate();
}

static void
confload(int applywall)
{
	char user[PATH_MAX], local[PATH_MAX], err[256] = "";
	const char *bad = NULL, *runtime = getenv("XDG_RUNTIME_DIR");
	Conf c, old;
	int sys, usr, loc;

	confunset(&c);
	confpath(user, sizeof(user), "/tinyhat/dwl.toml");
	snprintf(local, sizeof local, "%s/tinyhat/dwl-local.toml", runtime && *runtime ? runtime : "/tmp");
	sys = !access(SYSCONFDIR "/tinyhat/dwl.toml", F_OK);
	usr = !access(user, F_OK);
	loc = !access(local, F_OK);
	if ((sys && !confparse(&c, SYSCONFDIR "/tinyhat/dwl.toml", err, sizeof(err)) && (bad = SYSCONFDIR "/tinyhat/dwl.toml"))
			|| (usr && !confparse(&c, user, err, sizeof(err)) && (bad = user))
			|| (loc && !confparse(&c, local, err, sizeof(err)) && (bad = local))) {
		const char *home = getenv("HOME");
		size_t hl = home ? strlen(home) : 0;
		conffree(&c);
		if (hl && !strncmp(bad, home, hl) && bad[hl] == '/')
			snprintf(notice, sizeof(notice), "~%s: %s", bad + hl, err);
		else
			snprintf(notice, sizeof(notice), "%s: %s", bad, err);
		if (event_loop)
			drawbars();
		else
			fprintf(stderr, "%s\n", notice);
		return;
	}
	old = conf;
	conf = c;
	confloaded = sys || usr || loc;
	confsettings(&old);
	conffree(&old);
	for (int i = 0; i < conf.n; i++)
		if (conf.keys[i].cmd && conf.keys[i].key.func == spawn)
			memcpy(&conf.keys[i].key, &(Key){ conf.keys[i].key.mod, conf.keys[i].key.keysym, spawn,
					{ .v = (conf.keys[i].argv[0] = "/bin/sh", conf.keys[i].argv[1] = "-c",
						conf.keys[i].argv[2] = conf.keys[i].cmd, conf.keys[i].argv[3] = NULL, conf.keys[i].argv) } },
					sizeof(Key));
	for (int i = 0; i < conf.nlaunch; i++)
		if (conf.launch[i].icon && conf.launch[i].icon[0] == '/')
			conf.launch[i].img = wallload(conf.launch[i].icon);
	confhelp();
	if (strstr(notice, "dwl.toml: "))
		notice[0] = '\0';
	if (applywall)
		bgapply();
}

static void
confwatch(void)
{
	char dir[PATH_MAX];
	if (conffd < 0)
		return;
	inotify_add_watch(conffd, SYSCONFDIR "/tinyhat", IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE | IN_CREATE);
	confpath(dir, sizeof(dir), "");
	inotify_add_watch(conffd, dir, IN_CREATE | IN_MOVED_TO | IN_ONLYDIR);
	confpath(dir, sizeof(dir), "/tinyhat");
	inotify_add_watch(conffd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE | IN_CREATE | IN_ONLYDIR);
}

static int
confin(int fd, unsigned int mask, void *data)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	ssize_t n;
	int reload = 0, relayout = 0;

	while ((n = read(fd, buf, sizeof(buf))) > 0) {
		for (char *p = buf; p < buf + n; p += sizeof(struct inotify_event) + ((struct inotify_event *)p)->len) {
			struct inotify_event *e = (struct inotify_event *)p;
			if (e->len && (!strcmp(e->name, "dwl.toml") || !strcmp(e->name, "tinyhat")))
				reload = 1;
			if (e->len && !strcmp(e->name, "no-first-help"))
				drawbars();
			if (e->len && !strcmp(e->name, "letterbox"))
				relayout = 1;
		}
	}
	if (reload) {
		confwatch();
		confload(1);
		wallupdate();
		drawbars();
	}
	if (relayout)
		updatemons(NULL, NULL);
	return 0;
}

static void
confinit(void)
{
	char path[PATH_MAX];
	FILE *f;

	confunset(&conf);
	wl_list_init(&pointerdevs);
	confdef.sloppy = sloppyfocus;
	confdef.border = (int)borderpx;
	confdef.gap = (int)gappx;
	confdef.showbar = showbar;
	confdef.topbar = topbar;
	confdef.rate = repeat_rate;
	confdef.delay = repeat_delay;
	infoicon = stateread("info-icon", 1);
	swapab = stateread("swap-ab", 0);
	if ((hatload = stateread("hat-load", 0)))
		loadtick(NULL);
	bgstate(path, sizeof(path));
	if ((f = fopen(path, "r"))) {
		if (fscanf(f, "%d", &bgindex) != 1)
			bgindex = 0;
		fclose(f);
	}
	if ((conffd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) >= 0) {
		confwatch();
		wl_event_loop_add_fd(event_loop, conffd, WL_EVENT_READABLE, confin, NULL);
	}
	confload(1);
	padinit();
}

static void
inputseen(int kind)
{
	if (lastinput == kind)
		return;
	lastinput = kind;
	handheldupdate();
}

static void
writestate(const char *name, const char *text)
{
	char dir[PATH_MAX - 64], path[PATH_MAX], tmp[PATH_MAX];
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	FILE *f;

	if (!runtime || snprintf(dir, sizeof(dir), "%s/tinyhat", runtime) >= (int)sizeof(dir) - 8)
		return;
	mkdir(dir, 0700);
	strcat(dir, "/state");
	mkdir(dir, 0700);
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	snprintf(tmp, sizeof(tmp), "%s/.%s", dir, name);
	if (!(f = fopen(tmp, "w")))
		return;
	fputs(text, f);
	if (fclose(f) || rename(tmp, path))
		unlink(tmp);
}

static void
handheldupdate(void)
{
	static int letters = -1;
	int k = kbletters(), h = (npads > 0 || havekeypad() || (!k && wl_list_empty(&pointerdevs))) && lastinput != 1;

	if (k != letters) {
		letters = k;
		writestate("keyboard", k ? "1\n" : "0\n");
		onetagcheck();
	}
	if (h == handheld)
		return;
	handheld = h;
	writestate("gamepad", h ? "1\n" : "0\n");
	if (helppath[0] && padhelpbuf)
		wallupdate();
}

static int
onetagupdate(void *data)
{
	Monitor *m;
	int one = !kbletters();

	if (one == onetag)
		return 0;
	onetag = one;
	wl_list_for_each(m, &mons, link) {
		if (one) {
			m->manytags = m->tagset[m->seltags];
			m->tagset[m->seltags] = TAGMASK;
		} else {
			m->tagset[m->seltags] = m->manytags;
		}
	}
	if (!selmon)
		return 0;
	focusclient(focustop(selmon), 1);
	wl_list_for_each(m, &mons, link)
		arrange(m);
	drawbars();
	return 0;
}

static void
onetagcheck(void)
{
	if (!onetagtimer)
		onetagtimer = wl_event_loop_add_timer(event_loop, onetagupdate, NULL);
	if (onetagtimer)
		wl_event_source_timer_update(onetagtimer, kbletters() ? 0 : 3000);
	if (kbletters())
		onetagupdate(NULL);
}

static void hotkeypad(void);

static void
padclose(int i)
{
	wl_event_source_remove(pads[i].src);
	close(pads[i].fd);
	pads[i] = pads[--npads];
}

static int
padread(int fd, unsigned int mask, void *data)
{
	struct js_event e[16];
	ssize_t n;
	int i, pressed = 0, button = 0;

	for (i = 0; i < npads && pads[i].fd != fd; i++);
	while ((n = read(fd, e, sizeof(e))) > 0)
		for (size_t j = 0; j < (size_t)n / sizeof(e[0]); j++)
			if (!(e[j].type & JS_EVENT_INIT) && ((e[j].type & JS_EVENT_BUTTON && e[j].value)
					|| (e[j].type & JS_EVENT_AXIS && abs(e[j].value) > 24000))) {
				pressed = 1;
				button |= !!(e[j].type & JS_EVENT_BUTTON);
			}
	if (i < npads && ((n < 0 && errno != EAGAIN) || n == 0 || mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR))) {
		padclose(i);
		handheldupdate();
		return 0;
	}
	if (pressed)
		inputseen(2);
	if (button)
		hotkeypad();
	return 0;
}

static void
padscan(void)
{
	glob_t g;
	if (glob("/dev/input/js*", 0, NULL, &g))
		return;
	for (size_t k = 0; k < g.gl_pathc && npads < (int)LENGTH(pads); k++) {
		char sys[PATH_MAX];
		int num = atoi(g.gl_pathv[k] + strlen("/dev/input/js")), fd, i;
		for (i = 0; i < npads && pads[i].num != num; i++);
		snprintf(sys, sizeof(sys), "/sys/class/input/js%d/device/name", num);
		if (i < npads || !padbuttons(sys))
			continue;
		if ((fd = open(g.gl_pathv[k], O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0)
			continue;
		pads[npads].fd = fd;
		pads[npads].num = num;
		pads[npads++].src = wl_event_loop_add_fd(event_loop, fd, WL_EVENT_READABLE, padread, NULL);
	}
	globfree(&g);
}

static int
padwatch(int fd, unsigned int mask, void *data)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	static int shown = -1;
	int pad;

	while (read(fd, buf, sizeof(buf)) > 0);
	padscan();
	handheldupdate();
	if ((pad = padcheck()) != shown) {
		shown = pad;
		drawbars();
	}
	return 0;
}

static int
midiwatch(int fd, unsigned int mask, void *data)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	ssize_t n;

	while ((n = read(fd, buf, sizeof(buf))) > 0)
		for (char *p = buf; p < buf + n; p += sizeof(struct inotify_event) + ((struct inotify_event *)p)->len) {
			struct inotify_event *e = (struct inotify_event *)p;
			Client *c = focustop(selmon);
			if (e->len && !strncmp(e->name, "midiC", 5) && strstr(e->name, "D0") && !oneprogram && !(c && c->isfullscreen))
				spawn(&(Arg){.v = (const char *[]){ "tinyhat-midi", e->name, NULL }});
		}
	return 0;
}

static void
padinit(void)
{
	int midifd;

	if ((midifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) >= 0) {
		inotify_add_watch(midifd, "/dev/snd", IN_CREATE);
		wl_event_loop_add_fd(event_loop, midifd, WL_EVENT_READABLE, midiwatch, NULL);
	}
	if ((padwatchfd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) >= 0) {
		inotify_add_watch(padwatchfd, "/dev/input", IN_CREATE | IN_ATTRIB | IN_DELETE);
		wl_event_loop_add_fd(event_loop, padwatchfd, WL_EVENT_READABLE, padwatch, NULL);
	}
	padscan();
	handheldupdate();
	onetagupdate(NULL);
}

/* attempt to encapsulate suck into one file */
#include "client.h"

#include "ime.h"

/* function implementations */
void
applybounds(Client *c, struct wlr_box *bbox)
{
	/* set minimum client size to 1 */
	c->geom.width = MAX(1 + 2 * (int)c->bw, c->geom.width);
	c->geom.height = MAX(1 + 2 * (int)c->bw, c->geom.height);

	if (!c->isfullscreen) {
		struct wlr_box min = {0}, max = {0};
		client_get_size_hints(c, &max, &min);
		c->geom.width = MAX(min.width + 2 * (int)c->bw, c->geom.width);
		c->geom.height = MAX(min.height + 2 * (int)c->bw, c->geom.height);
		/* Some clients set their max size to INT_MAX, which does not violate the
		 * protocol but it's unnecesary, as they can set their max size to zero. */
		if (max.width > 0 && 2 * (int)c->bw <= INT_MAX - max.width) /* Checks for overflow */
			c->geom.width = MIN(max.width + 2 * (int)c->bw, c->geom.width);
		if (max.height > 0 && 2 * (int)c->bw <= INT_MAX - max.height) /* Checks for overflow */
			c->geom.height = MIN(max.height + 2 * (int)c->bw, c->geom.height);
	}

	if (c->geom.x >= bbox->x + bbox->width)
		c->geom.x = bbox->x + bbox->width - c->geom.width;
	if (c->geom.y >= bbox->y + bbox->height)
		c->geom.y = bbox->y + bbox->height - c->geom.height;
	if (c->geom.x + c->geom.width <= bbox->x)
		c->geom.x = bbox->x;
	if (c->geom.y + c->geom.height <= bbox->y)
		c->geom.y = bbox->y;
}

void
applyrules(Client *c)
{
	/* rule matching */
	const char *appid, *title;
	uint32_t newtags = 0;
	int i, nofocus = 0;
	const Rule *r;
	Monitor *mon = selmon, *m;
	Client *f;

	appid = client_get_appid(c);
	title = client_get_title(c);

	for (i = 0; confloaded && i < conf.nrules; i++) {
		if ((!conf.rules[i].title || strstr(title, conf.rules[i].title))
				&& (!conf.rules[i].appid || strstr(appid, conf.rules[i].appid))) {
			c->isfloating = conf.rules[i].isfloating;
			newtags |= conf.rules[i].tags;
			if (conf.rules[i].size)
				c->rulesize = conf.rules[i].size;
			c->ownsize |= conf.rules[i].ownsize;
			c->smallfull |= conf.rules[i].smallfull;
			nofocus |= conf.rules[i].nofocus;
		}
	}
	for (r = rules; !(confloaded && conf.nrules) && r < END(rules); r++) {
		if ((!r->title || strstr(title, r->title))
				&& (!r->id || strstr(appid, r->id))) {
			c->isfloating = r->isfloating;
			newtags |= r->tags;
			i = 0;
			wl_list_for_each(m, &mons, link) {
				if (r->monitor == i++)
					mon = m;
			}
		}
	}

	c->isfloating |= client_is_float_type(c);
	c->isrulefloat = c->isfloating;
	c->nofocus = nofocus;
	if (nofocus && c->flink.next) {
		wl_list_remove(&c->flink);
		f = focustop(mon);
		wl_list_insert(f ? &f->flink : &fstack, &c->flink);
	}
	setmon(c, mon, newtags);
	if (nofocus && c->flink.next && c->scene)
		wlr_scene_node_raise_to_top(&c->scene->node);
}

void
arrange(Monitor *m)
{
	Client *c;

	if (!m->wlr_output->enabled)
		return;

	wl_list_for_each(c, &clients, link) {
		if (c->mon == m) {
			wlr_scene_node_set_enabled(&c->scene->node, VISIBLEON(c, m));
			client_set_suspended(c, !VISIBLEON(c, m)
					&& (!c->image_capture_source
					|| wl_list_empty(&c->image_capture_source->resources)));
		}
	}

	wlr_scene_node_set_enabled(&m->fullscreen_bg->node,
			(c = focustop(m)) && c->isfullscreen);

	strncpy(m->ltsymbol, m->lt[m->sellt]->symbol, sizeof(m->ltsymbol));

	wl_list_for_each(c, &clients, link) {
		unsigned int bw;
		if (c->mon != m || !VISIBLEON(c, m) || client_is_unmanaged(c))
			continue;
		bw = c->isfullscreen || c->ismaximized || soletiled(c) ? 0 : borderpx;
		if (c->bw != bw) {
			c->bw = bw;
			if (c->isfloating || !m->lt[m->sellt]->arrange)
				resize(c, c->geom, 0);
		}
	}

	/* We move all clients (except fullscreen and unmanaged) to LyrTile while
	 * in floating layout to avoid "real" floating clients be always on top */
	wl_list_for_each(c, &clients, link) {
		if (c->mon != m || c->scene->node.parent == layers[LyrFS])
			continue;

		wlr_scene_node_reparent(&c->scene->node,
				(!m->lt[m->sellt]->arrange && c->isfloating)
						? layers[LyrTile]
						: (m->lt[m->sellt]->arrange && c->isfloating)
								? layers[LyrFloat]
								: c->scene->node.parent);
	}

	if (m->lt[m->sellt]->arrange)
		m->lt[m->sellt]->arrange(m);
	wl_list_for_each(c, &clients, link)
		if (c->mon == m)
			setboost(c, c->isfullscreen && VISIBLEON(c, m));
	motionnotify(0, NULL, 0, 0, 0, 0);
	checkidleinhibitor(NULL);
	tipupdate();
}

void
arrangelayer(Monitor *m, struct wl_list *list, struct wlr_box *usable_area, int exclusive)
{
	LayerSurface *l;
	struct wlr_box full_area = m->m;

	wl_list_for_each(l, list, link) {
		struct wlr_layer_surface_v1 *layer_surface = l->layer_surface;

		if (!layer_surface->initialized)
			continue;

		if (exclusive != (layer_surface->current.exclusive_zone > 0))
			continue;

		wlr_scene_layer_surface_v1_configure(l->scene_layer, &full_area, usable_area);
		wlr_scene_node_set_position(&l->popups->node, l->scene->node.x, l->scene->node.y);
	}
}

void
arrangelayers(Monitor *m)
{
	int i;
	struct wlr_box usable_area = m->m;
	LayerSurface *l;
	uint32_t layers_above_shell[] = {
		ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
		ZWLR_LAYER_SHELL_V1_LAYER_TOP,
	};
	if (!m->wlr_output->enabled)
		return;

	if (m->scene_buffer->node.enabled) {
		usable_area.height -= m->b.real_height;
		usable_area.y += topbar ? m->b.real_height : 0;
	}

	/* Arrange exclusive surfaces from top->bottom */
	for (i = 3; i >= 0; i--)
		arrangelayer(m, &m->layers[i], &usable_area, 1);

	if (!wlr_box_equal(&usable_area, &m->w)) {
		static int wascompact;
		char text[64];
		m->w = usable_area;
		if (!selmon || m == selmon) {
			if (TINY(m) && !access(TINYFONTS, R_OK))
				setenv("FONTCONFIG_FILE", TINYFONTS, 1);
			else
				unsetenv("FONTCONFIG_FILE");
		}
		autolayout(m);
		if (!selmon || m == selmon) {
			snprintf(text, sizeof(text), "%d %d %s\n", m->w.width - 2 * (int)borderpx, m->w.height - 2 * (int)borderpx,
				SMALL(m) ? "small" : COMPACT(m) ? "medium" : "large");
			writestate("display", text);
			if (COMPACT(m) != wascompact) {
				wascompact = COMPACT(m);
				spawn(&(Arg){.v = (const char *[]){ "tinyhat-status", "--volume", NULL }});
			}
		}
		arrange(m);
	}

	/* Arrange non-exclusive surfaces from top->bottom */
	for (i = 3; i >= 0; i--)
		arrangelayer(m, &m->layers[i], &usable_area, 0);

	/* Find topmost keyboard interactive layer that has indicated it wants
	 * exclusive access to the keyboard, if such a layer exists */
	for (i = 0; i < (int)LENGTH(layers_above_shell); i++) {
		wl_list_for_each_reverse(l, &m->layers[layers_above_shell[i]], link) {
			if (locked ||
					l->layer_surface->current.keyboard_interactive != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE ||
					!l->mapped)
				continue;
			/* Deactivate the focused client. */
			focusclient(NULL, 0);
			exclusive_focus = l;
			client_notify_enter(l->layer_surface->surface, seatkeyboard());
			notefocus();
			return;
		}
	}
}

static char voltip[128];

static int
volumeinfo(int *muted)
{
	char *item = stext, *next;
	*muted = 0;
	for (;;) {
		if ((*item == 'V' || *item == 'M') && item[1] == ' ') {
			*muted = *item == 'M';
			return MAX(0, MIN(100, atoi(item + 2)));
		}
		if (!(next = strchr(item, '\t')))
			return 40;
		item = next + 1;
	}
}

static struct wl_event_source *voltimer;
static int volwant = -1, volwantmuted, volarmed;
static long long volchanged, volapplied;

static long long
nowms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void
volumeshow(int pct, int muted)
{
	char *item = stext, *next, *end, rest[sizeof stext];
	for (;;) {
		if ((*item == 'V' || *item == 'M') && item[1] == ' ') {
			for (end = item + 2; *end >= '0' && *end <= '9'; end++);
			snprintf(rest, sizeof rest, "%s", end);
			snprintf(item, sizeof stext - (size_t)(item - stext), "%c %d%s", muted ? 'M' : 'V', pct, rest);
			return;
		}
		if (!(next = strchr(item, '\t')))
			return;
		item = next + 1;
	}
}

static void
volumekeep(void)
{
	int muted, pct;
	if (volwant < 0)
		return;
	pct = volumeinfo(&muted);
	if ((pct == volwant && muted == volwantmuted && !volarmed) || nowms() - volchanged > 4000)
		volwant = -1;
	else
		volumeshow(volwant, volwantmuted);
}

static int
volumeapply(void *data)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char path[PATH_MAX];
	FILE *f;
	volarmed = 0;
	volapplied = nowms();
	if (volwant < 0)
		return 0;
	snprintf(path, sizeof path, "%s/tinyhat-volume.want", runtime && *runtime ? runtime : "/tmp");
	if ((f = fopen(path, "w"))) {
		fprintf(f, "%d %d\n", volwant, volwantmuted);
		fclose(f);
		spawn(&(Arg){.v = (const char *[]){ "tinyhat-volume", "apply", "--quiet", NULL }});
	}
	return 0;
}

static void
volumehint(int pct, int muted)
{
	int urgent = (muted && !volwantmuted) || pct < volwant;
	snprintf(voltip, sizeof voltip, "%d%% volume%s (right click to configure)", pct, muted ? ", muted" : "");
	volwant = pct;
	volwantmuted = muted;
	volchanged = nowms();
	volumeshow(pct, muted);
	drawbars();
	tipupdate();
	if (!voltimer)
		voltimer = wl_event_loop_add_timer(event_loop, volumeapply, NULL);
	if (voltimer && urgent) {
		volarmed = 1;
		wl_event_source_timer_update(voltimer, 1);
	} else if (voltimer && !volarmed) {
		long long wait = 200 - (volchanged - volapplied);
		volarmed = 1;
		wl_event_source_timer_update(voltimer, (int)MAX(1, MIN(200, wait)));
	}
}

static uint32_t
steptag(int d)
{
	int n = LENGTH(tags), i = 0;
	uint32_t cur = selmon->tagset[selmon->seltags] & TAGMASK;
	if (cur && cur != TAGMASK)
		while (!(cur & 1u << i))
			i++;
	return 1u << ((i + d) % n + n) % n;
}

void
viewstep(const Arg *arg)
{
	if (selmon && !onetag)
		view(&(Arg){ .ui = steptag(arg->i) });
}

void
tagstep(const Arg *arg)
{
	Client *c;
	uint32_t t;
	if (onetag || !selmon || !(c = focustop(selmon)))
		return;
	t = steptag(arg->i);
	c->tags = t;
	view(&(Arg){ .ui = t });
	focusclient(c, 1);
}

void
snapside(const Arg *arg)
{
	Client *c;
	Monitor *m;
	struct wlr_box b;
	if (!selmon || !(c = focustop(selmon)) || !(m = c->mon) || c->isfullscreen || client_is_unmanaged(c))
		return;
	int right = arg->i == WLR_DIRECTION_UP || arg->i == WLR_DIRECTION_RIGHT;
	int bottom = arg->i == WLR_DIRECTION_RIGHT || arg->i == WLR_DIRECTION_DOWN;
	if (!snapbox(right ? m->m.x + m->m.width - 1 : m->m.x, bottom ? m->m.y + m->m.height - 1 : m->m.y, &b))
		return;
	b = tabslot(c, b);
	if (c->ismaximized) {
		c->ismaximized = 0;
		client_set_maximized(c, 0);
	} else if (c->issnapped && c->presnap.width > 0 && c->presnap.height > 0
			&& c->geom.x == b.x && c->geom.y == b.y && c->geom.width == b.width && c->geom.height == b.height) {
		c->issnapped = 0;
		resize(c, c->presnap, 0);
		return;
	}
	if (!c->issnapped)
		c->presnap = c->geom;
	c->issnapped = 1;
	setfloating(c, 1);
	resize(c, b, 0);
	wlr_scene_node_raise_to_top(&c->scene->node);
	drawbars();
}

void
volumestep(const Arg *arg)
{
	int muted, pct = volwant >= 0 ? volwant : volumeinfo(&muted);
	if (volwant >= 0)
		muted = volwantmuted;
	if (arg->i)
		volumehint(MAX(0, MIN(100, pct + arg->i)), muted);
	else
		volumehint(pct, !muted);
}

void
axisnotify(struct wl_listener *listener, void *data)
{
	/* This event is forwarded by the cursor when a pointer emits an axis event,
	 * for example when you move the scroll wheel. */
	struct wlr_pointer_axis_event *event = data;
	struct wlr_scene_node *node;
	struct wlr_scene_buffer *buffer;
	const Axis *a;
	unsigned int adir;
	struct wlr_keyboard *keyboard;
	uint32_t mods;
	Monitor *m;

	wlr_idle_notifier_v1_notify_activity(idle_notifier, seat);

	if (event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL)
		adir = event->delta > 0 ? AxisDown : AxisUp;
	else
		adir = event->delta > 0 ? AxisRight : AxisLeft;
	if (event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL && selmon && selmon->volx1 > selmon->volx0 &&
			(node = wlr_scene_node_at(&layers[LyrBottom]->node, cursor->x, cursor->y, NULL, NULL)) &&
			(buffer = wlr_scene_buffer_from_node(node)) && buffer == selmon->scene_buffer) {
		static double acc;
		double cx = (cursor->x - selmon->m.x) * selmon->wlr_output->scale;
		if (cx >= selmon->volx0 && cx < selmon->volx1) {
			acc += event->delta;
			if (fabs(acc) >= 10) {
				int muted, pct = volumeinfo(&muted), step = acc < 0 ? 5 : -5;
				acc = 0;
				volumehint(MAX(0, MIN(100, pct + step)), muted);
			}
			return;
		}
	}
	if (event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL && !locked &&
			(m = xytomon(cursor->x, cursor->y)) &&
			(node = wlr_scene_node_at(&layers[LyrBottom]->node, cursor->x, cursor->y, NULL, NULL)) &&
			(buffer = wlr_scene_buffer_from_node(node)) && buffer == m->scene_buffer) {
		static double acc;
		double cx = (cursor->x - m->m.x) * m->wlr_output->scale;
		int x = MENUW(m) + m->lrpad / 2;
		size_t i;
		for (i = 0; i < NTAGS; i++)
			x += TAGW(m, tags[i]);
		if (cx >= x && cx < x + LAYOUTW(m)) {
			acc += event->delta;
			if (fabs(acc) >= 10) {
				acc = 0;
				selmon = m;
				togglelayout(NULL);
			}
			return;
		}
	}
	keyboard = wlr_seat_get_keyboard(seat);
	mods = keyboard ? wlr_keyboard_get_modifiers(keyboard) : 0;
	for (a = axes; a < END(axes); a++) {
		if (CLEANMASK(mods) == CLEANMASK(a->mod) && adir == a->dir && a->func) {
			a->func(&a->arg);
			return;
		}
	}

	/* Notify the client with pointer focus of the axis event. */
	wlr_seat_pointer_notify_axis(seat,
			event->time_msec, event->orientation, event->delta,
			event->delta_discrete, event->source, event->relative_direction);
}

bool
baracceptsinput(struct wlr_scene_buffer *buffer, double *sx, double *sy)
{
	return true;
}

void
bufdestroy(struct wlr_buffer *wlr_buffer)
{
	Buffer *buf = wl_container_of(wlr_buffer, buf, base);
	if (buf->busy)
		wl_list_remove(&buf->release.link);
	drwl_image_destroy(buf->image);
	free(buf);
}

bool
bufdatabegin(struct wlr_buffer *wlr_buffer, uint32_t flags,
		void **data, uint32_t *format, size_t *stride)
{
	Buffer *buf = wl_container_of(wlr_buffer, buf, base);

	if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE) return false;

	*data   = buf->data;
	*stride = wlr_buffer->width * 4;
	*format = DRM_FORMAT_ARGB8888;

	return true;
}

void
bufdataend(struct wlr_buffer *wlr_buffer)
{
}

Buffer *
bufmon(Monitor *m)
{
	size_t i;
	Buffer *buf = NULL;

	for (i = 0; i < LENGTH(m->pool); i++) {
		if (m->pool[i]) {
			if (m->pool[i]->busy)
				continue;
			buf = m->pool[i];
			break;
		}

		buf = ecalloc(1, sizeof(Buffer) + (m->b.width * 4 * (m->b.height + m->b.top)));
		buf->image = drwl_image_create(NULL, m->b.width, m->b.height, buf->data + m->b.width * m->b.top);
		wlr_buffer_init(&buf->base, &buffer_impl, m->b.width, m->b.height + m->b.top);
		m->pool[i] = buf;
		break;
	}
	if (!buf)
		return NULL;

	buf->busy = true;
	LISTEN(&buf->base.events.release, &buf->release, bufrelease);
	wlr_buffer_lock(&buf->base);
	drwl_setimage(m->drw, buf->image);
	return buf;
}

void
bufrelease(struct wl_listener *listener, void *data)
{
	Buffer *buf = wl_container_of(listener, buf, release);
	buf->busy = false;
	wl_list_remove(&buf->release.link);
}

enum { HatFrames = 9, LaunchFrames = 12, FrameMs = 28, ShakeCalmMs = 5000, ShakeMoreMs = 10000, ShakeGrowMs = 5000 };

static int
hatrelease(void *data)
{
	hatframe = hatframe < HatFrames ? hatframe + 1 : 0;
	if (hatframe)
		wl_event_source_timer_update(hattimer, FrameMs);
	drawbars();
	return 0;
}

static int
barvisible(Monitor *m)
{
	return m->wlr_output->enabled && m->scene_buffer->node.enabled && !m->fullscreen_bg->node.enabled;
}

static Monitor *
hathover(void)
{
	Monitor *m;
	if (locked || stickgone || cursor_mode != CurNormal)
		return NULL;
	wl_list_for_each(m, &mons, link)
		if (barvisible(m) && cursor->x >= m->m.x && (cursor->x - m->m.x) * m->wlr_output->scale < MENUW(m)
				&& cursor->y >= m->m.y + (topbar ? 0 : m->m.height - m->b.real_height)
				&& cursor->y < m->m.y + (topbar ? m->b.real_height : m->m.height))
			return m;
	return NULL;
}

static double
easeinexpo(double t)
{
	const double k = 5;
	return (exp2(k * t) - 1) / (exp2(k) - 1);
}

static double
shakeoffset(Monitor *m, int size, int *x, int *y)
{
	double ms, unit = MAX(1, size / 15.0), amp, chaos;
	*x = *y = 0;
	if (m != shakemon || !shakestart || hatframe)
		return 0;
	ms = nowms() - shakestart;
	chaos = ms < ShakeMoreMs ? 0 : easeinexpo(MIN(1, (ms - ShakeMoreMs) / ShakeGrowMs));
	amp = unit * (ms < ShakeCalmMs ? 0.52 : 0.65);
	amp += (size * 0.4 - amp) * chaos;
	*x = (int)lround(amp * ((1 - 0.4 * chaos) * sin(ms * 0.045) + 0.4 * chaos * sin(ms * 0.0973)));
	*y = (int)lround(amp * 0.7 * ((1 - 0.4 * chaos) * sin(ms * 0.071) + 0.4 * chaos * sin(ms * 0.1237)));
	return chaos;
}

static double
loadoffset(Monitor *m, int size, int *x, int *y)
{
	double amp;
	if (!hatload || loadlevel <= 0 || hatframe || (m == shakemon && shakestart))
		return 0;
	amp = MAX(0.6, size * 0.22 * loadlevel);
	*x = (int)lround(amp * sin(loadphase));
	*y = (int)lround(amp * 0.6 * sin(loadphase * 1.58));
	return loadlevel;
}

static double
systemload(void)
{
	static unsigned long long oldbusy, oldtotal, oldidle, oldwait;
	static double oldms, oldown;
	unsigned long long v[8] = {0}, busy, total, wait = 0;
	double ms = nowms(), dt = ms - oldms, own, cpu = 0, io = 0, ticks = sysconf(_SC_CLK_TCK);
	struct rusage ru;
	FILE *f;

	if (!(f = fopen("/proc/stat", "r")))
		return 0;
	if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7) < 4) {
		fclose(f);
		return 0;
	}
	fclose(f);
	busy = v[0] + v[1] + v[2] + v[5] + v[6] + v[7];
	total = busy + v[3] + v[4];
	if ((f = fopen("/proc/pressure/io", "r"))) {
		if (fscanf(f, "some avg10=%*f avg60=%*f avg300=%*f total=%llu", &wait) != 1)
			wait = 0;
		fclose(f);
	}
	getrusage(RUSAGE_SELF, &ru);
	own = (ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) * ticks + (ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) * ticks / 1e6;
	if (oldms > 0 && dt > 0 && dt < 5000 && total > oldtotal) {
		cpu = (busy - oldbusy - (own - oldown)) / (total - oldtotal);
		io = wait ? (wait - oldwait) / (dt * 1000) : (double)(v[4] - MIN(v[4], oldidle)) / (total - oldtotal);
	}
	oldbusy = busy;
	oldtotal = total;
	oldidle = v[4];
	oldwait = wait;
	oldms = ms;
	oldown = own;
	return MIN(1, MAX(0, MAX(cpu, io)));
}

static int
loadtick(void *data)
{
	static double sampled;
	double ms = nowms();
	int visible = 0, step = gpuslow ? 90 : 50;
	Monitor *m;

	if (!hatload || (!loadtimer && !(loadtimer = wl_event_loop_add_timer(event_loop, loadtick, NULL))))
		return 0;
	wl_list_for_each(m, &mons, link)
		visible |= barvisible(m);
	if (!visible || locked || stickgone) {
		loadlevel = loadtarget = 0;
		wl_event_source_timer_update(loadtimer, 1000);
		return 0;
	}
	if (ms - sampled >= 500) {
		double load = systemload();
		loadtarget = load < (loadtarget > 0 ? 0.05 : 0.08) ? 0 : sqrt(load);
		sampled = ms;
	}
	if (loadlevel <= 0 && loadtarget <= 0) {
		wl_event_source_timer_update(loadtimer, 500);
		return 0;
	}
	loadlevel += (loadtarget - loadlevel) * step / 600.0;
	if (loadtarget <= 0 && loadlevel < 0.08)
		loadlevel = 0;
	loadphase = fmod(loadphase + step / 1000.0 * (5 + 22 * loadlevel), 200 * M_PI);
	wl_list_for_each(m, &mons, link)
		if (barvisible(m))
			drawbar(m);
	wl_event_source_timer_update(loadtimer, step);
	return 0;
}

static int
shaketick(void *data)
{
	Monitor *m = shakemon;
	if (!m || !shakestart)
		return 0;
	if (hathover() != m) {
		shakemon = NULL;
		shakestart = 0;
	} else {
		wl_event_source_timer_update(shaketimer, FrameMs);
	}
	drawbar(m);
	return 0;
}

static void
shakeupdate(void)
{
	Monitor *m = hathover(), *old = shakemon;
	if (m == old)
		return;
	shakemon = m;
	shakestart = 0;
	if (old)
		drawbar(old);
	if (!m)
		return;
	if (!shaketimer && !(shaketimer = wl_event_loop_add_timer(event_loop, shaketick, NULL)))
		return;
	shakestart = nowms();
	wl_event_source_timer_update(shaketimer, FrameMs);
}

static int
launchrelease(void *data)
{
	launchframe = launchframe < LaunchFrames ? launchframe + 1 : 0;
	if (launchframe)
		wl_event_source_timer_update(launchtimer, FrameMs);
	else
		launchpressed = -1;
	drawbars();
	return 0;
}

void
buttonpress(struct wl_listener *listener, void *data)
{
	unsigned int i = 0, x = 0;
	double cx;
	unsigned int click;
	struct wlr_pointer_button_event *event = data;
	struct wlr_keyboard *keyboard;
	struct wlr_scene_node *node;
	struct wlr_scene_buffer *buffer;
	struct wlr_surface *surface = NULL;
	uint32_t mods;
	Arg arg = {0};
	Client *c = NULL, *grip = dothit() ? dot.c : NULL;
	LayerSurface *l = NULL;
	const Button *b;

	wlr_idle_notifier_v1_notify_activity(idle_notifier, seat);

	click = ClkRoot;
	xytonode(cursor->x, cursor->y, &surface, &c, NULL, NULL, NULL);
	if (c && !surface) {
		click = ClkTab;
		arg.v = c;
	} else if (c)
		click = ClkClient;
	else if ((c = borderat(cursor->x, cursor->y)))
		click = ClkBorder;
	else if (!ondesktop(cursor->x, cursor->y))
		click = ClkNone; /* a border, a letterbox, a layer surface or the bar */

	switch (event->state) {
	case WL_POINTER_BUTTON_STATE_PRESSED:
		if (!locked && hotkeyclick(cursor->x, cursor->y)) {
			hotkeyclicked = 1;
			return;
		}
		cursor_mode = CurPressed;
		tipupdate();
		selmon = xytomon(cursor->x, cursor->y);
		if (locked)
			break;

		if (exclusive_focus && ((LayerSurface *)exclusive_focus)->type == LayerShell) {
			xytonode(cursor->x, cursor->y, NULL, NULL, &l, NULL, NULL);
			if (l != exclusive_focus) {
				exclusive_focus = NULL;
				wlr_seat_keyboard_notify_clear_focus(seat);
				focusclient(focustop(selmon), 1);
				return;
			}
		}

		if (!c && !exclusive_focus &&
			(node = wlr_scene_node_at(&layers[LyrBottom]->node, cursor->x, cursor->y, NULL, NULL)) &&
			(buffer = wlr_scene_buffer_from_node(node)) && buffer == selmon->scene_buffer) {
			cx = (cursor->x - selmon->m.x) * selmon->wlr_output->scale;
			x = MENUW(selmon) + selmon->lrpad / 2;
			if (onetag)
				i = LENGTH(tags);
			else do
				x += TAGW(selmon, tags[i]);
			while (cx >= x && ++i < LENGTH(tags));
			if (cx < MENUW(selmon) + selmon->lrpad / 2) {
				if (stickgone) {
					int fd;
					const char *f = event->button == BTN_LEFT ? "/run/tinyhat/stick/poweroff"
						: event->button == BTN_RIGHT ? "/run/tinyhat/stick/reboot" : NULL;
					if (f && (fd = open(f, O_WRONLY | O_CREAT | O_CLOEXEC, 0644)) >= 0)
						close(fd);
					return;
				}
				click = ClkMenu;
				hatframe = 1;
				shakestart = 0;
				if (!hattimer)
					hattimer = wl_event_loop_add_timer(event_loop, hatrelease, NULL);
				if (hattimer)
					wl_event_source_timer_update(hattimer, FrameMs);
				drawbars();
			} else if (i < LENGTH(tags)) {
				click = ClkTagBar;
				arg.ui = 1 << i;
			} else if (cx < x + LAYOUTW(selmon))
				click = ClkLtSymbol;
			else if (cx > selmon->b.width - statusw(selmon)) {
				click = ClkStatus;
				for (i = 0; i < (unsigned int)selmon->ntray; i++)
					if (cx >= selmon->trayx[i] && cx < selmon->trayx[i + 1]) {
						trayclick((int)i, event->button);
						return;
					}
				if (selmon->quietx1 > selmon->quietx0 && cx >= selmon->quietx0 && cx < selmon->quietx1) {
					if (event->button == BTN_LEFT)
						togglehotkeys();
					else if (event->button == BTN_RIGHT)
						spawn(&(Arg){.v = (const char *[]){ "tinyhat-firsthelp", "toggle", NULL }});
					else if (event->button == BTN_MIDDLE) {
						infoicon = !infoicon;
						statewrite("info-icon", infoicon);
						drawbars();
					}
					return;
				}
				if (selmon->padx1 > selmon->padx0 && cx >= selmon->padx0 && cx < selmon->padx1) {
					if (event->button == BTN_LEFT || event->button == BTN_RIGHT)
						toggleswapab();
					else if (event->button == BTN_MIDDLE)
						spawn(&(Arg){.v = (const char *[]){ "tinyhat-gamepad", "--toggle", NULL }});
					return;
				}
				for (i = 0; (event->button == BTN_LEFT || event->button == BTN_RIGHT) && i < (unsigned int)selmon->nlaunch; i++)
					if (cx >= selmon->launchx[i] && cx < selmon->launchx[i + 1]) {
						if (event->button == BTN_RIGHT && !conf.launch[i].right)
							break;
						launchpressed = (int)i;
						launchframe = 1;
						if (!launchtimer)
							launchtimer = wl_event_loop_add_timer(event_loop, launchrelease, NULL);
						if (launchtimer)
							wl_event_source_timer_update(launchtimer, FrameMs);
						drawbars();
						if (event->button == BTN_RIGHT)
							spawn(&(Arg){.v = (const char *[]){ "sh", "-c", conf.launch[i].right, NULL }});
						else
							spawndesktop(&(Arg){ .v = conf.launch[i].desktop });
						return;
					}
				if (event->button == BTN_LEFT && selmon->volx1 > selmon->volx0 && cx >= selmon->volx0 && cx < selmon->volx1) {
					int muted, pct = volumeinfo(&muted);
					volumehint(pct, !muted);
					return;
				}
				if (event->button == BTN_RIGHT && selmon->volx1 > selmon->volx0 && cx >= selmon->volx0 && cx < selmon->volx1) {
					spawn(&(Arg){.v = (const char *[]){ "tinyhat-mixer", NULL }});
					return;
				}
				if ((event->button == BTN_MIDDLE || event->button == BTN_RIGHT)
						&& selmon->sshx1 > selmon->sshx0 && cx >= selmon->sshx0 && cx < selmon->sshx1) {
					spawn(&(Arg){.v = (const char *[]){ "tinyhat-ssh", event->button == BTN_RIGHT ? "--at-boot" : NULL, NULL }});
					return;
				}
				if (selmon->guardx1 > selmon->guardx0 && cx >= selmon->guardx0 && cx < selmon->guardx1) {
					if (event->button == BTN_LEFT || event->button == BTN_RIGHT)
						spawn(&(Arg){.v = (const char *[]){ "tinyhat-guard-menu", NULL }});
					return;
				}
				if (event->button == BTN_LEFT && selmon->btx1 > selmon->btx0 && cx >= selmon->btx0 && cx < selmon->btx1) {
					spawn(&(Arg){.v = (const char *[]){ "tiny-tooth", NULL }});
					return;
				}
				if (event->button == BTN_RIGHT && selmon->btx1 > selmon->btx0 && cx >= selmon->btx0 && cx < selmon->btx1) {
					spawn(&(Arg){.v = (const char *[]){ "tiny-tooth", "--toggle", NULL }});
					return;
				}
				if (selmon->wifix1 > selmon->wifix0 && cx >= selmon->wifix0 && cx < selmon->wifix1
						&& (event->button == BTN_LEFT || event->button == BTN_RIGHT || event->button == BTN_MIDDLE)) {
					spawn(&(Arg){.v = (const char *[]){ "tinyhat-wifi", event->button == BTN_RIGHT ? "--tui" :
							event->button == BTN_MIDDLE ? "--wps" : NULL, NULL }});
					return;
				}
				if (event->button == BTN_LEFT && selmon->fanx1 > selmon->fanx0 && cx >= selmon->fanx0 && cx < selmon->fanx1) {
					spawn(&(Arg){.v = (const char *[]){ "tinyhat-fan", "next", NULL }});
					return;
				}
				if (event->button == BTN_LEFT && selmon->clockx1 > selmon->clockx0 && cx >= selmon->clockx0 && cx < selmon->clockx1) {
					spawn(&(Arg){.v = (const char *[]){ "tinyhat-status", "--clock", NULL }});
					return;
				}
				if (event->button == BTN_RIGHT && selmon->clockx1 > selmon->clockx0 && cx >= selmon->clockx0 && cx < selmon->clockx1) {
					spawn(&(Arg){.v = (const char *[]){ "tinyhat-timezone", NULL }});
					return;
				}
				for (i = 0; i < (unsigned int)selmon->ntips; i++)
					if (cx >= selmon->tipx[i][0] && cx < selmon->tipx[i][1])
						return;
			} else {
				click = ClkTitle;
				for (i = 0; i < (unsigned int)selmon->ntasks; i++)
					if (cx >= selmon->taskx[i] && cx < selmon->taskx[i + 1])
						arg.v = selmon->tasks[i];
				if (!arg.v && cx >= selmon->titlex0 && cx < selmon->titlex1)
					arg.v = focustop(selmon);
			}
		}

		keyboard = wlr_seat_get_keyboard(seat);
		mods = keyboard ? wlr_keyboard_get_modifiers(keyboard) : 0;
		if (event->button == BTN_RIGHT && !CLEANMASK(mods) && grip) {
			focusclient(grip, 1);
			startrestore(grip);
			dothide();
			return;
		}
		if (event->button == BTN_LEFT && !CLEANMASK(mods) && grip) {
			focusclient(grip, 1);
			movestart(grip, CurResize);
			return;
		}

		/* Change focus if the button was _pressed_ over a client
		   or a layer surface with on-demand keyboard interactivity */
		xytonode(cursor->x, cursor->y, NULL, &c, &l, NULL, NULL);
		if ((click == ClkClient || click == ClkTab) && (!client_is_unmanaged(c) || client_wants_focus(c))) {
			focusclient(c, 1);
		} else if (l && l->layer_surface->current.keyboard_interactive) {
			focusclient(NULL, 0);
			client_notify_enter(l->layer_surface->surface, seatkeyboard());
		}

		if (click == ClkRoot && event->button == BTN_LEFT && !CLEANMASK(mods)) {
			doodle.active = 1;
			doodle.shape = stickgone || doodle.count >= 6 ? 3 : doodle.count < 3 ? 0 : doodle.count < 5 ? 1 : 2;
			if (doodle.shape != 3) {
				doodlestop();
			} else {
				for (int k = 0; k < doodle.npoints; k++) {
					int idx = (doodle.firstpoint + k) % FIREPOINTS;
					doodle.points[idx].age = MAX(doodle.points[idx].age, 38);
				}
				doodle.strokepoints = 0;
				doodle.nstroke = 0;
			}
			doodle.px = cursor->x;
			doodle.py = cursor->y;
			doodle.m = selmon;
			doodle.x0 = cursor->x;
			doodle.y0 = cursor->y;
			return;
		}
		for (b = buttons; b < END(buttons); b++) {
			if (CLEANMASK(mods) == CLEANMASK(b->mod) && event->button == b->button && click == b->click && b->func) {
				b->func((click == ClkTagBar && b->arg.i == 0) || click == ClkTitle || click == ClkTab ? &arg : &b->arg);
				return;
			}
		}
		break;
	case WL_POINTER_BUTTON_STATE_RELEASED:
		tabrelease();
		tabdrag.c = NULL;
		if (hotkeyclicked) {
			hotkeyclicked = 0;
			return;
		}
		if (doodle.active) {
			doodleend();
			cursor_mode = CurNormal;
			tipupdate();
			return;
		}
		/* If you released any buttons, we exit interactive move/resize mode. */
		if (!locked && cursor_mode != CurNormal && cursor_mode != CurPressed) {
			struct wlr_box snapb;
			int snapped = cursor_mode == CurMove && snapbox(cursor->x, cursor->y, &snapb);
			wlr_scene_node_set_enabled(&snapframe->node, 0);
			cursor_mode = CurNormal;
			/* Update the cursor */
			wlr_seat_pointer_clear_focus(seat);
			motionnotify(0, NULL, 0, 0, 0, 0);
			/* Drop the window off on its new monitor */
			selmon = xytomon(cursor->x, cursor->y);
			setmon(grabc, selmon, 0);
			if (snapped) {
				grabc->presnap = grabc->geom;
				grabc->issnapped = 1;
				resize(grabc, tabslot(grabc, snapb), 0);
			} else if (tabbed(grabc)) {
				resize(grabc, grabc->geom, 0);
			}
			grabc = NULL;
			tipupdate();
			return;
		}
		cursor_mode = CurNormal;
		tipupdate();
		break;
	}
	/* If the event wasn't handled by the compositor, notify the client with
	 * pointer focus that a button press has occurred */
	wlr_seat_pointer_notify_button(seat,
			event->time_msec, event->button, event->state);
}

void
capturerequest(struct wl_listener *listener, void *data)
{
	struct wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request *request = data;
	Client *view = request->toplevel_handle->data;

	if (!view->image_capture_source) {
		view->image_capture_source = wlr_ext_image_capture_source_v1_create_with_scene_node(
				&view->image_capture_scene->tree.node, event_loop, alloc, drw);
		if (!view->image_capture_source)
			return;
	}

	wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(
		request, view->image_capture_source);

	client_set_suspended(view, 0);
}

void
checkidleinhibitor(struct wlr_surface *exclude)
{
	int inhibited = 0, unused_lx, unused_ly;
	struct wlr_idle_inhibitor_v1 *inhibitor;
	wl_list_for_each(inhibitor, &idle_inhibit_mgr->inhibitors, link) {
		struct wlr_surface *surface = wlr_surface_get_root_surface(inhibitor->surface);
		struct wlr_scene_tree *tree = surface->data;
		if (exclude != surface && (bypass_surface_visibility || (!tree
				|| wlr_scene_node_coords(&tree->node, &unused_lx, &unused_ly)))) {
			inhibited = 1;
			break;
		}
	}

	wlr_idle_notifier_v1_set_inhibited(idle_notifier, inhibited);
}

void
cleanup(void)
{
	cleanuplisteners();
#ifdef XWAYLAND
	wlr_xwayland_destroy(xwayland);
	xwayland = NULL;
#endif
	wl_display_destroy_clients(dpy);
	if (child_pid > 0) {
		kill(-child_pid, SIGTERM);
		waitpid(child_pid, NULL, 0);
	}
	wlr_xcursor_manager_destroy(cursor_mgr);

	destroykeyboardgroup(&kb_group->destroy, NULL);

	input_method_relay_finish(input_method_relay);
	input_method_relay = NULL;

	/* If it's not destroyed manually, it will cause a use-after-free of wlr_seat.
	 * Destroy it until it's fixed on the wlroots side */
	wlr_backend_destroy(backend);

	wl_display_destroy(dpy);
	/* Destroy after the wayland display (when the monitors are already destroyed)
	   to avoid destroying them with an invalid scene output. */
	wlr_scene_node_destroy(&scene->tree.node);

	drwl_fini();
}

void
cleanupmon(struct wl_listener *listener, void *data)
{
	Monitor *m = wl_container_of(listener, m, destroy);
	LayerSurface *l, *tmp;
	size_t i;

	if (m->gametimer)
		wl_event_source_remove(m->gametimer);
	fxmongone(m);

	/* m->layers[i] are intentionally not unlinked */
	for (i = 0; i < LENGTH(m->layers); i++) {
		wl_list_for_each_safe(l, tmp, &m->layers[i], link)
			wlr_layer_surface_v1_destroy(l->layer_surface);
	}

	for (i = 0; i < LENGTH(m->pool); i++)
		wlr_buffer_drop(&m->pool[i]->base);

	drwl_setimage(m->drw, NULL);
	drwl_destroy(m->drw);

	wl_list_remove(&m->destroy.link);
	wl_list_remove(&m->frame.link);
	wl_list_remove(&m->link);
	wl_list_remove(&m->request_state.link);
	if (m->lock_surface)
		destroylocksurface(&m->destroy_lock_surface, NULL);
	m->wlr_output->data = NULL;
	wlr_output_layout_remove(output_layout, m->wlr_output);
	wlr_scene_output_destroy(m->scene_output);

	closemon(m);
	wlr_scene_node_destroy(&m->fullscreen_bg->node);
	for (i = 0; i < LENGTH(m->sides); i++)
		wlr_scene_node_destroy(&m->sides[i]->node);
	wlr_scene_node_destroy(&m->scene_buffer->node);
	if (shakemon == m) {
		shakemon = NULL;
		shakestart = 0;
	}
	free(m);
	monunplugged = 1;
}

void
cleanuplisteners(void)
{
	wl_list_remove(&cursor_axis.link);
	wl_list_remove(&cursor_button.link);
	wl_list_remove(&cursor_frame.link);
	wl_list_remove(&cursor_motion.link);
	wl_list_remove(&cursor_motion_absolute.link);
	wl_list_remove(&gpu_reset.link);
	wl_list_remove(&new_idle_inhibitor.link);
	wl_list_remove(&layout_change.link);
	wl_list_remove(&new_input_device.link);
	wl_list_remove(&new_virtual_keyboard.link);
	wl_list_remove(&new_virtual_pointer.link);
	wl_list_remove(&new_pointer_constraint.link);
	wl_list_remove(&new_output.link);
	wl_list_remove(&new_xdg_toplevel.link);
	wl_list_remove(&new_xdg_decoration.link);
	wl_list_remove(&new_xdg_popup.link);
	wl_list_remove(&new_layer_surface.link);
	wl_list_remove(&output_mgr_apply.link);
	wl_list_remove(&output_mgr_test.link);
	wl_list_remove(&output_power_mgr_set_mode.link);
	wl_list_remove(&request_activate.link);
	wl_list_remove(&request_cursor.link);
	wl_list_remove(&request_set_psel.link);
	wl_list_remove(&request_set_sel.link);
	wl_list_remove(&request_set_cursor_shape.link);
	wl_list_remove(&request_start_drag.link);
	wl_list_remove(&start_drag.link);
	wl_list_remove(&new_session_lock.link);
	wl_list_remove(&new_foreign_toplevel_capture_request.link);
#ifdef XWAYLAND
	if (xwayland) {
		wl_list_remove(&new_xwayland_surface.link);
		wl_list_remove(&xwayland_ready.link);
	}
#endif
}

void
closemon(Monitor *m)
{
	/* update selmon if needed and
	 * move closed monitor's clients to the focused one */
	Client *c;
	int i = 0, nmons = wl_list_length(&mons);
	if (!nmons) {
		selmon = NULL;
	} else if (m == selmon) {
		do /* don't switch to disabled mons */
			selmon = wl_container_of(mons.next, selmon, link);
		while (!selmon->wlr_output->enabled && i++ < nmons);

		if (!selmon->wlr_output->enabled)
			selmon = NULL;
	}

	wl_list_for_each(c, &clients, link) {
		if (c->isfloating && c->geom.x > m->m.width)
			resize(c, (struct wlr_box){.x = c->geom.x - m->w.width, .y = c->geom.y,
					.width = c->geom.width, .height = c->geom.height}, 0);
		if (c->mon == m)
			setmon(c, selmon, c->tags);
	}
	focusclient(focustop(selmon), 1);
	drawbars();
}

void
commitlayersurfacenotify(struct wl_listener *listener, void *data)
{
	LayerSurface *l = wl_container_of(listener, l, surface_commit);
	struct wlr_layer_surface_v1 *layer_surface = l->layer_surface;
	struct wlr_scene_tree *scene_layer = layers[layermap[layer_surface->current.layer]];
	struct wlr_layer_surface_v1_state old_state;

	if (l->layer_surface->initial_commit) {
		client_set_scale(layer_surface->surface, l->mon->wlr_output->scale);

		/* Temporarily set the layer's current state to pending
		 * so that we can easily arrange it */
		old_state = l->layer_surface->current;
		l->layer_surface->current = l->layer_surface->pending;
		arrangelayers(l->mon);
		l->layer_surface->current = old_state;
		return;
	}

	if (layer_surface == exclusive_focus
			&& layer_surface->current.keyboard_interactive !=
				ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE)
		exclusive_focus = NULL;

	if (layer_surface->current.committed == 0 && l->mapped == layer_surface->surface->mapped)
		return;
	if (!l->mapped && layer_surface->surface->mapped
			&& layer_surface->current.keyboard_interactive != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) {
		menupending = 0;
		if (notice[0]) {
			notice[0] = '\0';
			drawbars();
		}
	}
	l->mapped = layer_surface->surface->mapped;

	if (scene_layer != l->scene->node.parent) {
		wlr_scene_node_reparent(&l->scene->node, scene_layer);
		wl_list_remove(&l->link);
		wl_list_insert(&l->mon->layers[layer_surface->current.layer], &l->link);
		wlr_scene_node_reparent(&l->popups->node, (layer_surface->current.layer
				< ZWLR_LAYER_SHELL_V1_LAYER_TOP ? layers[LyrTop] : scene_layer));
	}

	arrangelayers(l->mon);
}

void
fsoffset(Client *c)
{
	struct wlr_surface *s = client_surface(c);
	int x = c->bw, y = c->bw;

	if (c->isfullscreen && s && s->current.width > 0 && s->current.height > 0) {
		x = MAX(0, (c->geom.width - s->current.width) / 2);
		y = MAX(0, (c->geom.height - s->current.height) / 2);
	}
	wlr_scene_node_set_position(&c->scene_surface->node, x, y);
}

void
commitnotify(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, commit);

	if (c->isfullscreen && client_surface(c)->mapped)
		fsoffset(c);
	if (c->renderscale > 0 && c->mon) {
		client_set_scale(client_surface(c), reducedscale(c) ? c->renderscale : c->mon->wlr_output->scale);
		if (c->scene_surface && reducedscale(c))
			wlr_scene_node_for_each_buffer(&c->scene_surface->node, nearestbuffer, NULL);
	}

	if (c->surface.xdg->initial_commit) {
		/*
		 * Get the monitor this client will be rendered on
		 * Note that if the user set a rule in which the client is placed on
		 * a different monitor based on its title, this will likely select
		 * a wrong monitor.
		 */
		applyrules(c);
		c->renderscale = clientrenderscale(c);
		if (c->mon) {
			client_set_scale(client_surface(c), c->mon->wlr_output->scale);
			client_set_bounds(c, c->mon->w.width * 19 / 20 - 2 * (int)borderpx,
					c->mon->w.height * 19 / 20 - 2 * (int)borderpx);
		}
		setmon(c, NULL, 0); /* Make sure to reapply rules in mapnotify() */

		wlr_xdg_toplevel_set_wm_capabilities(c->surface.xdg->toplevel,
				WLR_XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN);
		if (c->decoration)
			requestdecorationmode(&c->set_decoration_mode, c->decoration);
		wlr_xdg_toplevel_set_size(c->surface.xdg->toplevel, 0, 0);
		return;
	}

	if ((c->isfloating || (c->mon && !c->mon->lt[c->mon->sellt]->arrange)) && !c->isfullscreen
			&& wl_list_empty(&c->surface.xdg->configure_list)
			&& (c->selfsized || !c->surface.xdg->configure_idle)) {
		struct wlr_box g;
		client_get_geometry(c, &g);
		if (g.width > 0 && g.height > 0
				&& (g.width + 2 * (int)c->bw != c->geom.width
					|| g.height + 2 * (int)c->bw != c->geom.height)) {
			c->geom.width = g.width + 2 * c->bw;
			c->geom.height = g.height + 2 * c->bw;
		}
		if (c->mon && c->placew && c->selfsized && !c->usermoved && !c->ismaximized && !c->issnapped
				&& (c->geom.width > c->mon->w.width || c->geom.height > c->mon->w.height)) {
			c->selfsized = 0;
			c->geom.width = MIN(c->geom.width, c->mon->w.width);
			c->geom.height = MIN(c->geom.height, c->mon->w.height);
		}
		if (c->mon && c->placew && !c->usermoved && !c->ismaximized && !c->issnapped && !c->automax
				&& !client_is_float_type(c) && !isgame(c) && toobig(c, c->geom.width, c->geom.height)) {
			c->automax = 1;
			setmaximized(c, 1);
			return;
		}
		recenter(c);
	}
	resize(c, c->geom, (c->isfloating && !c->isfullscreen));
	if ((c->isfloating || (c->mon && !c->mon->lt[c->mon->sellt]->arrange)) && !c->isfullscreen && recenter(c))
		resize(c, c->geom, c->isfloating);
	startnote(c);
}

void
startnote(Client *c)
{
	if (c->mon && c->placew && !c->usermoved && !c->isfullscreen && !c->ismaximized && !c->issnapped
			&& (c->isfloating || !c->mon->lt[c->mon->sellt]->arrange))
		c->startgeom = c->geom;
}

void
startrestore(Client *c)
{
	if (!c->mon || !c->startgeom.width || c->isfullscreen || c->ismaximized
			|| (!c->isfloating && c->mon->lt[c->mon->sellt]->arrange))
		return;
	c->issnapped = 0;
	c->selfsized = 0;
	c->usermoved = 1;
	resize(c, c->startgeom, 0);
	drawbars();
}

int
recenter(Client *c)
{
	if (!c->mon || !c->placew || c->usermoved || c->ismaximized || c->issnapped
			|| (c->geom.width == c->placew && c->geom.height == c->placeh))
		return 0;
	c->geom.x -= (c->geom.width - c->placew) / 2;
	c->geom.y -= (c->geom.height - c->placeh) / 2;
	c->geom.x = MAX(c->mon->w.x, MIN(c->geom.x, c->mon->w.x + c->mon->w.width - c->geom.width));
	c->geom.y = MAX(c->mon->w.y + (tabbed(c) ? tabheight(c->mon) : 0),
			MIN(c->geom.y, c->mon->w.y + c->mon->w.height - c->geom.height));
	c->placew = c->geom.width;
	c->placeh = c->geom.height;
	return 1;
}

void
commitpopup(struct wl_listener *listener, void *data)
{
	struct wlr_surface *surface = data;
	struct wlr_xdg_popup *popup = wlr_xdg_popup_try_from_wlr_surface(surface);
	LayerSurface *l = NULL;
	Client *c = NULL;
	struct wlr_box box;
	int type = -1;

	if (!popup->base->initial_commit)
		return;

	type = toplevel_from_wlr_surface(popup->base->surface, &c, &l);
	if (!popup->parent || type < 0)
		return;
	popup->base->surface->data = wlr_scene_xdg_surface_create(
			popup->parent->data, popup->base);
	if ((l && !l->mon) || (c && !c->mon)) {
		wlr_xdg_popup_destroy(popup);
		return;
	}
	box = type == LayerShell ? l->mon->m : c->mon->w;
	box.x -= (type == LayerShell ? l->scene->node.x : c->geom.x);
	box.y -= (type == LayerShell ? l->scene->node.y : c->geom.y);
	wlr_xdg_popup_unconstrain_from_box(popup, &box);
	wl_list_remove(&listener->link);
	free(listener);
}

void
createdecoration(struct wl_listener *listener, void *data)
{
	struct wlr_xdg_toplevel_decoration_v1 *deco = data;
	Client *c = deco->toplevel->base->data;
	c->decoration = deco;

	LISTEN(&deco->events.request_mode, &c->set_decoration_mode, requestdecorationmode);
	LISTEN(&deco->events.destroy, &c->destroy_decoration, destroydecoration);

	requestdecorationmode(&c->set_decoration_mode, deco);
}

void
createidleinhibitor(struct wl_listener *listener, void *data)
{
	struct wlr_idle_inhibitor_v1 *idle_inhibitor = data;
	LISTEN_STATIC(&idle_inhibitor->events.destroy, destroyidleinhibitor);

	checkidleinhibitor(NULL);
}

static void
setlocked(struct wlr_keyboard *kb, xkb_mod_mask_t locked)
{
	wlr_keyboard_notify_modifiers(kb, kb->modifiers.depressed, kb->modifiers.latched, locked, kb->modifiers.group);
}

static xkb_mod_mask_t nummod(struct wlr_keyboard *kb);

static xkb_mod_mask_t
numlockmask(struct wlr_keyboard *kb)
{
	return conf.numlock != 0 ? nummod(kb) : 0;
}

void
createkeyboard(struct wlr_keyboard *keyboard)
{
	MemberKb *m = ecalloc(1, sizeof(*m));

	struct libinput_device *dev;

	m->keyboard = keyboard;
	if (wlr_input_device_is_libinput(&keyboard->base) && (dev = wlr_libinput_get_device_handle(&keyboard->base))) {
		m->letters = libinput_device_keyboard_has_key(dev, KEY_A) > 0 && libinput_device_keyboard_has_key(dev, KEY_Z) > 0;
		m->arrows = libinput_device_keyboard_has_key(dev, KEY_UP) > 0 && libinput_device_keyboard_has_key(dev, KEY_DOWN) > 0
			&& libinput_device_keyboard_has_key(dev, KEY_LEFT) > 0 && libinput_device_keyboard_has_key(dev, KEY_RIGHT) > 0;
		const char *name = libinput_device_get_name(dev);
		m->controller = strstr(name, "Controller") || strstr(name, "Gamepad") || strstr(name, "Joystick");
		if (m->arrows && (!m->letters || m->controller)) {
			int keys = 0;
			for (int code = 1; code <= KEY_MAX && keys <= 64; code++)
				keys += libinput_device_keyboard_has_key(dev, code) > 0;
			m->arrows = keys <= 64;
		}
	}
	wl_list_insert(&memberkbs, &m->link);
	LISTEN(&keyboard->base.events.destroy, &m->destroy, destroymemberkb);
	LISTEN(&keyboard->events.key, &m->key, memberkey);
	if (event_loop) {
		handheldupdate();
		onetagcheck();
	}

	/* Set the keymap to match the group keymap */
	wlr_keyboard_set_keymap(keyboard, kb_group->wlr_group->keyboard.keymap);
	setlocked(keyboard, kb_group->wlr_group->keyboard.modifiers.locked);

	/* Add the new keyboard to the group */
	wlr_keyboard_group_add_keyboard(kb_group->wlr_group, keyboard);
}

KeyboardGroup *
createkeyboardgroup(void)
{
	KeyboardGroup *group = ecalloc(1, sizeof(*group));
	struct xkb_context *context;
	struct xkb_keymap *keymap;
	struct xkb_rule_names names;
	char kbline[256];

	group->wlr_group = wlr_keyboard_group_create();
	group->wlr_group->data = group;

	/* Prepare an XKB keymap and assign it to the keyboard group. */
	confkeymap(&names, kbline, sizeof(kbline));
	exportkeymap(&names);
	context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if (!(keymap = xkb_keymap_new_from_names(context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS))
			&& !(keymap = xkb_keymap_new_from_names(context, &xkb_rules, XKB_KEYMAP_COMPILE_NO_FLAGS)))
		die("failed to compile keymap");

	wlr_keyboard_set_keymap(&group->wlr_group->keyboard, keymap);
	setlocked(&group->wlr_group->keyboard, numlockmask(&group->wlr_group->keyboard));
	xkb_keymap_unref(keymap);
	xkb_context_unref(context);

	wlr_keyboard_set_repeat_info(&group->wlr_group->keyboard, repeat_rate, repeat_delay);

	/* Set up listeners for keyboard events */
	LISTEN(&group->wlr_group->keyboard.events.key, &group->key, keypress);
	LISTEN(&group->wlr_group->keyboard.events.modifiers, &group->modifiers, keypressmod);

	group->key_repeat_source = wl_event_loop_add_timer(event_loop, keyrepeat, group);

	/* A seat can only have one keyboard, but this is a limitation of the
	 * Wayland protocol - not wlroots. We assign all connected keyboards to the
	 * same wlr_keyboard_group, which provides a single wlr_keyboard interface for
	 * all of them. Set this combined wlr_keyboard as the seat keyboard.
	 */
	wlr_seat_set_keyboard(seat, &group->wlr_group->keyboard);
	return group;
}

void
createlayersurface(struct wl_listener *listener, void *data)
{
	struct wlr_layer_surface_v1 *layer_surface = data;
	LayerSurface *l;
	struct wlr_surface *surface = layer_surface->surface;
	struct wlr_scene_tree *scene_layer = layers[layermap[layer_surface->pending.layer]];

	if (!layer_surface->output
			&& !(layer_surface->output = selmon ? selmon->wlr_output : NULL)) {
		wlr_layer_surface_v1_destroy(layer_surface);
		return;
	}

	l = layer_surface->data = ecalloc(1, sizeof(*l));
	l->type = LayerShell;
	LISTEN(&surface->events.commit, &l->surface_commit, commitlayersurfacenotify);
	LISTEN(&surface->events.unmap, &l->unmap, unmaplayersurfacenotify);
	LISTEN(&layer_surface->events.destroy, &l->destroy, destroylayersurfacenotify);

	l->layer_surface = layer_surface;
	l->mon = layer_surface->output->data;
	l->scene_layer = wlr_scene_layer_surface_v1_create(scene_layer, layer_surface);
	l->scene = l->scene_layer->tree;
	l->popups = surface->data = wlr_scene_tree_create(layer_surface->current.layer
			< ZWLR_LAYER_SHELL_V1_LAYER_TOP ? layers[LyrTop] : scene_layer);
	l->scene->node.data = l->popups->node.data = l;

	wl_list_insert(&l->mon->layers[layer_surface->pending.layer],&l->link);
	wlr_surface_send_enter(surface, layer_surface->output);
}

void
createlocksurface(struct wl_listener *listener, void *data)
{
	SessionLock *lock = wl_container_of(listener, lock, new_surface);
	struct wlr_session_lock_surface_v1 *lock_surface = data;
	Monitor *m = lock_surface->output->data;
	struct wlr_scene_tree *scene_tree = lock_surface->surface->data
			= wlr_scene_subsurface_tree_create(lock->scene, lock_surface->surface);
	m->lock_surface = lock_surface;

	wlr_scene_node_set_position(&scene_tree->node, m->m.x, m->m.y);
	wlr_session_lock_surface_v1_configure(lock_surface, m->m.width, m->m.height);

	LISTEN(&lock_surface->events.destroy, &m->destroy_lock_surface, destroylocksurface);

	if (m == selmon)
		client_notify_enter(lock_surface->surface, seatkeyboard());
}

static void
vgamode(Monitor *m)
{
	static const drmModeModeInfo vga = { .clock = 12588, .hdisplay = 320, .hsync_start = 328, .hsync_end = 376, .htotal = 400,
		.vdisplay = 200, .vsync_start = 206, .vsync_end = 207, .vtotal = 224, .vscan = 0, .vrefresh = 70,
		.flags = DRM_MODE_FLAG_NHSYNC | DRM_MODE_FLAG_PVSYNC | DRM_MODE_FLAG_DBLSCAN, .type = DRM_MODE_TYPE_USERDEF, .name = "320x200" };
	static const char *panels[] = { "eDP", "LVDS", "DSI", "DPI" };
	struct wlr_output *o = m->wlr_output;
	struct wlr_output_state state;
	struct wlr_output_mode *mode;

	if (!wlr_output_is_drm(o) || !o->enabled)
		return;
	for (size_t i = 0; i < LENGTH(panels); i++)
		if (!strncmp(o->name, panels[i], strlen(panels[i])))
			return;
	wl_list_for_each(mode, &o->modes, link)
		if (mode->width == 320 && mode->height == 200)
			return;
	if (!(mode = wlr_drm_connector_add_mode(o, &vga)))
		return;
	wlr_output_state_init(&state);
	wlr_output_state_set_mode(&state, mode);
	if (wlr_output_test_state(o, &state)) {
		m->vgamode = mode;
		wl_list_remove(&mode->link);
		wl_list_insert(o->modes.prev, &mode->link);
	} else {
		wl_list_remove(&mode->link);
		wl_list_init(&mode->link);
	}
	wlr_output_state_finish(&state);
}

void
createmon(struct wl_listener *listener, void *data)
{
	/* This event is raised by the backend when a new output (aka a display or
	 * monitor) becomes available. */
	struct wlr_output *wlr_output = data;
	const MonitorRule *r;
	size_t i;
	struct wlr_output_state state;
	Monitor *m;

	if (!wlr_output_init_render(wlr_output, alloc, drw))
		return;

	m = wlr_output->data = ecalloc(1, sizeof(*m));
	m->wlr_output = wlr_output;

	for (i = 0; i < LENGTH(m->layers); i++)
		wl_list_init(&m->layers[i]);

	wlr_output_state_init(&state);
	/* Initialize monitor state using configured rules */
	m->manytags = 1;
	m->tagset[0] = m->tagset[1] = onetag ? TAGMASK : 1;
	for (r = monrules; r < END(monrules); r++) {
		if (!r->name || strstr(wlr_output->name, r->name)) {
			m->m.x = r->x;
			m->m.y = r->y;
			m->mfact = r->mfact;
			m->nmaster = r->nmaster;
			m->lt[0] = r->lt;
			m->lt[1] = &layouts[LENGTH(layouts) > 1 && r->lt != &layouts[1]];
			strncpy(m->ltsymbol, m->lt[m->sellt]->symbol, sizeof(m->ltsymbol));
			m->rulescale = r->scale;
			wlr_output_state_set_transform(&state, r->rr);
			break;
		}
	}
	if (wlr_output_is_drm(wlr_output))
		wlr_output_state_set_transform(&state, wlr_drm_connector_get_panel_orientation(wlr_output));
	savedrotation(wlr_output->name, &state);
	confmon(m);

	/* The mode is a tuple of (width, height, refresh rate), and each
	 * monitor supports only a specific set of modes. We just pick the
	 * monitor's preferred mode; a more sophisticated compositor would let
	 * the user configure it. */
	wlr_output_state_set_enabled(&state, 1);
	if (!usablemode(wlr_output, &state)) {
		wlr_log(WLR_ERROR, "no usable mode for output %s, leaving it off", wlr_output->name);
		wlr_output_state_finish(&state);
		wlr_output->data = NULL;
		free(m);
		return;
	}
	if (!(state.committed & WLR_OUTPUT_STATE_MODE))
		wlr_output_state_set_scale(&state, monscale(m, wlr_output->width, wlr_output->height));
	else if (state.mode_type == WLR_OUTPUT_STATE_MODE_FIXED)
		wlr_output_state_set_scale(&state, monscale(m, state.mode->width, state.mode->height));
	else
		wlr_output_state_set_scale(&state, monscale(m, state.custom_mode.width, state.custom_mode.height));
	if (!wlr_output_test_state(wlr_output, &state))
		wlr_output_state_set_scale(&state, 1);

	/* Set up event listeners */
	LISTEN(&wlr_output->events.frame, &m->frame, rendermon);
	LISTEN(&wlr_output->events.destroy, &m->destroy, cleanupmon);
	LISTEN(&wlr_output->events.request_state, &m->request_state, requestmonstate);

	wlr_output_state_set_enabled(&state, 1);
	wlr_output_commit_state(wlr_output, &state);
	wlr_output_state_finish(&state);
	vgamode(m);

	if (!(m->drw = drwl_create()))
		die("failed to create drwl context");

	m->scene_buffer = wlr_scene_buffer_create(layers[LyrBottom], NULL);
	m->scene_buffer->point_accepts_input = baracceptsinput;
	updatebar(m);

	wl_list_insert(&mons, &m->link);
	drawbars();

	/* The xdg-protocol specifies:
	 *
	 * If the fullscreened surface is not opaque, the compositor must make
	 * sure that other screen content not part of the same surface tree (made
	 * up of subsurfaces, popups or similarly coupled surfaces) are not
	 * visible below the fullscreened surface.
	 *
	 */
	/* updatemons() will resize and set correct position */
	m->fullscreen_bg = wlr_scene_rect_create(layers[LyrFS], 0, 0, fullscreen_bg);
	wlr_scene_node_set_enabled(&m->fullscreen_bg->node, 0);
	for (i = 0; i < LENGTH(m->sides); i++) {
		m->sides[i] = wlr_scene_rect_create(layers[LyrBlock], 0, 0, (float[4]){ 0, 0, 0, 1 });
		wlr_scene_node_set_enabled(&m->sides[i]->node, 0);
	}

	/* Adds this to the output layout in the order it was configured.
	 *
	 * The output layout utility automatically adds a wl_output global to the
	 * display, which Wayland clients can see to find out information about the
	 * output (such as DPI, scale factor, manufacturer, etc).
	 */
	m->scene_output = wlr_scene_output_create(scene, wlr_output);
	if (m->m.x == -1 && m->m.y == -1)
		wlr_output_layout_add_auto(output_layout, wlr_output);
	else
		wlr_output_layout_add(output_layout, wlr_output, m->m.x, m->m.y);

	if (monunplugged && !oneprogram && !npads && !kbletters() && !havekeypad() && wl_list_empty(&pointerdevs))
		spawn(&(Arg){.v = (const char *[]){ "tinyhat-autobluetooth", NULL }});
	monunplugged = 0;
}

int
usablemode(struct wlr_output *wlr_output, struct wlr_output_state *state)
{
	static const int sizes[][2] = { { 1280, 800 }, { 1024, 768 }, { 800, 600 }, { 640, 480 } };
	struct wlr_output_mode *preferred = wlr_output_preferred_mode(wlr_output), *mode;

	if (preferred) {
		wlr_output_state_set_mode(state, preferred);
		if (wlr_output_test_state(wlr_output, state))
			return 1;
	}
	wl_list_for_each(mode, &wlr_output->modes, link) {
		if (mode == preferred)
			continue;
		wlr_output_state_set_mode(state, mode);
		if (wlr_output_test_state(wlr_output, state))
			return 1;
	}
	state->committed &= ~WLR_OUTPUT_STATE_MODE;
	if (wlr_output->width > 0 && wlr_output->height > 0 && wlr_output_test_state(wlr_output, state))
		return 1;
	for (size_t i = 0; i < LENGTH(sizes); i++) {
		wlr_output_state_set_custom_mode(state, sizes[i][0], sizes[i][1], 0);
		if (wlr_output_test_state(wlr_output, state))
			return 1;
	}
	return 0;
}

void
createnotify(struct wl_listener *listener, void *data)
{
	/* This event is raised when a client creates a new toplevel (application window). */
	struct wlr_xdg_toplevel *toplevel = data;
	Client *c = NULL;

	/* Allocate a Client for this surface */
	c = toplevel->base->data = ecalloc(1, sizeof(*c));
	c->surface.xdg = toplevel->base;
	c->bw = borderpx;

	LISTEN(&toplevel->base->surface->events.commit, &c->commit, commitnotify);
	LISTEN(&toplevel->base->surface->events.map, &c->map, mapnotify);
	LISTEN(&toplevel->base->surface->events.unmap, &c->unmap, unmapnotify);
	LISTEN(&toplevel->events.destroy, &c->destroy, destroynotify);
	LISTEN(&toplevel->events.request_fullscreen, &c->fullscreen, fullscreennotify);
	LISTEN(&toplevel->events.request_maximize, &c->maximize, maximizenotify);
	LISTEN(&toplevel->events.request_move, &c->request_move, requestmove);
	LISTEN(&toplevel->events.request_resize, &c->request_resize, requestresize);
	LISTEN(&toplevel->events.set_title, &c->set_title, updatetitle);
}

void
createpointer(struct wlr_pointer *pointer)
{
	struct libinput_device *device;
	if (wlr_input_device_is_libinput(&pointer->base)
			&& (device = wlr_libinput_get_device_handle(&pointer->base))) {
		PointerDev *p = ecalloc(1, sizeof(*p));
		p->device = device;
		wl_list_insert(&pointerdevs, &p->link);
		LISTEN(&pointer->base.events.destroy, &p->destroy, destroypointerdev);
		configpointer(device);
		if (event_loop)
			handheldupdate();
	}

	wlr_cursor_attach_input_device(cursor, &pointer->base);
}

void
createpointerconstraint(struct wl_listener *listener, void *data)
{
	PointerConstraint *pointer_constraint = ecalloc(1, sizeof(*pointer_constraint));
	pointer_constraint->constraint = data;
	LISTEN(&pointer_constraint->constraint->events.destroy,
			&pointer_constraint->destroy, destroypointerconstraint);
}

void
createpopup(struct wl_listener *listener, void *data)
{
	/* This event is raised when a client (either xdg-shell or layer-shell)
	 * creates a new popup. */
	struct wlr_xdg_popup *popup = data;
	LISTEN_STATIC(&popup->base->surface->events.commit, commitpopup);
}

void
cursorconstrain(struct wlr_pointer_constraint_v1 *constraint)
{
	if (active_constraint == constraint)
		return;

	if (active_constraint)
		wlr_pointer_constraint_v1_send_deactivated(active_constraint);

	active_constraint = constraint;
	wlr_pointer_constraint_v1_send_activated(constraint);
}

void
cursorframe(struct wl_listener *listener, void *data)
{
	/* This event is forwarded by the cursor when a pointer emits a frame
	 * event. Frame events are sent after regular pointer events to group
	 * multiple events together. For instance, two axis events may happen at the
	 * same time, in which case a frame event won't be sent in between. */
	/* Notify the client with pointer focus of the frame event. */
	wlr_seat_pointer_notify_frame(seat);
}

void
cursorwarptohint(void)
{
	Client *c = NULL;
	double sx = active_constraint->current.cursor_hint.x;
	double sy = active_constraint->current.cursor_hint.y;

	toplevel_from_wlr_surface(active_constraint->surface, &c, NULL);
	if (c && active_constraint->current.cursor_hint.enabled) {
		wlr_cursor_warp(cursor, NULL, sx + c->geom.x + c->bw, sy + c->geom.y + c->bw);
		wlr_seat_pointer_warp(active_constraint->seat, sx, sy);
	}
}

void
destroydecoration(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, destroy_decoration);
	c->decoration = NULL;
	c->winetitle = 0;

	wl_list_remove(&c->destroy_decoration.link);
	wl_list_remove(&c->set_decoration_mode.link);
}

void
destroydragicon(struct wl_listener *listener, void *data)
{
	/* Focus enter isn't sent during drag, so refocus the focused node. */
	focusclient(focustop(selmon), 1);
	motionnotify(0, NULL, 0, 0, 0, 0);
	wl_list_remove(&listener->link);
	free(listener);
}

void
destroyidleinhibitor(struct wl_listener *listener, void *data)
{
	/* `data` is the wlr_surface of the idle inhibitor being destroyed,
	 * at this point the idle inhibitor is still in the list of the manager */
	checkidleinhibitor(wlr_surface_get_root_surface(data));
	wl_list_remove(&listener->link);
	free(listener);
}

void
destroylayersurfacenotify(struct wl_listener *listener, void *data)
{
	LayerSurface *l = wl_container_of(listener, l, destroy);

	wl_list_remove(&l->link);
	wl_list_remove(&l->destroy.link);
	wl_list_remove(&l->unmap.link);
	wl_list_remove(&l->surface_commit.link);
	wlr_scene_node_destroy(&l->scene->node);
	wlr_scene_node_destroy(&l->popups->node);
	free(l);
}

void
destroylock(SessionLock *lock, int unlock)
{
	wlr_seat_keyboard_notify_clear_focus(seat);
	if ((locked = !unlock))
		goto destroy;

	wlr_scene_node_set_enabled(&locked_bg->node, 0);

	focusclient(focustop(selmon), 0);
	motionnotify(0, NULL, 0, 0, 0, 0);

destroy:
	wl_list_remove(&lock->new_surface.link);
	wl_list_remove(&lock->unlock.link);
	wl_list_remove(&lock->destroy.link);

	wlr_scene_node_destroy(&lock->scene->node);
	cur_lock = NULL;
	free(lock);
}

void
destroylocksurface(struct wl_listener *listener, void *data)
{
	Monitor *m = wl_container_of(listener, m, destroy_lock_surface);
	struct wlr_session_lock_surface_v1 *surface, *lock_surface = m->lock_surface;

	m->lock_surface = NULL;
	wl_list_remove(&m->destroy_lock_surface.link);

	if (lock_surface->surface != seat->keyboard_state.focused_surface)
		return;

	if (locked && cur_lock && !wl_list_empty(&cur_lock->surfaces)) {
		surface = wl_container_of(cur_lock->surfaces.next, surface, link);
		client_notify_enter(surface->surface, seatkeyboard());
	} else if (!locked) {
		focusclient(focustop(selmon), 1);
	} else {
		wlr_seat_keyboard_clear_focus(seat);
	}
}

void
destroynotify(struct wl_listener *listener, void *data)
{
	/* Called when the xdg_toplevel is destroyed. */
	Client *c = wl_container_of(listener, c, destroy);
	if (c == closingclient)
		closingclient = NULL;
	wl_list_remove(&c->destroy.link);
	wl_list_remove(&c->set_title.link);
	wl_list_remove(&c->fullscreen.link);
#ifdef XWAYLAND
	if (c->type != XDGShell) {
		wl_list_remove(&c->activate.link);
		wl_list_remove(&c->associate.link);
		wl_list_remove(&c->configure.link);
		wl_list_remove(&c->dissociate.link);
		wl_list_remove(&c->set_geometry.link);
		wl_list_remove(&c->set_hints.link);
	} else
#endif
	{
		wl_list_remove(&c->commit.link);
		wl_list_remove(&c->map.link);
		wl_list_remove(&c->unmap.link);
		wl_list_remove(&c->maximize.link);
		wl_list_remove(&c->request_move.link);
		wl_list_remove(&c->request_resize.link);
		if (c->decoration) {
			wl_list_remove(&c->set_decoration_mode.link);
			wl_list_remove(&c->destroy_decoration.link);
		}
	}
	free(c);
	wl_event_loop_add_idle(event_loop, trimheap, NULL);
}

static void
trimheap(void *data)
{
	malloc_trim(0);
}

void
destroypointerconstraint(struct wl_listener *listener, void *data)
{
	PointerConstraint *pointer_constraint = wl_container_of(listener, pointer_constraint, destroy);

	if (active_constraint == pointer_constraint->constraint) {
		cursorwarptohint();
		active_constraint = NULL;
	}

	wl_list_remove(&pointer_constraint->destroy.link);
	free(pointer_constraint);
}

void
destroysessionlock(struct wl_listener *listener, void *data)
{
	SessionLock *lock = wl_container_of(listener, lock, destroy);
	destroylock(lock, 0);
}

void
destroykeyboardgroup(struct wl_listener *listener, void *data)
{
	KeyboardGroup *group = wl_container_of(listener, group, destroy);
	wl_event_source_remove(group->key_repeat_source);
	wl_list_remove(&group->key.link);
	wl_list_remove(&group->modifiers.link);
	wl_list_remove(&group->destroy.link);
	wlr_keyboard_group_destroy(group->wlr_group);
	if (group != kb_group && !seat->keyboard_state.keyboard)
		wlr_seat_set_keyboard(seat, &kb_group->wlr_group->keyboard);
	free(group);
}

Monitor *
dirtomon(enum wlr_direction dir)
{
	struct wlr_output *next;
	if (!wlr_output_layout_get(output_layout, selmon->wlr_output))
		return selmon;
	if ((next = wlr_output_layout_adjacent_output(output_layout,
			dir, selmon->wlr_output, selmon->m.x, selmon->m.y)))
		return next->data;
	if ((next = wlr_output_layout_farthest_output(output_layout,
			dir ^ (WLR_DIRECTION_LEFT | WLR_DIRECTION_RIGHT |
					WLR_DIRECTION_UP | WLR_DIRECTION_DOWN),
			selmon->wlr_output, selmon->m.x, selmon->m.y)))
		return next->data;
	return selmon;
}

static void
inkrect(Monitor *m, uint32_t color, int x0, int y0, int x1, int y1)
{
	uint32_t scheme[3] = { color, color, color };
	if (x1 <= x0 || y1 <= y0)
		return;
	drwl_setscheme(m->drw, scheme);
	drwl_rect(m->drw, x0, y0, x1 - x0, y1 - y0, 1, 0);
}

static int
sticktick(void *data)
{
	char target[PATH_MAX];
	if (readlink("/run/tinyhat/bootdisk", target, sizeof(target)) > 0 && access("/run/tinyhat/bootdisk", F_OK)) {
		stickgone = 1;
		wallupdate();
		drawbars();
		tipupdate();
		return 0;
	}
	wl_event_source_timer_update(sticktimer, 1000);
	return 0;
}

static void
drawlogo(Monitor *m)
{
	static const int hat[][5] = {
		{ 0, 8, 6, 24, 17 }, { 1, 8, 17, 24, 19 }, { 0, 8, 19, 24, 25 }, { 0, 2, 22, 30, 25 },
	};
	static const int hop[HatFrames + 1] = { 0, 2, 2, -1, -3, -4, -3, -1, 1, 0 };
	int h = m->b.height, s = h * 5 / 8, ox = (MENUW(m) - 28 * s / 19) / 2, oy = (h - s) / 2, dx, dy;
	double chaos = shakeoffset(m, s, &dx, &dy), wriggle = loadoffset(m, s, &dx, &dy);
	ox += dx;
	oy += dy;
	if (hatframe) {
		int u = MAX(1, s / 12);
		oy += hop[hatframe] * u / 2;
		if (hatframe <= 2)
			ox += u / 2;
	}
	if (stickgone) {
		static const char *power[] = { "....X....", ".X..X..X.", "X...X...X", "X...X...X", "X.......X", "X.......X", ".X.....X.", "..XXXXX.." };
		int px = MAX(1, s / 8), hx = (MENUW(m) - 9 * px) / 2, hy = (h - 8 * px) / 2;
		for (int r = 0; r < 8; r++)
			for (int c = 0; c < 9; c++)
				if (power[r][c] == 'X')
					inkrect(m, hatframe ? 0xffffffff : HATHIGHLIGHT, hx + c * px, hy + r * px, hx + (c + 1) * px, hy + (r + 1) * px);
		return;
	}
	if (heartlogo) {
		static const char *heart[] = { ".XX...XX.", "XXXX.XXXX", "XXXXXXXXX", "XXXXXXXXX", ".XXXXXXX.", "..XXXXX..", "...XXX...", "....X...." };
		int px = MAX(1, s / 8), hx = (MENUW(m) - 9 * px) / 2 + (ox - (MENUW(m) - 28 * s / 19) / 2), hy = (h - 8 * px) / 2 + (oy - (h - s) / 2);
		for (int r = 0; r < 8; r++) {
			int rr = logoflip ? 7 - r : r;
			for (int c = 0; c < 9; c++)
				if (heart[rr][c] == 'X')
					inkrect(m, hatframe ? 0xffffffff : rr < 2 && (c == 1 || c == 6) ? HATHIGHLIGHT : 0xd0304aff,
						hx + c * px, hy + r * px, hx + (c + 1) * px, hy + (r + 1) * px);
		}
	} else {
		for (int r = 0; r < 4; r++) {
			int y0 = (hat[r][2] - 6) * s / 19, y1 = (hat[r][4] - 6) * s / 19;
			int rx = ox + (int)lround(chaos * s / 8.0 * sin((nowms() - shakestart) * 0.06 + r * 1.7) + wriggle * s / 9.0 * sin(loadphase * 1.3 + r * 1.7));
			if (logoflip) {
				int t = s - y1;
				y1 = s - y0;
				y0 = t;
			}
			inkrect(m, hatframe ? 0xffffffff : hat[r][0] ? 0x494949ff : HATRGBA, rx + (hat[r][1] - 2) * s / 19, oy + y0,
				rx + (hat[r][3] - 2) * s / 19, oy + y1);
		}
	}
	/* Running from RAM: a small cyan feather next to the hat, for the lighter and faster system */
	if (live) {
		static const char *feather[] = { "..c", ".tc", "tc.", "c.." };
		int px = MAX(1, s / 10), fx = ox + 28 * s / 19 + px, fy = oy + 16 * s / 19 - 4 * px;
		for (int r = 0; r < 4; r++)
			for (int c = 0; c < 3; c++)
				if (feather[r][c] != '.')
					inkrect(m, feather[r][c] == 'c' ? 0x7dcfffff : 0x1a9e96ff,
						fx + c * px, fy + r * px, fx + (c + 1) * px, fy + (r + 1) * px);
	}
}

static void
togglehatload(const Arg *arg)
{
	hatload = !hatload;
	statewrite("hat-load", hatload);
	loadlevel = hatload ? 0.7 : 0;
	if (hatload)
		loadtick(NULL);
	drawbars();
}

static int
inpoly(const double (*pt)[2], int n, double x, double y)
{
	int in = 0;
	for (int i = 0, j = n - 1; i < n; j = i++)
		if ((pt[i][1] > y) != (pt[j][1] > y)
				&& x < (pt[j][0] - pt[i][0]) * (y - pt[i][1]) / (pt[j][1] - pt[i][1]) + pt[i][0])
			in = !in;
	return in;
}

static double
polydist(const double (*pt)[2], int n, double x, double y)
{
	double best = 1e9;
	for (int i = 0, j = n - 1; i < n; j = i++) {
		double ex = pt[i][0] - pt[j][0], ey = pt[i][1] - pt[j][1];
		double t = ((x - pt[j][0]) * ex + (y - pt[j][1]) * ey) / (ex * ex + ey * ey);
		t = t < 0 ? 0 : t > 1 ? 1 : t;
		best = MIN(best, hypot(x - pt[j][0] - t * ex, y - pt[j][1] - t * ey));
	}
	return best;
}

static int
inflame(double x, double y, double cx, double base, double r, double tip)
{
	double t;
	if (hypot(x - cx, y - base) < r)
		return 1;
	if (y < tip || y > base)
		return 0;
	t = (base - y) / (base - tip);
	return fabs(x - cx - r * 0.35 * t) < r * pow(1 - t, 1.1);
}

/* The color of the status icon at (x, y), in units of the icon height, or 0 where it is see-through */
static double
segdist(double x, double y, double x0, double y0, double x1, double y1)
{
	double vx = x1 - x0, vy = y1 - y0, t = ((x - x0) * vx + (y - y0) * vy) / (vx * vx + vy * vy);
	t = MAX(0, MIN(1, t));
	return hypot(x - x0 - t * vx, y - y0 - t * vy);
}

static int
injack(double dx, double y, double in)
{
	return (dx < 0.47 - in && y >= 0.08 + in && y < 0.70 - in) || (dx < 0.23 - in && y >= 0.5 && y < 0.94 - in);
}

static uint32_t
iconpixel(int kind, int arg, double x, double y)
{
	static const double bolt[][2] = {
		{ 0.78, 0.04 }, { 0.46, 0.56 }, { 0.65, 0.56 }, { 0.56, 0.96 }, { 0.90, 0.42 }, { 0.71, 0.42 },
	};
	uint32_t fg = colors[SchemeStatus][0], red = 0xf7768eff;
	double dx, dy, d;
	switch (kind) {
	case 'V':
	case 'M':
		if (x >= 0.06 && x < 0.32 && y >= 0.34 && y < 0.66)
			return fg;
		if (x >= 0.30 && x < 0.58 && fabs(y - 0.5) < 0.16 + (x - 0.30) / 0.28 * 0.32)
			return fg;
		if (kind == 'M') {
			dx = x - 0.85;
			dy = y - 0.5;
			return fabs(dx) < 0.19 && fabs(dy) < 0.19 && (fabs(dx - dy) < 0.08 || fabs(dx + dy) < 0.08) ? red : 0;
		}
		dx = x - 0.5;
		dy = y - 0.5;
		d = hypot(dx, dy);
		if (dx <= 0 || fabs(dy) > dx * 1.2)
			return 0;
		return (arg > 0 && fabs(d - 0.25) < 0.055) || (arg >= 50 && fabs(d - 0.47) < 0.055) ? fg : 0;
	case 'T': {
		double cx = 0.475, t = 0.065;
		uint32_t c = arg <= 0 ? 0x565f89ff : fg;
		if (arg >= 2 && (hypot(x - cx + 0.40, y - 0.5) < 0.075 || hypot(x - cx - 0.40, y - 0.5) < 0.075))
			return 0x7aa2f7ff;
		if (segdist(x, y, cx, 0.06, cx, 0.94) < t || segdist(x, y, cx, 0.06, cx + 0.25, 0.28) < t
				|| segdist(x, y, cx + 0.25, 0.28, cx - 0.25, 0.72) < t || segdist(x, y, cx, 0.94, cx + 0.25, 0.72) < t
				|| segdist(x, y, cx + 0.25, 0.72, cx - 0.25, 0.28) < t)
			return c;
		return 0;
	}
	case 'B':
	case 'C': {
		int level = arg < 10 ? 0 : arg < 35 ? 1 : arg < 60 ? 2 : arg < 85 ? 3 : 4;
		double th = 0.085, x0 = 0.04, x1 = 1.30, y0 = 0.22, y1 = 0.78;
		double fx0 = x0 + th + 0.06, fx1 = x1 - th - 0.06;
		if (kind == 'C') {
			if (inpoly(bolt, LENGTH(bolt), x, y))
				return 0xffe066ff;
			if (polydist(bolt, LENGTH(bolt), x, y) < 0.07)
				return colors[SchemeStatus][1];
		}
		if (x >= x0 && x < x1 && y >= y0 && y < y1
				&& !(x >= x0 + th && x < x1 - th && y >= y0 + th && y < y1 - th))
			return level || kind == 'C' ? fg : red;
		if (x >= x1 && x < x1 + 0.12 && y >= 0.38 && y < 0.62)
			return level || kind == 'C' ? fg : red;
		if (x >= fx0 && x < fx0 + (fx1 - fx0) * level / 4 && y >= y0 + th + 0.06 && y < y1 - th - 0.06)
			return level <= 1 && kind != 'C' ? red : fg;
		return 0;
	}
	case 'G': {
		static const int stones[][2] = { { 1, 0 }, { 2, 1 }, { 0, 2 }, { 1, 2 }, { 2, 2 } };
		double c = 0.92 / 3, gx = (x - 0.04) / c, gy = (y - 0.04) / c;
		for (size_t i = 0; i < LENGTH(stones); i++)
			if (hypot(gx - stones[i][0] - 0.5, gy - stones[i][1] - 0.5) < 0.36)
				return fg;
		if (gx >= -0.06 && gx <= 3.06 && gy >= -0.06 && gy <= 3.06
				&& (fabs(gx - round(gx)) < 0.06 || fabs(gy - round(gy)) < 0.06))
			return colors[SchemeStatus][2];
		return 0;
	}
	case 'J': {
		double bx = x < 0.42 ? 0.42 : x > 1.08 ? 1.08 : x;
		int body = hypot(x - bx, (y - 0.47) * 1.15) < 0.32 || hypot(x - 0.36, y - 0.7) < 0.2 || hypot(x - 1.14, y - 0.7) < 0.2;
		if (!body || y < 0.12)
			return 0;
		if ((fabs(x - 0.42) < 0.05 && fabs(y - 0.47) < 0.15) || (fabs(y - 0.47) < 0.05 && fabs(x - 0.42) < 0.15))
			return 0;
		if (hypot(x - 1.0, y - 0.38) < 0.065 || hypot(x - 1.13, y - 0.53) < 0.065)
			return 0;
		return fg;
	}
	case 'W':
		if (arg == 3) {
			dx = fabs(x - 0.575);
			if (injack(dx, y, 0) && !injack(dx, y, 0.08))
				return fg;
			return y >= 0.16 && y < 0.42 && (fabs(dx - 0.09) < 0.036 || fabs(dx - 0.265) < 0.036) ? fg : 0;
		}
		if (arg == 4) {
			dx = fabs(x - 0.575);
			dy = 0.46 - y;
			d = hypot(dx, dy);
			if (dy > 0 && dx <= dy * 1.05 && (fabs(d - 0.19) < 0.06 || fabs(d - 0.40) < 0.06))
				return fg;
			dx /= 0.62;
			dy = (y - 0.45) / 0.58;
			return injack(dx, dy, 0) && !(dy < 0.36 && fabs(dx - 0.16) < 0.075) ? fg : 0;
		}
		if (!arg && (d = segdist(x, y, 0.2, 0.94, 0.95, 0.06)) < 0.12)
			return d < 0.06 ? red : 0;
		dx = x - 0.575;
		dy = 0.86 - y;
		d = hypot(dx, dy);
		if (d < 0.1)
			return arg ? fg : 0x565f89ff;
		if (!(dy > 0 && fabs(dx) <= dy * 1.05))
			return 0;
		if (fabs(d - 0.42) < 0.075)
			return arg ? fg : 0x565f89ff;
		return fabs(d - 0.74) < 0.075 ? (arg >= 2 ? fg : 0x565f89ff) : 0;
	case 'S':
		dx = x - 0.5;
		dy = y - 0.5;
		d = hypot(dx, dy);
		if (fabs(d - 0.42) < 0.06)
			return fg;
		if (d < 0.42 && (fabs(dy) < 0.035 || fabs(hypot(dx / 0.2, dy / 0.42) - 1) < 0.16))
			return fg;
		return 0;
	case 'K':
		if (arg & 2 && (d = hypot(x - 1.17, y - 0.16)) < 0.2)
			return d < 0.13 ? 0x9ece6aff : 0;
		if (!(arg & 1) && (d = segdist(x, y, 0.2, 0.97, 1.1, 0.03)) < 0.1)
			return d < 0.05 ? fg : 0;
		if (x >= 0.04 && x < 1.26 && y >= 0.12 && y < 0.88 && !(x >= 0.11 && x < 1.19 && y >= 0.19 && y < 0.81))
			return fg;
		if (segdist(x, y, 0.28, 0.33, 0.52, 0.5) < 0.05 || segdist(x, y, 0.52, 0.5, 0.28, 0.67) < 0.05)
			return fg;
		return x >= 0.62 && x < 0.95 && y >= 0.62 && y < 0.69 ? fg : 0;
	case 'F': {
		uint32_t c = fg;
		double a, k = arg == 'c' ? 0.42 : arg == 'm' ? 0.68 : 1.0;
		dx = (x - 0.5) / k;
		dy = (y - 0.5) / k;
		d = hypot(dx, dy);
		if (d < 0.1)
			return c;
		if (d < 0.14 || d > 0.47)
			return 0;
		a = fmod(atan2(dy, dx) - d * 2.2 + 62.83185307, 2.09439510);
		return a < 0.95 ? c : 0;
	}
	case 'I': {
		static const char *rows[] = {
			"..X.....X..", "...X...X...", "..XXXXXXX..", ".XX.XXX.XX.",
			"XXXXXXXXXXX", "X.XXXXXXX.X", "X.X.....X.X", "...XX.XX...",
		};
		int col = (int)floor((x - 0.04) / 0.11), row = (int)floor((y - 0.06) / 0.11);
		if (col < 0 || col > 10 || row < 0 || row > 7 || rows[row][col] != 'X')
			return 0;
		return arg ? fg : 0x565f89ff;
	}
	case 'Q':
		d = hypot(x - 0.5, y - 0.5);
		if ((d > 0.37 && d < 0.46) || hypot(x - 0.5, y - 0.3) < 0.07 || (fabs(x - 0.5) < 0.055 && y > 0.41 && y < 0.74))
			return arg ? fg : 0x565f89ff;
		return 0;
	case 'A':
		if (y < 0.08 || y > 0.92 || fabs(x - 0.5) > (y - 0.08) / 0.84 * 0.48 + 0.02)
			return 0;
		return fabs(x - 0.5) < 0.055 && ((y > 0.36 && y < 0.66) || (y > 0.73 && y < 0.83)) ? 0x1a1b26ff : 0xe0af68ff;
	case 'H':
		if (inflame(x, y, 0.40, 0.78, 0.13, 0.50))
			return 0xffe066ff;
		if (inflame(x, y, 0.40, 0.72, 0.22, 0.28))
			return 0xff9e3bff;
		if (inflame(x, y, 0.40, 0.66, 0.32, 0.02))
			return 0xe0452aff;
		return 0;
	}
	return 0;
}

static int
iconpx(Monitor *m, int kind)
{
	int s = m->b.height * 5 / 8;
	return (int)ceil(s * (kind == 'B' || kind == 'C' ? 1.45 : kind == 'J' ? 1.5 : kind == 'H' ? 0.8 : kind == 'G' || kind == 'S' || kind == 'F' ? 1.0
		: kind == 'W' ? 1.15 : kind == 'K' ? 1.3 : kind == 'T' ? 0.95 : kind == 'I' ? 1.3 : kind == 'Q' ? 1.0 : 1.08));
}

static void
iconspan(Monitor *m, int kind, int *l, int *r)
{
	static struct { int s, l, r; } cache[128];
	static const int args[] = { 0, 1, 2, 3, 4, 25, 50, 75, 100, 'c', 'm' };
	int s = m->b.height * 5 / 8, w = iconpx(m, kind), k = kind & 127;
	if (cache[k].s != s) {
		cache[k].s = s;
		cache[k].l = w;
		cache[k].r = -1;
		for (int px = 0; px < w; px++)
			for (int py = 0; py < s && (px < cache[k].l || px > cache[k].r); py++)
				for (int i = 0; i < 16; i++) {
					double fx = (px + (i % 4 + 0.5) / 4) / s, fy = (py + (i / 4 + 0.5) / 4) / s;
					size_t a;
					for (a = 0; a < LENGTH(args) && !iconpixel(kind, args[a], fx, fy); a++);
					if (a < LENGTH(args)) {
						cache[k].l = MIN(cache[k].l, px);
						cache[k].r = MAX(cache[k].r, px);
						break;
					}
				}
		if (cache[k].r < cache[k].l) {
			cache[k].l = 0;
			cache[k].r = w - 1;
		}
	}
	*l = cache[k].l;
	*r = cache[k].r;
}

/* Draw a status icon straight into the bar, antialiased with 4x4 samples per pixel */
static void
drawicon(Monitor *m, int x, int kind, int arg)
{
	pixman_image_t *img = m->drw->image;
	uint32_t *data = pixman_image_get_data(img), bg = colors[SchemeStatus][1];
	int stride = pixman_image_get_stride(img) / 4, iw = pixman_image_get_width(img), ih = pixman_image_get_height(img);
	int s = m->b.height * 5 / 8, oy = (m->b.height - s) / 2 + iconlift, l, w;
	iconspan(m, kind, &l, &w);
	w++;
	x -= l;
	for (int py = 0; py < s; py++)
		for (int px = l; px < w; px++) {
			unsigned int r = 0, g = 0, b = 0;
			if (x + px < 0 || x + px >= iw || oy + py < 0 || oy + py >= ih)
				continue;
			for (int i = 0; i < 16; i++) {
				uint32_t c = iconpixel(kind, arg, (px + (i % 4 + 0.5) / 4) / s, (py + (i / 4 + 0.5) / 4) / s);
				c = c ? (iconwhite ? 0xffffffff : c) : bg;
				r += c >> 24;
				g += c >> 16 & 0xff;
				b += c >> 8 & 0xff;
			}
			data[(oy + py) * stride + x + px] = 0xff000000 | (r / 16) << 16 | (g / 16) << 8 | b / 16;
		}
}

static int
statuskind(const char *item)
{
	return item[0] && strchr("VMBCHWSKFTA", item[0]) && (!item[1] || item[1] == ' ') ? item[0] : 0;
}

static int
iconw(Monitor *m, int kind)
{
	int l, r;
	iconspan(m, kind, &l, &r);
	return r - l + 1;
}

static void
pngspan(Monitor *m, pixman_image_t *src, int *l, int *r)
{
	uint32_t *sp = pixman_image_get_data(src);
	int sw = pixman_image_get_width(src), sh = pixman_image_get_height(src), sstride = pixman_image_get_stride(src) / 4;
	int s = m->b.height * 5 / 8, minx = sw, maxx = -1;
	double scale = (double)MAX(sw, sh) / s, ox = (s - sw / scale) / 2;
	for (int y = 0; y < sh; y++)
		for (int x = 0; x < sw; x++)
			if ((sp[y * sstride + x] >> 24) > 16) {
				minx = MIN(minx, x);
				maxx = MAX(maxx, x);
			}
	if (maxx < minx) {
		*l = 0;
		*r = s - 1;
		return;
	}
	*l = MAX(0, (int)floor(ox + minx / scale));
	*r = MIN(s - 1, (int)ceil(ox + (maxx + 1) / scale) - 1);
}

static int
launchiconw(Monitor *m, pixman_image_t *src)
{
	int l, r;
	if (!src)
		return iconw(m, 'G');
	pngspan(m, src, &l, &r);
	return r - l + 1;
}

static void
drawpng(Monitor *m, int x, pixman_image_t *src)
{
	pixman_image_t *img = m->drw->image;
	uint32_t *data = pixman_image_get_data(img), *sp = pixman_image_get_data(src), bg = colors[SchemeStatus][1];
	int stride = pixman_image_get_stride(img) / 4, iw = pixman_image_get_width(img), ih = pixman_image_get_height(img);
	int sw = pixman_image_get_width(src), sh = pixman_image_get_height(src), sstride = pixman_image_get_stride(src) / 4;
	int s = m->b.height * 5 / 8, oy = (m->b.height - s) / 2 + iconlift, l, w;
	double scale = (double)MAX(sw, sh) / s, ox = (s - sw / scale) / 2, oy2 = (s - sh / scale) / 2;
	pngspan(m, src, &l, &w);
	w++;
	x -= l;
	for (int py = 0; py < s; py++)
		for (int px = l; px < w; px++) {
			unsigned int r = 0, g = 0, b = 0;
			if (x + px < 0 || x + px >= iw || oy + py < 0 || oy + py >= ih)
				continue;
			for (int i = 0; i < 16; i++) {
				int sx = (int)((px + (i % 4 + 0.5) / 4 - ox) * scale), sy = (int)((py + (i / 4 + 0.5) / 4 - oy2) * scale);
				uint32_t c = sx >= 0 && sx < sw && sy >= 0 && sy < sh ? sp[sy * sstride + sx] : 0;
				unsigned int a = c >> 24;
				r += ((c >> 16 & 0xff) * a + (bg >> 24) * (255 - a)) / 255;
				g += ((c >> 8 & 0xff) * a + (bg >> 16 & 0xff) * (255 - a)) / 255;
				b += ((c & 0xff) * a + (bg >> 8 & 0xff) * (255 - a)) / 255;
			}
			data[(oy + py) * stride + x + px] = 0xff000000 | (r / 16) << 16 | (g / 16) << 8 | b / 16;
		}
}

static int
haskeybit(const char *caps, int bit)
{
	const int wordbits = (int)sizeof(unsigned long) * 8;
	const char *end = caps + strcspn(caps, "\n");
	int word = 0;
	while (end > caps) {
		const char *start = end;
		while (start > caps && start[-1] != ' ')
			start--;
		if (word == bit / wordbits) {
			char buf[32];
			snprintf(buf, sizeof(buf), "%.*s", (int)(end - start), start);
			return (int)((strtoul(buf, NULL, 16) >> (bit % wordbits)) & 1);
		}
		word++;
		end = start > caps ? start - 1 : caps;
	}
	return 0;
}

static int
padbuttons(const char *namepath)
{
	char path[PATH_MAX], caps[1024] = "";
	FILE *f;
	snprintf(path, sizeof(path), "%.*s/capabilities/key", (int)(strrchr(namepath, '/') - namepath), namepath);
	if (!(f = fopen(path, "r")))
		return 0;
	if (!fgets(caps, sizeof(caps), f))
		caps[0] = '\0';
	fclose(f);
	for (int bit = BTN_JOYSTICK; bit <= BTN_THUMBR; bit++)
		if (haskeybit(caps, bit))
			return 1;
	for (int bit = BTN_TRIGGER_HAPPY; bit <= BTN_TRIGGER_HAPPY40; bit++)
		if (haskeybit(caps, bit))
			return 1;
	return 0;
}

static int
havepad(void)
{
	glob_t g;
	int found = 0;
	if (glob("/sys/class/input/js*/device/name", 0, NULL, &g))
		return 0;
	for (size_t i = 0; i < g.gl_pathc && !found; i++)
		found = padbuttons(g.gl_pathv[i]);
	globfree(&g);
	return found;
}

static int
padcheck(void)
{
	static int hadpad;
	int pad = havepad(), any = pad || havekeypad();

	if (any && !hadpad)
		spawn(&(Arg){.v = (const char *[]){ "tinyhat-onscreen", NULL }});
	hadpad = any;
	return pad;
}

static int
sepw(Monitor *m)
{
	return MAX(1, m->b.height / 14);
}

static int
icongap(Monitor *m)
{
	int w = drwl_font_getwidth(m->drw, "  ");
	return MAX(1, COMPACT(m) ? w / 2 : w - (lowdpi(m) ? 3 : 0));
}

static int
nlaunchers(Monitor *m)
{
	Client *c;
	wl_list_for_each(c, &clients, link)
		if (c->ismaximized && VISIBLEON(c, m))
			return 0;
	return conf.nlaunch;
}

static int
launchw(Monitor *m)
{
	int w = 0, n = nlaunchers(m);
	for (int i = 0; i < n; i++)
		w += launchiconw(m, conf.launch[i].img) + icongap(m);
	return n ? w + sepw(m) + icongap(m) : 0;
}

static int
drawlaunchers(Monitor *m, int x)
{
	static const int hop[LaunchFrames + 1] = { 0, 2, 2, 0, -2, -3, -4, -4, -3, -2, 0, 1, 0 };
	m->nlaunch = nlaunchers(m);
	for (int i = 0; i < m->nlaunch; i++) {
		int lw = launchiconw(m, conf.launch[i].img);
		if (i)
			x += icongap(m);
		m->launchx[i] = x;
		iconwhite = launchframe && launchpressed == i;
		iconlift = iconwhite ? hop[launchframe] * MAX(1, m->b.height * 5 / 8 / 12) / 2 : 0;
		if (conf.launch[i].img)
			drawpng(m, x, conf.launch[i].img);
		else
			drawicon(m, x, 'G', 0);
		iconwhite = iconlift = 0;
		if (conf.launch[i].tooltip && m->ntips < (int)LENGTH(m->tips)) {
			snprintf(m->tips[m->ntips], sizeof(m->tips[0]), "%s", conf.launch[i].tooltip);
			m->tipx[m->ntips][0] = x;
			m->tipx[m->ntips][1] = x + lw;
			m->ntips++;
		}
		x += lw;
	}
	m->launchx[m->nlaunch] = x;
	if (!m->nlaunch)
		return x;
	drwl_setscheme(m->drw, colors[SchemeStatus]);
	{
		pixman_color_t clr = convert_color(colors[SchemeStatus][0]);
		int sh = m->drw->font->height * 3 / 4;
		x += icongap(m);
		pixman_image_fill_rectangles(PIXMAN_OP_SRC, m->drw->image, &clr, 1,
			&(pixman_rectangle16_t){ x, (m->b.height - sh) / 2, sepw(m), sh });
		x += sepw(m) + icongap(m);
	}
	return x;
}

static void
trayline(char *s)
{
	char name[128], path[192], icon[700];
	int n = 0, i;

	while (*s == ' ')
		s++;
	if (!*s) {
		for (i = 0; i < ntrayicons; i++)
			if (trayicons[i].img)
				pixman_image_unref(trayicons[i].img);
		ntrayicons = 0;
		return;
	}
	if (sscanf(s, "%127s %191s %n", name, path, &n) < 2)
		return;
	for (i = 0; i < ntrayicons; i++)
		if (!strncmp(trayicons[i].key, name, strlen(name)) && trayicons[i].key[strlen(name)] == ' '
				&& !strcmp(trayicons[i].key + strlen(name) + 1, path))
			break;
	if (!n || sscanf(s + n, "%699s", icon) != 1) {
		if (i < ntrayicons) {
			if (trayicons[i].img)
				pixman_image_unref(trayicons[i].img);
			memmove(&trayicons[i], &trayicons[i + 1], (ntrayicons - i - 1) * sizeof(trayicons[0]));
			ntrayicons--;
		}
		return;
	}
	if (i == ntrayicons) {
		if (ntrayicons == (int)LENGTH(trayicons))
			return;
		ntrayicons++;
		trayicons[i].img = NULL;
		snprintf(trayicons[i].key, sizeof(trayicons[i].key), "%s %s", name, path);
	}
	if (trayicons[i].img)
		pixman_image_unref(trayicons[i].img);
	trayicons[i].img = strcmp(icon, "-") ? wallload(icon) : NULL;
	s += n + strlen(icon);
	while (*s == ' ')
		s++;
	snprintf(trayicons[i].title, sizeof(trayicons[i].title), "%s", s);
}

static int
trayw(Monitor *m)
{
	int w = 0;
	for (int i = 0; i < ntrayicons; i++)
		w += launchiconw(m, trayicons[i].img) + icongap(m);
	return w;
}

static int
drawtray(Monitor *m, int x)
{
	m->ntray = ntrayicons;
	for (int i = 0; i < ntrayicons; i++) {
		int tw = launchiconw(m, trayicons[i].img);
		if (i)
			x += icongap(m);
		m->trayx[i] = x;
		if (trayicons[i].img)
			drawpng(m, x, trayicons[i].img);
		else
			drawicon(m, x, 'G', 0);
		if (trayicons[i].title[0] && m->ntips < (int)LENGTH(m->tips)) {
			snprintf(m->tips[m->ntips], sizeof(m->tips[0]), "%s", trayicons[i].title);
			m->tipx[m->ntips][0] = x;
			m->tipx[m->ntips][1] = x + tw;
			m->ntips++;
		}
		x += tw;
	}
	m->trayx[ntrayicons] = x;
	return ntrayicons ? x + icongap(m) : x;
}

static void
trayclicklast(const Arg *arg)
{
	if (ntrayicons)
		trayclick(ntrayicons - 1, BTN_LEFT);
}

static void
trayclick(int i, uint32_t button)
{
	char name[128], path[192], xs[16], ys[16];
	const char *which = button == BTN_RIGHT ? "right" : button == BTN_MIDDLE ? "middle" : "left";

	if (sscanf(trayicons[i].key, "%127s %191s", name, path) != 2)
		return;
	snprintf(xs, sizeof(xs), "%d", (int)cursor->x);
	snprintf(ys, sizeof(ys), "%d", (int)cursor->y);
	spawn(&(Arg){.v = (const char *[]){ "tinyhat-notify", "click", which, name, path, xs, ys, NULL }});
}

static void
toggleswapab(void)
{
	swapab = !swapab;
	statewrite("swap-ab", swapab);
	spawn(&(Arg){.v = (const char *[]){ "tinyhat-notice", swapab ? "A and B are swapped" : "A and B are not swapped", "3", NULL }});
	drawbars();
}

static void
padtip(Monitor *m, int x)
{
	if (m->ntips >= (int)LENGTH(m->tips))
		return;
	snprintf(m->tips[m->ntips], sizeof(m->tips[0]), "%s", swapab
		? "Reset A and B (currently swapped), middle click to test"
		: "Swap A and B (currently not swapped), middle click to test");
	m->tipx[m->ntips][0] = x;
	m->tipx[m->ntips][1] = x + iconw(m, 'J');
	m->ntips++;
}

static int
statusitems(Monitor *m, int x, char *s, int draw)
{
	int gap = icongap(m), space = drwl_font_getwidth(m->drw, " ");
	int launched = !nlaunchers(m), sep = 0, pad = padcheck();
	char *item = s, *next;

	for (int first = 1; item && *item; item = next, first = 0) {
		const char *text;
		int kind;
		if ((next = strchr(item, '\t')))
			*next++ = '\0';
		kind = statuskind(item);
		if (!launched && (kind || !next || !*next)) {
			if (!first)
				x += gap;
			x = draw ? drawlaunchers(m, x) : x + launchw(m);
			launched = sep = 1;
		}
		if (!first && !sep)
			x += gap;
		sep = 0;
		text = kind ? item + 1 + (item[1] == ' ') : item;
		if (pad && (kind == 'V' || kind == 'M')) {
			if (draw) {
				m->padx0 = x;
				drawicon(m, x, 'J', 0);
				m->padx1 = x + iconw(m, 'J');
				padtip(m, x);
			}
			x += iconw(m, 'J') + gap;
			pad = 0;
		}
		if (kind) {
			if (draw && (kind == 'V' || kind == 'M'))
				m->volx0 = x;
			if (draw && kind == 'F')
				m->fanx0 = x;
			if (draw && kind == 'T')
				m->btx0 = x;
			if (draw && kind == 'K')
				m->sshx0 = x;
			if (draw && kind == 'A')
				m->guardx0 = x;
			if (draw && kind == 'W')
				m->wifix0 = x;
			if (draw)
				drawicon(m, x, kind, kind == 'F' ? text[0] : atoi(text));
			if (draw && m->ntips < (int)LENGTH(m->tips)) {
				char *t = m->tips[m->ntips];
				switch (kind) {
				case 'W': {
					char ip[64] = "", wip[64] = "";
					int n = 0;
					if (atoi(text) == 4 && sscanf(text, "%*d %63s %63s %n", ip, wip, &n) == 2 && n > 0 && text[n])
						snprintf(t, sizeof(m->tips[0]), "Connected by cable (%s) and to %s (%s)", strcmp(ip, "-") ? ip : "no address yet",
								text + n, strcmp(wip, "-") ? wip : "no address yet");
					else if (atoi(text) == 3 && sscanf(text, "%*d %63s %n", ip, &n) == 1 && n > 0)
						snprintf(t, sizeof(m->tips[0]), "Connected by cable (%s)", strcmp(ip, "-") ? ip : text + n);
					else if (atoi(text) && sscanf(text, "%*d %63s %n", ip, &n) == 1 && n > 0 && text[n])
						snprintf(t, sizeof(m->tips[0]), "Connected to %s (%s)%s", text + n,
								strcmp(ip, "-") ? ip : "no address yet",
								atoi(text) == 2 ? "" : ", no internet access");
					else
						snprintf(t, sizeof(m->tips[0]), "Click to connect%s",
								access("/usr/bin/iwctl", X_OK) ? "" : ", right click for a TUI");
					break;
				}
				case 'V': snprintf(t, sizeof(m->tips[0]), "%s volume (right click to configure)", text); break;
				case 'M': snprintf(t, sizeof(m->tips[0]), "%s volume, muted (right click to configure)", text); break;
				case 'B': snprintf(t, sizeof(m->tips[0]), "Battery %s", text); break;
				case 'C': snprintf(t, sizeof(m->tips[0]), "Battery %s, charging", text); break;
				case 'A': snprintf(t, sizeof(m->tips[0]), "%s (click to see)", text); break;
				case 'H': snprintf(t, sizeof(m->tips[0]), "The computer is too hot"); break;
				case 'K': {
					const char *addr = strchr(text, ' ');
					snprintf(t, sizeof(m->tips[0]), "SSH at %s%s, %s at boot (middle click to stop, right click to toggle)",
							addr ? addr + 1 : "localhost", atoi(text) & 1 ? "" : " (offline)",
							atoi(text) & 2 ? "on" : "off");
					break;
				}
				case 'F': snprintf(t, sizeof(m->tips[0]), "Fan: %s (click to change)", text); break;
				case 'S': snprintf(t, sizeof(m->tips[0]), "Sharing ~/pub at %s", text); break;
				case 'T':
					if (atoi(text) <= 0)
						snprintf(t, sizeof(m->tips[0]), "Bluetooth is off (click for devices, right click to toggle)");
					else if (atoi(text) == 1)
						snprintf(t, sizeof(m->tips[0]), "Bluetooth is on (click for devices, right click to toggle)");
					else
						snprintf(t, sizeof(m->tips[0]), "Bluetooth: %d connected (click for devices)", atoi(text) - 1);
					break;
				default: t[0] = '\0';
				}
				if (t[0]) {
					m->tipx[m->ntips][0] = x;
					m->tipx[m->ntips][1] = x + iconw(m, kind);
					m->ntips++;
				}
			}
			x += iconw(m, kind);
			if (draw && (kind == 'V' || kind == 'M'))
				m->volx1 = x;
			if (draw && kind == 'F')
				m->fanx1 = x;
			if (draw && kind == 'T')
				m->btx1 = x;
			if (draw && kind == 'K')
				m->sshx1 = x;
			if (draw && kind == 'A')
				m->guardx1 = x;
			if (draw && kind == 'W')
				m->wifix1 = x;
			if (pad && kind == 'T') {
				x += gap;
				if (draw) {
					m->padx0 = x;
					drawicon(m, x, 'J', 0);
					m->padx1 = x + iconw(m, 'J');
					padtip(m, x);
				}
				x += iconw(m, 'J');
				pad = 0;
			}
			if (strchr("VMBCWFTKA", kind))
				text = "";
			else if (*text)
				x += space;
		}
		if (!kind && !next) {
			if (draw) {
				int helpon = firsthelp();
				m->quietx0 = x;
				drawicon(m, x, infoicon ? 'Q' : 'I', helpshown);
				m->quietx1 = x + iconw(m, infoicon ? 'Q' : 'I');
				if (m->ntips < (int)LENGTH(m->tips)) {
					snprintf(m->tips[m->ntips], sizeof(m->tips[0]), "%s the hotkeys (right click to %s first time help in applications)",
							helpshown ? "Hide" : "Show", helpon ? "hide" : "show");
					m->tipx[m->ntips][0] = x;
					m->tipx[m->ntips][1] = m->quietx1;
					m->ntips++;
				}
			}
			x += iconw(m, infoicon ? 'Q' : 'I') + gap;
		}
		if (draw && !kind && !next)
			m->clockx0 = x;
		if (*text)
			x = draw ? drwl_text(m->drw, x, 0, drwl_font_getwidth(m->drw, text), m->b.height, 0, text, 0)
				: x + (int)drwl_font_getwidth(m->drw, text);
		if (draw && !kind && !next) {
			m->clockx1 = x;
			if (m->clockx1 > m->clockx0 && m->ntips < (int)LENGTH(m->tips)) {
				time_t now = time(NULL);
				struct tm tm;
				char week[4];
				localtime_r(&now, &tm);
				strftime(week, sizeof(week), "%V", &tm);
				snprintf(m->tips[m->ntips], sizeof(m->tips[0]),
						"Week %d (left click to change format, right click to change the time zone)", atoi(week));
				m->tipx[m->ntips][0] = m->clockx0;
				m->tipx[m->ntips][1] = m->clockx1;
				m->ntips++;
			}
		}
		if (next)
			next[-1] = '\t';
	}
	if (!launched)
		x = draw ? drawlaunchers(m, x) : x + launchw(m);
	return x;
}

static int
stextw(Monitor *m, char *s)
{
	return trayw(m) + statusitems(m, 0, s, 0);
}

static int
drawstext(Monitor *m, int x, char *s)
{
	m->ntips = 0;
	if (stickgone) {
		snprintf(m->tips[0], sizeof(m->tips[0]), "The boot drive was removed: click to power off, right click to restart");
		m->tipx[0][0] = 0;
		m->tipx[0][1] = MENUW(m);
		m->ntips = 1;
	} else if (MENUW(m)) {
		snprintf(m->tips[0], sizeof(m->tips[0]), "Left click for menu, right click for monitor resolutions");
		m->tipx[0][0] = 0;
		m->tipx[0][1] = MENUW(m);
		m->ntips = 1;
	}
	x = drawtray(m, x);
	return statusitems(m, x, s, 1);
}

typedef struct {
	struct wlr_buffer base;
	uint32_t format;
	size_t stride;
	pixman_image_t *image;
	void *data;
} WallBuffer;

static void
wallbufdestroy(struct wlr_buffer *wlr_buffer)
{
	WallBuffer *b = wl_container_of(wlr_buffer, b, base);
	pixman_image_unref(b->image);
	free(b->data);
	free(b);
}

static bool
wallbufbegin(struct wlr_buffer *wlr_buffer, uint32_t flags, void **data, uint32_t *format, size_t *stride)
{
	WallBuffer *b = wl_container_of(wlr_buffer, b, base);
	if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE)
		return false;
	*data = b->data;
	*format = b->format;
	*stride = b->stride;
	return true;
}

static void
wallbufend(struct wlr_buffer *wlr_buffer)
{
}

static const struct wlr_buffer_impl wallbuf_impl = {
	.destroy = wallbufdestroy,
	.begin_data_ptr_access = wallbufbegin,
	.end_data_ptr_access = wallbufend,
};

static WallBuffer *
wallbuffer(int w, int h, int rgb565)
{
	WallBuffer *b = ecalloc(1, sizeof(*b));
	b->stride = rgb565 ? ((size_t)w * 2 + 3) & ~(size_t)3 : (size_t)w * 4;
	b->data = ecalloc(h, b->stride);
	b->format = rgb565 ? DRM_FORMAT_RGB565 : DRM_FORMAT_XRGB8888;
	b->image = pixman_image_create_bits_no_clear(rgb565 ? PIXMAN_r5g6b5 : PIXMAN_x8r8g8b8, w, h, b->data, b->stride);
	wlr_buffer_init(&b->base, &wallbuf_impl, w, h);
	return b;
}

static void
wallplace(WallBuffer *b, Monitor *m, double x, double y, double w, double h)
{
	double s = m->wlr_output->scale;
	struct wlr_scene_buffer *sb = wlr_scene_buffer_create(wall_tree, &b->base);
	wlr_buffer_drop(&b->base);
	if (!sb)
		return;
	if (w > 0)
		wlr_scene_buffer_set_filter_mode(sb, WLR_SCALE_FILTER_NEAREST);
	else {
		w = b->base.width;
		h = b->base.height;
	}
	wlr_scene_buffer_set_dest_size(sb, (int)(w / s + 0.5), (int)(h / s + 0.5));
	wlr_scene_node_set_position(&sb->node, m->m.x + (int)(x / s), m->m.y + (int)(y / s));
}


static uint32_t
doodlepremul(uint32_t rgb, uint32_t a)
{
	return a << 24 | ((rgb >> 16 & 0xff) * a / 255) << 16 | ((rgb >> 8 & 0xff) * a / 255) << 8 | (rgb & 0xff) * a / 255;
}

static uint32_t
doodlerand(void)
{
	doodle.seed ^= doodle.seed << 13;
	doodle.seed ^= doodle.seed >> 17;
	doodle.seed ^= doodle.seed << 5;
	return doodle.seed;
}

static float
doodlefrand(void)
{
	return (float)(doodlerand() & 0xffff) / 65535.0f;
}

static void
doodlehue(float h, float *c)
{
	int sector = (int)h % 6;
	float f = h - floorf(h);
	c[0] = sector == 0 || sector == 5 ? 1 : sector == 1 ? 1 - f : sector == 4 ? f : 0;
	c[1] = sector == 1 || sector == 2 ? 1 : sector == 0 ? f : sector == 3 ? 1 - f : 0;
	c[2] = sector == 3 || sector == 4 ? 1 : sector == 2 ? f : sector == 5 ? 1 - f : 0;
}

static bool
doodlenoinput(struct wlr_scene_buffer *buffer, double *sx, double *sy)
{
	return false;
}

enum { ShapeNone, ShapePentagram, ShapeHeart, ShapeCircle, ShapeSquare, ShapeSpiral };

static int
doodleresample(const float *x, const float *y, int n, float len, float *rx, float *ry, int N)
{
	float step = len / N, acc = 0;
	int k = 1;
	rx[0] = x[0];
	ry[0] = y[0];
	for (int i = 1; i < n && k < N; i++) {
		float px = x[i - 1], py = y[i - 1], d = hypotf(x[i] - px, y[i] - py);
		while (d > 0 && acc + d >= step && k < N) {
			float t = (step - acc) / d;
			px += (x[i] - px) * t;
			py += (y[i] - py) * t;
			rx[k] = px;
			ry[k] = py;
			k++;
			d = hypotf(x[i] - px, y[i] - py);
			acc = 0;
		}
		acc += d;
	}
	return k;
}

static float
doodlesegdist(float px, float py, float ax, float ay, float bx, float by)
{
	float vx = bx - ax, vy = by - ay, l = vx * vx + vy * vy;
	float t = l > 0 ? MAX(0, MIN(1, ((px - ax) * vx + (py - ay) * vy) / l)) : 0;
	return hypotf(px - ax - t * vx, py - ay - t * vy);
}

static int
doodlesquare(const float *x, const float *y, int n, float size)
{
	enum { N = 80 };
	const double pi = 3.14159265358979;
	float rx[N + 1], ry[N + 1], len = 0, best = 1e9f, side[4], smin = 1e9f, smax = 0, mean = 0;
	double t[N], total = 0;
	int m = n, k, c[4], nc = 0, s0 = -1, run = -1, near = 0;
	for (int i = n * 3 / 4; i < n; i++) {
		float d = hypotf(x[i] - x[0], y[i] - y[0]);
		if (d < best) {
			best = d;
			m = i + 1;
		}
	}
	if (best > 0.15f * size)
		m = n;
	for (int i = 1; i < m; i++)
		len += hypotf(x[i] - x[i - 1], y[i] - y[i - 1]);
	if ((k = doodleresample(x, y, m, len, rx, ry, N)) < N / 2)
		return 0;
	for (int i = 0; i < k; i++) {
		int a = (i + k - 1) % k, b = (i + 1) % k, a3 = (i + k - 3) % k, b3 = (i + 3) % k;
		total += remainder(atan2(ry[b] - ry[i], rx[b] - rx[i]) - atan2(ry[i] - ry[a], rx[i] - rx[a]), 2 * pi);
		t[i] = remainder(atan2(ry[b3] - ry[i], rx[b3] - rx[i]) - atan2(ry[i] - ry[a3], rx[i] - rx[a3]), 2 * pi);
	}
	if (fabs(total) < 1.6 * pi || fabs(total) > 2.4 * pi)
		return 0;
	for (int i = 0; i < k; i++)
		t[i] *= total > 0 ? 1 : -1;
	for (int i = 0; i < k && s0 < 0; i++)
		if (t[i] <= 0.7)
			s0 = i;
	if (s0 < 0)
		return 0;
	for (int j = 1; j <= k; j++) {
		int i = (s0 + j) % k;
		if (t[i] > 0.7) {
			if (run < 0 || t[i] > t[run])
				run = i;
		} else if (run >= 0) {
			if (nc == 4)
				return 0;
			c[nc++] = run;
			run = -1;
		}
	}
	if (nc != 4)
		return 0;
	for (int j = 0; j < 4; j++) {
		int a = c[(j + 3) % 4], b = c[j], d = c[(j + 1) % 4];
		float ax = rx[a] - rx[b], ay = ry[a] - ry[b], dx = rx[d] - rx[b], dy = ry[d] - ry[b];
		side[j] = hypotf(dx, dy);
		if (fabsf(ax * dx + ay * dy) > 0.4f * hypotf(ax, ay) * side[j])
			return 0;
		smin = MIN(smin, side[j]);
		smax = MAX(smax, side[j]);
		mean += side[j] / 4;
	}
	if (smax > 1.5f * smin)
		return 0;
	for (int i = 0; i < k; i++) {
		float d = 1e9f;
		for (int j = 0; j < 4; j++)
			d = MIN(d, doodlesegdist(rx[i], ry[i], rx[c[j]], ry[c[j]], rx[c[(j + 1) % 4]], ry[c[(j + 1) % 4]]));
		near += d < 0.1f * mean;
	}
	return near >= k * 9 / 10;
}

static int
doodlespiral(const float *x, const float *y, int n, float len, float cx, float cy)
{
	enum { N = 96 };
	const double pi = 3.14159265358979;
	float rx[N + 1], ry[N + 1], r[N + 1], head = 0, tail = 0;
	double total = 0, back = 0, dir[N / 2], mi = 0, mr = 0, sxy = 0, sxx = 0, syy = 0;
	int k = doodleresample(x, y, n, len, rx, ry, N), nd = 0, sharp = 0, q;
	if (k < N / 2)
		return 0;
	for (int i = 0; i + 2 < k; i += 2)
		dir[nd++] = atan2(ry[i + 2] - ry[i], rx[i + 2] - rx[i]);
	for (int i = 1; i < nd; i++) {
		double t = remainder(dir[i] - dir[i - 1], 2 * pi);
		total += t;
		sharp += fabs(t) > 2.0;
	}
	for (int i = 1; i < nd; i++) {
		double t = remainder(dir[i] - dir[i - 1], 2 * pi);
		if (t * total < 0)
			back += fabs(t);
	}
	if (fabs(total) < 3.5 * pi || back > 0.12 * fabs(total) || sharp > 1)
		return 0;
	for (int i = 0; i < k; i++) {
		r[i] = hypotf(rx[i] - cx, ry[i] - cy);
		mi += (double)i / k;
		mr += r[i] / k;
	}
	for (int i = 0; i < k; i++) {
		sxy += (i - mi) * (r[i] - mr);
		sxx += (i - mi) * (i - mi);
		syy += (r[i] - mr) * (r[i] - mr);
	}
	q = k / 5;
	for (int i = 0; i < q; i++) {
		head += r[i];
		tail += r[k - 1 - i];
	}
	if (syy <= 0 || fabs(sxy) < 0.8 * sqrt(sxx * syy) || (sxy < 0 ? tail > 0.55f * head : head > 0.55f * tail))
		return 0;
	return total > 0 ? 1 : -1;
}

static int
doodleclassify(void)
{
	enum { N = 80 };
	const double pi = 3.14159265358979;
	int n = MIN(doodle.nstroke, FIREPOINTS);
	float x[FIREPOINTS], y[FIREPOINTS], rx[N + 1], ry[N + 1];
	float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f, len = 0, w, h;
	double total = 0, turn[N + 1];
	int corners = 0, prevcorner = 0, k, dips = 0, dipok = 0, tipok = 0;
	if (n < 16)
		return ShapeNone;
	for (int i = 0; i < n; i++) {
		x[i] = doodle.stroke[i].x;
		y[i] = doodle.stroke[i].y;
		minx = MIN(minx, x[i]);
		maxx = MAX(maxx, x[i]);
		miny = MIN(miny, y[i]);
		maxy = MAX(maxy, y[i]);
		if (i)
			len += hypotf(x[i] - x[i - 1], y[i] - y[i - 1]);
	}
	w = maxx - minx;
	h = maxy - miny;
	doodle.fx = minx + w / 2;
	doodle.fy = miny + h / 2;
	doodle.fsize = MAX(w, h);
	if (w < 60 || h < 60 || len < 250)
		return ShapeNone;
	if (hypotf(x[n - 1] - x[0], y[n - 1] - y[0]) > 0.3f * MAX(w, h)) {
		int e = hypotf(x[0] - doodle.fx, y[0] - doodle.fy) < hypotf(x[n - 1] - doodle.fx, y[n - 1] - doodle.fy) ? 0 : n - 1;
		if (!(doodle.fdir = doodlespiral(x, y, n, len, doodle.fx, doodle.fy)))
			return ShapeNone;
		if (!e)
			doodle.fdir = -doodle.fdir;
		doodle.fx = x[e];
		doodle.fy = y[e];
		return ShapeSpiral;
	}
	k = doodleresample(x, y, n, len, rx, ry, N);
	if (k < N / 2)
		return ShapeNone;
	for (int i = 0; i < k; i++) {
		int a = (i + k - 1) % k, b = i, c = (i + 1) % k;
		double d1 = atan2(ry[b] - ry[a], rx[b] - rx[a]), d2 = atan2(ry[c] - ry[b], rx[c] - rx[b]);
		total += remainder(d2 - d1, 2 * pi);
	}
	for (int i = 0; i < k; i++) {
		int a = (i + k - 3) % k, b = i, c = (i + 3) % k;
		double d1 = atan2(ry[b] - ry[a], rx[b] - rx[a]), d2 = atan2(ry[c] - ry[b], rx[c] - rx[b]);
		int corner;
		turn[i] = remainder(d2 - d1, 2 * pi);
		corner = fabs(turn[i]) > 1.75;
		if (corner && !prevcorner)
			corners++;
		prevcorner = corner;
	}
	if (fabs(total) > 3.0 * pi && fabs(total) < 5.0 * pi && corners >= 4 && corners <= 7)
		return ShapePentagram;
	if (doodlesquare(x, y, n, MAX(w, h)))
		return ShapeSquare;
	if (fabs(total) < 1.4 * pi || fabs(total) > 2.7 * pi || w > 1.8f * h || h > 1.8f * w)
		return ShapeNone;
	for (int i = 0; i < k; i++) {
		double t = turn[i] * (total > 0 ? 1 : -1);
		int center = fabsf(rx[i] - (minx + w / 2)) < 0.25f * w;
		if (t < -0.8 && center && ry[i] < miny + 0.5f * h)
			dipok = 1;
		else if (t < -1.3 && i > 3 && i < k - 4)
			dips++;
		tipok |= t > 1.0 && center && ry[i] > miny + 0.7f * h;
	}
	if (!dips && dipok && tipok)
		return ShapeHeart;
	if (!dips && !dipok && !corners) {
		float cx = minx + w / 2, cy = miny + h / 2, mean = 0;
		for (int i = 0; i < k; i++)
			mean += hypotf(rx[i] - cx, ry[i] - cy);
		mean /= (float)k;
		for (int i = 0; i < k; i++)
			if (fabsf(hypotf(rx[i] - cx, ry[i] - cy) - mean) > 0.22f * mean)
				return ShapeNone;
		return ShapeCircle;
	}
	return ShapeNone;
}

enum { GlitchFrames = 48, GlitchMs = 38, GlitchMaxMs = 6660 };

static struct {
	struct wlr_scene_tree *tree;
	struct wl_event_source *timer;
	int frame;
	uint32_t seed;
	Monitor *m;
	long long started, restarted;
} glitch;

static uint32_t
glitchrand(void)
{
	glitch.seed = glitch.seed * 1664525u + 1013904223u;
	return glitch.seed >> 8;
}

static double
glitchpower(int f)
{
	double t = (double)f / GlitchFrames;
	double p = t < 0.12 ? t / 0.12 : t < 0.5 ? 1.0 : 1.0 - (t - 0.5) / 0.5;
	if (t > 0.6 && f % 7 == 2)
		p = 0.95;
	return p;
}

static void
glitchrect(int x, int y, int w, int h, float r, float g, float b, float a)
{
	float color[4] = { r * a, g * a, b * a, a };
	struct wlr_scene_rect *rect;
	if (w < 1 || h < 1 || !(rect = wlr_scene_rect_create(glitch.tree, w, h, color)))
		return;
	wlr_scene_node_set_position(&rect->node, x, y);
}

static void
glitchdraw(void)
{
	struct wlr_scene_node *n;
	struct wlr_box mb;
	double p;
	int shx, shy;
	if (glitch.tree)
		wlr_scene_node_destroy(&glitch.tree->node);
	glitch.tree = NULL;
	if (glitch.frame >= GlitchFrames || !glitch.m) {
		if (wallflat) {
			wallflat = 0;
			wallupdate();
		}
		return;
	}
	if (!(glitch.tree = wlr_scene_tree_create(wall_tree->node.parent)))
		return;
	wlr_scene_node_place_above(&glitch.tree->node, &wall_tree->node);
	p = glitchpower(glitch.frame);
	mb = glitch.m->m;
	shx = (int)(((int)(glitchrand() % 41) - 20) * p);
	shy = (int)(((int)(glitchrand() % 25) - 12) * p);
	wl_list_for_each(n, &wall_tree->children, link) {
		struct wlr_scene_buffer *sb;
		int bw, bh, dw, dh, strip;
		double phase = glitch.frame * 0.55, freq = 0.018 + 0.01 * sin(glitch.frame * 0.3);
		if (n->type != WLR_SCENE_NODE_BUFFER || !n->enabled)
			continue;
		sb = wlr_scene_buffer_from_node(n);
		if (!sb->buffer)
			continue;
		bw = sb->buffer->width;
		bh = sb->buffer->height;
		dw = sb->dst_width ? sb->dst_width : bw;
		dh = sb->dst_height ? sb->dst_height : bh;
		for (int g = 1; g <= 2 && p > 0.25; g++) {
			struct wlr_scene_buffer *gh = wlr_scene_buffer_create(glitch.tree, sb->buffer);
			int off = (int)((g == 1 ? 1 : -1) * (10 + glitchrand() % 22) * p);
			if (!gh)
				continue;
			wlr_scene_buffer_set_dest_size(gh, dw, dh);
			wlr_scene_buffer_set_opacity(gh, (float)(0.35 * p));
			wlr_scene_node_set_position(&gh->node, n->x + off + shx, n->y + shy);
		}
		strip = MAX(3, dh / (60 + (int)(p * 120)));
		for (int y = 0; y < dh && p > 0.02; y += strip) {
			struct wlr_scene_buffer *s2;
			int sh = MIN(strip, dh - y);
			double wave = sin(y * freq + phase) * 38 * p + sin(y * freq * 3.7 - phase * 1.7) * 12 * p;
			double stretch = 1 + 0.6 * p * sin(y * 0.011 + phase * 0.8);
			double sy = y + sin(y * 0.02 - phase) * 18 * p;
			int dx = (int)wave;
			if (glitchrand() % 100 < (unsigned)(6 * p))
				dx += (int)(((int)(glitchrand() % 401) - 200) * p);
			sy = MAX(0, MIN(dh - sh * stretch, sy));
			if (!(s2 = wlr_scene_buffer_create(glitch.tree, sb->buffer)))
				continue;
			wlr_scene_buffer_set_source_box(s2, &(struct wlr_fbox){ 0, sy * bh / dh, bw, sh * stretch * bh / dh });
			wlr_scene_buffer_set_dest_size(s2, dw, sh);
			wlr_scene_node_set_position(&s2->node, n->x + dx + shx, n->y + y + shy);
		}
	}
	glitchrect(mb.x, mb.y, mb.width, mb.height, 0.6f, 0.0f, 0.05f, (float)(0.32 * p + (glitch.frame % 5 == 0 ? 0.15 * p : 0)));
	for (int i = 0; i < (int)(p * 14); i++) {
		int bw2 = 20 + (int)(glitchrand() % 220), bh2 = 4 + (int)(glitchrand() % 40);
		int bx = mb.x + (int)(glitchrand() % (unsigned)MAX(1, mb.width - bw2)), by = mb.y + (int)(glitchrand() % (unsigned)MAX(1, mb.height - bh2));
		switch (glitchrand() % 4) {
		case 0: glitchrect(bx, by, bw2, bh2, 0.0f, 0.0f, 0.0f, (float)(0.85 * p)); break;
		case 1: glitchrect(bx, by, bw2, bh2, 0.0f, 1.0f, 0.95f, (float)(0.6 * p)); break;
		case 2: glitchrect(bx, by, bw2, bh2, 1.0f, 0.0f, 0.8f, (float)(0.6 * p)); break;
		default: glitchrect(bx, by, bw2, bh2, 1.0f, 1.0f, 1.0f, (float)(0.5 * p)); break;
		}
	}
	for (int i = 0; i < 2 + (int)(p * 8); i++) {
		int y = mb.y + (int)(glitchrand() % (unsigned)MAX(1, mb.height)), h = 1 + (int)(glitchrand() % 6);
		if (glitchrand() % 2)
			glitchrect(mb.x, y, mb.width, h, 0.0f, 0.95f, 0.9f, (float)(0.5 * p));
		else
			glitchrect(mb.x, y, mb.width, h, 0.95f, 0.0f, 0.75f, (float)(0.5 * p));
	}
	if (p > 0.6 && glitch.frame % 9 == 4)
		glitchrect(mb.x, mb.y, mb.width, mb.height, 1.0f, 1.0f, 1.0f, 0.55f);
	else if (p > 0.6 && glitch.frame % 11 == 7)
		glitchrect(mb.x, mb.y, mb.width, mb.height, 0.0f, 0.0f, 0.0f, 0.7f);
	for (int y = mb.y + (int)(glitch.frame % 4); y < mb.y + mb.height; y += 4)
		glitchrect(mb.x, y, mb.width, 1, 0.0f, 0.0f, 0.0f, (float)(0.3 * p));
}

#ifndef LEDDIR
#define LEDDIR "/sys/class/leds/red:charging/"
#endif

static void
glitchled(int red)
{
	static int last;
	char trigger[1024];
	FILE *f;
	size_t n;
	int fd;
	if (red == last || !(f = fopen(LEDDIR "trigger", "r")))
		return;
	n = fread(trigger, 1, sizeof(trigger) - 1, f);
	fclose(f);
	trigger[n] = '\0';
	if (strstr(trigger, "[none]") && (fd = open(LEDDIR "brightness", O_WRONLY | O_CLOEXEC)) >= 0) {
		if (write(fd, red ? "255" : "0", red ? 3 : 1) < 0)
			red = last;
		close(fd);
	}
	last = red;
}

static int
glitchtick(void *data)
{
	long long now = nowms();
	glitch.frame = MAX(glitch.frame + 1, (int)((now - glitch.restarted) / GlitchMs));
	if (now - glitch.started >= GlitchMaxMs)
		glitch.frame = GlitchFrames;
	glitchdraw();
	glitchled(glitch.frame < GlitchFrames && glitch.frame % 6 < 3);
	if (glitch.frame < GlitchFrames)
		wl_event_source_timer_update(glitch.timer, GlitchMs);
	return 0;
}

static void
glitchstart(Monitor *m)
{
	long long now = nowms();
	if (!m || !wall_tree)
		return;
	if (!glitch.tree || glitch.frame >= GlitchFrames)
		glitch.started = now;
	else if (now - glitch.started >= GlitchMaxMs)
		return;
	if (!wallflat) {
		wallflat = 1;
		wallupdate();
	}
	glitch.restarted = now;
	glitch.m = m;
	glitch.frame = 0;
	glitch.seed = (uint32_t)now | 1;
	if (!glitch.timer)
		glitch.timer = wl_event_loop_add_timer(event_loop, glitchtick, NULL);
	glitchdraw();
	if (glitch.timer)
		wl_event_source_timer_update(glitch.timer, GlitchMs);
}

enum { HeartFrames = 42 };

static struct {
	struct wlr_scene_tree *tree;
	struct wl_event_source *timer;
	int frame;
	Monitor *m;
} heartfx;

static void
heartdraw(void)
{
	enum { Rows = 48 };
	double t, scale, alpha;
	int size, cx, cy, cell;
	if (heartfx.tree)
		wlr_scene_node_destroy(&heartfx.tree->node);
	heartfx.tree = NULL;
	if (heartfx.frame >= HeartFrames || !heartfx.m || !wall_tree)
		return;
	if (!(heartfx.tree = wlr_scene_tree_create(wall_tree->node.parent)))
		return;
	wlr_scene_node_place_above(&heartfx.tree->node, &wall_tree->node);
	t = (double)heartfx.frame / HeartFrames;
	scale = 0.7 + 0.35 * sin(MIN(1.0, t * 1.6) * 1.5707963);
	alpha = t < 0.25 ? t / 0.25 : 1.0 - (t - 0.25) / 0.75;
	alpha *= 0.85;
	size = (int)(MIN(heartfx.m->m.width, heartfx.m->m.height) * 0.55 * scale);
	cell = MAX(1, size / Rows);
	cx = heartfx.m->m.x + heartfx.m->m.width / 2;
	cy = heartfx.m->m.y + heartfx.m->m.height / 2;
	for (int r = 0; r < Rows; r++) {
		double y = 1.25 - 2.5 * (r + 0.5) / Rows;
		int start = -1;
		for (int c = 0; c <= Rows; c++) {
			double x = -1.3 + 2.6 * (c + 0.5) / Rows, a = x * x + y * y - 1;
			int in = c < Rows && a * a * a - x * x * y * y * y <= 0;
			if (in && start < 0)
				start = c;
			if (!in && start >= 0) {
				float glow = (float)(0.15 * (1 - (double)r / Rows));
				float color[4] = { (0.92f + glow * 0.5f) * (float)alpha, (0.18f + glow) * (float)alpha, (0.33f + glow) * (float)alpha, (float)alpha };
				struct wlr_scene_rect *rect = wlr_scene_rect_create(heartfx.tree, (c - start) * cell, cell, color);
				if (rect)
					wlr_scene_node_set_position(&rect->node, cx - Rows * cell / 2 + start * cell, cy - Rows * cell / 2 + r * cell);
				start = -1;
			}
		}
	}
}

static int
hearttick(void *data)
{
	heartfx.frame++;
	heartdraw();
	if (heartfx.frame < HeartFrames)
		wl_event_source_timer_update(heartfx.timer, GlitchMs);
	return 0;
}

static void
heartstart(Monitor *m)
{
	if (!m || !wall_tree)
		return;
	heartfx.m = m;
	heartfx.frame = 0;
	if (!heartfx.timer)
		heartfx.timer = wl_event_loop_add_timer(event_loop, hearttick, NULL);
	heartdraw();
	if (heartfx.timer)
		wl_event_source_timer_update(heartfx.timer, GlitchMs);
}

enum { PixelFrames = 54, HypnoFrames = 64, HypnoArms = 4, HypnoDots = 13 };

static struct {
	struct wlr_scene_tree *tree;
	struct wl_event_source *timer;
	int frame, cell;
	float x, y;
	long long started;
	Monitor *m;
} pixelfx;

static struct {
	struct wlr_scene_tree *tree;
	struct wl_event_source *timer;
	int frame, dir;
	float x, y;
	long long started;
	Monitor *m;
} hypnofx;

static struct wlr_scene_tree *
fxtree(struct wlr_scene_tree *tree, int on)
{
	if (tree)
		wlr_scene_node_destroy(&tree->node);
	if (!on || !wall_tree || locked || !(tree = wlr_scene_tree_create(wall_tree->node.parent)))
		return NULL;
	wlr_scene_node_place_above(&tree->node, &wall_tree->node);
	return tree;
}

static void
fxrect(struct wlr_scene_tree *tree, int x, int y, int w, int h, const float *c, float a)
{
	float color[4] = { c[0] * a, c[1] * a, c[2] * a, a };
	struct wlr_scene_rect *rect;
	if (w > 0 && h > 0 && (rect = wlr_scene_rect_create(tree, w, h, color)))
		wlr_scene_node_set_position(&rect->node, x, y);
}

static void
pixeldraw(void)
{
	static const float pal[][3] = { { 0.33f, 1, 1 }, { 1, 0.33f, 1 }, { 1, 1, 0.33f }, { 0.33f, 1, 0.33f }, { 1, 0.33f, 0.33f }, { 0.33f, 0.33f, 1 } };
	struct wlr_box mb;
	double t, front;
	int c, i0, i1, j0, j1, far;
	if (!(pixelfx.tree = fxtree(pixelfx.tree, pixelfx.frame < PixelFrames && pixelfx.m)))
		return;
	mb = pixelfx.m->m;
	c = pixelfx.cell;
	t = (double)pixelfx.frame / PixelFrames;
	i0 = (int)floorf((mb.x - pixelfx.x) / c - 0.5f);
	i1 = (int)ceilf((mb.x + mb.width - pixelfx.x) / c + 0.5f);
	j0 = (int)floorf((mb.y - pixelfx.y) / c - 0.5f);
	j1 = (int)ceilf((mb.y + mb.height - pixelfx.y) / c + 0.5f);
	far = MAX(MAX(-i0, i1), MAX(-j0, j1));
	front = t * (far + 3);
	for (int j = j0; j <= j1; j++)
		for (int i = i0; i <= i1; i++) {
			int d = MAX(abs(i), abs(j)), x, y, w, h;
			double a = 1 - (front - d) / 3;
			uint32_t hash = (uint32_t)(i * 73856093) ^ (uint32_t)(j * 19349663) ^ (uint32_t)(pixelfx.frame / 3 * 83492791);
			if (d > front || a <= 0 || (a < 0.6 && hash % 3 == 0))
				continue;
			x = MAX(mb.x, (int)(pixelfx.x + (i - 0.5f) * c) + 1);
			y = MAX(mb.y, (int)(pixelfx.y + (j - 0.5f) * c) + 1);
			w = MIN(mb.x + mb.width, (int)(pixelfx.x + (i + 0.5f) * c) - 1) - x;
			h = MIN(mb.y + mb.height, (int)(pixelfx.y + (j + 0.5f) * c) - 1) - y;
			fxrect(pixelfx.tree, x, y, w, h, pal[d % 6], (float)((0.55 + 0.05 * (hash % 4)) * a * (1 - 0.5 * t)));
		}
}

static int
pixeltick(void *data)
{
	pixelfx.frame = MAX(pixelfx.frame + 1, (int)((nowms() - pixelfx.started) / GlitchMs));
	if (locked)
		pixelfx.frame = PixelFrames;
	pixeldraw();
	if (pixelfx.frame < PixelFrames)
		wl_event_source_timer_update(pixelfx.timer, GlitchMs);
	return 0;
}

static void
pixelstart(Monitor *m, float x, float y, float size)
{
	if (!m || !wall_tree || locked)
		return;
	pixelfx.m = m;
	pixelfx.x = x;
	pixelfx.y = y;
	pixelfx.cell = MAX(24, MIN(64, (int)(size / 4)));
	pixelfx.frame = 0;
	pixelfx.started = nowms();
	if (!pixelfx.timer)
		pixelfx.timer = wl_event_loop_add_timer(event_loop, pixeltick, NULL);
	pixeldraw();
	if (pixelfx.timer)
		wl_event_source_timer_update(pixelfx.timer, GlitchMs);
}

static void
hypnodraw(void)
{
	const double pi = 3.14159265358979;
	struct wlr_box mb;
	double t, fade, reach;
	if (!(hypnofx.tree = fxtree(hypnofx.tree, hypnofx.frame < HypnoFrames && hypnofx.m)))
		return;
	mb = hypnofx.m->m;
	t = (double)hypnofx.frame / HypnoFrames;
	fade = t < 0.15 ? t / 0.15 : t > 0.6 ? (1 - t) / 0.4 : 1;
	reach = 0.55 * hypot(MAX(hypnofx.x - mb.x, mb.x + mb.width - hypnofx.x), MAX(hypnofx.y - mb.y, mb.y + mb.height - hypnofx.y));
	for (int a = 0; a < HypnoArms; a++)
		for (int k = 0; k < HypnoDots; k++) {
			double u = fmod(t * 1.6 + (k + a * 0.25) / HypnoDots, 1.0), r = reach * pow(1 - u, 1.4);
			double th = hypnofx.dir * (u * 3.5 * pi + t * 2 * pi) + a * 2 * pi / HypnoArms;
			int s = 3 + (int)(22 * (1 - u)), x = (int)(hypnofx.x + r * cos(th)) - s / 2, y = (int)(hypnofx.y + r * sin(th)) - s / 2;
			float c[3];
			if (x + s <= mb.x || y + s <= mb.y || x >= mb.x + mb.width || y >= mb.y + mb.height)
				continue;
			doodlehue((float)fmod(6.0 * a / HypnoArms + 4.0 * u + 3.0 * t, 6.0), c);
			fxrect(hypnofx.tree, x, y, s, s, c, (float)(0.85 * fade * MIN(1.0, (1 - u) * 4) * MIN(1.0, u * 8)));
		}
}

static int
hypnotick(void *data)
{
	hypnofx.frame = MAX(hypnofx.frame + 1, (int)((nowms() - hypnofx.started) / GlitchMs));
	if (locked)
		hypnofx.frame = HypnoFrames;
	hypnodraw();
	if (hypnofx.frame < HypnoFrames)
		wl_event_source_timer_update(hypnofx.timer, GlitchMs);
	return 0;
}

static void
hypnostart(Monitor *m, float x, float y, int dir)
{
	if (!m || !wall_tree || locked)
		return;
	hypnofx.m = m;
	hypnofx.x = x;
	hypnofx.y = y;
	hypnofx.dir = dir < 0 ? -1 : 1;
	hypnofx.frame = 0;
	hypnofx.started = nowms();
	if (!hypnofx.timer)
		hypnofx.timer = wl_event_loop_add_timer(event_loop, hypnotick, NULL);
	hypnodraw();
	if (hypnofx.timer)
		wl_event_source_timer_update(hypnofx.timer, GlitchMs);
}

static void
fxmongone(Monitor *m)
{
	if (doodle.m == m)
		doodle.m = NULL;
	if (glitch.m == m)
		glitch.m = NULL;
	if (heartfx.m == m)
		heartfx.m = NULL;
	if (pixelfx.m == m)
		pixelfx.m = NULL;
	if (hypnofx.m == m)
		hypnofx.m = NULL;
}

static void
doodlestop(void)
{
	if (doodle.timer)
		wl_event_source_timer_update(doodle.timer, 0);
	if (doodle.node) {
		wlr_scene_node_destroy(&doodle.node->node);
		doodle.node = NULL;
	}
	doodle.nparts = doodle.npoints = doodle.firstpoint = 0;
}

static void
doodlepoint(float x, float y)
{
	int i;
	if (doodle.npoints == FIREPOINTS) {
		doodle.firstpoint = (doodle.firstpoint + 1) % FIREPOINTS;
		doodle.npoints--;
	}
	i = (doodle.firstpoint + doodle.npoints++) % FIREPOINTS;
	doodle.strokepoints = MIN(doodle.strokepoints + 1, doodle.npoints);
	doodle.points[i].x = x;
	doodle.points[i].y = y;
	doodle.points[i].age = 0;
	if (doodle.active && doodle.nstroke < FIREPOINTS) {
		doodle.stroke[doodle.nstroke].x = x;
		doodle.stroke[doodle.nstroke++].y = y;
	}
}

static void
doodlespawn(void)
{
	int want = MIN(FIREPARTS / 3, doodle.npoints * 2 / 3 + 1);
	if (!doodle.npoints)
		return;
	if (doodle.nparts + want > FIREPARTS) {
		int drop = doodle.nparts + want - FIREPARTS;
		memmove(doodle.part, doodle.part + drop, (size_t)(doodle.nparts - drop) * sizeof(*doodle.part));
		doodle.nparts -= drop;
	}
	if (stickgone) {
		int old = doodle.nparts;
		while (want-- > 0) {
			int fresh = doodle.active && doodle.strokepoints > 0 && doodlerand() % 4 != 0;
			int n = fresh ? MIN(doodle.strokepoints, doodle.npoints) : doodle.npoints;
			int r = (int)(doodlerand() % n), i = (doodle.firstpoint + doodle.npoints - 1 - r * r / n) % FIREPOINTS;
			FirePart *p = &doodle.part[doodle.nparts++];
			float v = doodlefrand();
			if (old && doodlerand() % 3 == 0) {
				FirePart *from = &doodle.part[doodlerand() % (uint32_t)old];
				float a = doodlefrand() * 6.2831853f, sp = 2 + doodlefrand() * 5;
				p->x = p->xo = from->x;
				p->y = from->y;
				p->life = 1;
				p->fade = 0.05f + v * 0.07f;
				p->size = 3 + doodlefrand() * 3;
				p->grow = 0.4f;
				p->xi = cosf(a) * sp;
				p->yi = sinf(a) * sp - 2;
				p->r = 2.2f + doodlefrand() * 0.8f;
				p->g = 0.5f + doodlefrand() * 0.6f;
				p->b = 3.5f;
				continue;
			}
			p->x = p->xo = doodle.points[i].x;
			p->y = doodle.points[i].y;
			p->life = 1;
			p->fade = (v * 0.3f + 0.06f) * 0.33f;
			p->size = 14;
			p->grow = 2.5f * doodlefrand();
			p->xi = (doodlefrand() * 20 - 10) * 0.4f;
			p->yi = (doodlefrand() * 20 - 15) * 0.4f;
			v = doodlefrand() / 1.7f;
			p->r = 1 - v * 0.6f;
			p->g = 0.06f * (1 - v);
			p->b = 0.05f * (1 - v);
		}
		return;
	}
	while (want-- > 0) {
		int fresh = doodle.active && doodle.strokepoints > 0 && doodlerand() % 4 != 0;
		int n = fresh ? MIN(doodle.strokepoints, doodle.npoints) : doodle.npoints;
		int r = (int)(doodlerand() % n), i = (doodle.firstpoint + doodle.npoints - 1 - r * r / n) % FIREPOINTS;
		FirePart *p = &doodle.part[doodle.nparts++];
		float v = doodlefrand();
		p->x = p->xo = doodle.points[i].x;
		p->y = doodle.points[i].y;
		p->life = 1;
		p->fade = (v * 0.3f + 0.06f) * 0.33f;
		p->size = 7;
		p->grow = 2.5f * doodlefrand();
		p->xi = (doodlefrand() * 20 - 10) * 0.2f;
		p->yi = (doodlefrand() * 20 - 15) * 0.2f;
		v = doodlefrand() / 1.7f;
		if (doodle.rainbow) {
			float c[3];
			doodlehue(fmodf((float)i * 0.15f + doodlefrand() * 1.2f, 6), c);
			p->r = c[0] * (1 - v);
			p->g = c[1] * (1 - v);
			p->b = c[2] * (1 - v);
		} else if (doodle.huecycle) {
			struct timespec ts;
			float c[3];
			clock_gettime(CLOCK_MONOTONIC, &ts);
			doodlehue((float)((ts.tv_sec % 6) * 1000 + ts.tv_nsec / 1000000) / 1000.0f, c);
			p->r = (0.15f + 0.85f * c[0]) * (1 - v);
			p->g = (0.15f + 0.85f * c[1]) * (1 - v);
			p->b = (0.15f + 0.85f * c[2]) * (1 - v);
		} else {
			p->r = 1 - v;
			p->g = 0.5f - v * 0.5f;
			p->b = 0.15f - v * 0.15f;
		}
	}
}

static int
doodletick(void *data)
{
	float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f, q = doodle.pixel ? 7 : 3;
	int bw, bh, n = 0, again;
	WallBuffer *b;
	float *acc;

	again = 0;
	for (int i = 0; i < doodle.npoints; i++) {
		int k = (doodle.firstpoint + i) % FIREPOINTS;
		doodle.points[k].age++;
	}
	while (doodle.npoints && doodle.points[doodle.firstpoint].age > 45) {
		doodle.firstpoint = (doodle.firstpoint + 1) % FIREPOINTS;
		doodle.npoints--;
	}
	doodle.strokepoints = MIN(doodle.strokepoints, doodle.npoints);
	doodlespawn();
	for (int i = 0; i < doodle.nparts; i++) {
		FirePart p = doodle.part[i];
		p.x += p.xi;
		p.y += p.yi;
		p.xi += (p.x < p.xo ? 1.0f : -1.0f) * 0.12f;
		p.yi -= 0.25f;
		p.life -= p.fade;
		if (p.life > 0)
			doodle.part[n++] = p;
	}
	doodle.nparts = n;
	if (!doodle.nparts && !doodle.npoints) {
		doodlestop();
		return 0;
	}
	for (int i = 0; i < doodle.nparts; i++) {
		FirePart *p = &doodle.part[i];
		float r = p->size * (1 + p->grow * p->life);
		minx = MIN(minx, p->x - r);
		miny = MIN(miny, p->y - r);
		maxx = MAX(maxx, p->x + r);
		maxy = MAX(maxy, p->y + r);
	}
	if (!doodle.nparts) {
		again = 1;
		goto rearm;
	}
	if (doodle.pixel) {
		minx = floorf(minx / q) * q;
		miny = floorf(miny / q) * q;
	}
	bw = MAX(1, (int)((maxx - minx) / q) + 1);
	bh = MAX(1, (int)((maxy - miny) / q) + 1);
	if ((size_t)bw * bh * 3 > doodle.accsize) {
		free(doodle.acc);
		doodle.accsize = (size_t)bw * bh * 3;
		doodle.acc = ecalloc(doodle.accsize, sizeof(float));
	}
	acc = doodle.acc;
	memset(acc, 0, (size_t)bw * bh * 3 * sizeof(float));
	for (int i = 0; i < doodle.nparts; i++) {
		FirePart *p = &doodle.part[i];
		float r = p->size * (1 + p->grow * p->life) / q, cx = (p->x - minx) / q, cy = (p->y - miny) / q;
		float a = p->life * 0.35f;
		int x0 = MAX(0, (int)(cx - r)), x1 = MIN(bw - 1, (int)(cx + r)), y0 = MAX(0, (int)(cy - r)), y1 = MIN(bh - 1, (int)(cy + r));
		for (int y = y0; y <= y1; y++) {
			float dy = (y + 0.5f - cy) / r;
			for (int x = x0; x <= x1; x++) {
				float dx = (x + 0.5f - cx) / r, d = doodle.pixel ? MAX(dx * dx, dy * dy) : dx * dx + dy * dy, w;
				if (d >= 1)
					continue;
				w = (1 - d) * (1 - d) * a;
				acc[(y * bw + x) * 3] += p->r * w;
				acc[(y * bw + x) * 3 + 1] += p->g * w;
				acc[(y * bw + x) * 3 + 2] += p->b * w;
			}
		}
	}
	b = wallbuffer(bw, bh, 0);
	b->format = DRM_FORMAT_ARGB8888;
	for (int y = 0; y < bh; y++) {
		uint32_t *row = (uint32_t *)((char *)b->data + (size_t)y * b->stride);
		for (int x = 0; x < bw; x++) {
			float *c = &acc[(y * bw + x) * 3];
			float r = MIN(1, c[0]), g = MIN(1, c[1]), bl = MIN(1, c[2]), al = MAX(r, MAX(g, bl));
			row[x] = (uint32_t)(al * 255) << 24 | (uint32_t)(r * 255) << 16 | (uint32_t)(g * 255) << 8 | (uint32_t)(bl * 255);
		}
	}
	if (doodle.node)
		wlr_scene_node_destroy(&doodle.node->node);
	doodle.node = wlr_scene_buffer_create(layers[LyrBottom], &b->base);
	if (doodle.node)
		doodle.node->point_accepts_input = doodlenoinput;
	wlr_buffer_drop(&b->base);
	if (doodle.node) {
		wlr_scene_node_lower_to_bottom(&doodle.node->node);
		wlr_scene_buffer_set_dest_size(doodle.node, (int)(bw * q), (int)(bh * q));
		if (doodle.pixel)
			wlr_scene_buffer_set_filter_mode(doodle.node, WLR_SCALE_FILTER_NEAREST);
		wlr_scene_node_set_position(&doodle.node->node, (int)minx, (int)miny);
	}
	again = 1;
rearm:
	if (again)
		wl_event_source_timer_update(doodle.timer, 33);
	return 0;
}

static void
doodlefire(void)
{
	double dx = cursor->x - doodle.px, dy = cursor->y - doodle.py, len = hypot(dx, dy);
	int steps = MAX(1, (int)(len / 4));
	for (int i = 1; i <= steps; i++)
		doodlepoint((float)(doodle.px + dx * i / steps), (float)(doodle.py + dy * i / steps));
	doodle.px = cursor->x;
	doodle.py = cursor->y;
	if (!doodle.seed)
		doodle.seed = 0x9e3779b9u ^ (uint32_t)(size_t)&doodle;
	if (!doodle.timer)
		doodle.timer = wl_event_loop_add_timer(event_loop, doodletick, NULL);
	if (!doodle.nparts)
		wl_event_source_timer_update(doodle.timer, 1);
}

static void
doodlespan(uint32_t *row, int w, int x0, int x1, uint32_t c)
{
	x0 = MAX(0, x0);
	x1 = MIN(w, x1);
	for (int x = x0; x < x1; x++)
		row[x] = c;
}

static void
doodleshape(void)
{
	Monitor *m = doodle.m;
	double s = m->wlr_output->scale;
	double x0 = MAX(m->m.x, MIN(doodle.x0, cursor->x)), y0 = MAX(m->m.y, MIN(doodle.y0, cursor->y));
	double x1 = MIN(m->m.x + m->m.width, MAX(doodle.x0, cursor->x)), y1 = MIN(m->m.y + m->m.height, MAX(doodle.y0, cursor->y));
	int w = (int)((x1 - x0) * s), h = (int)((y1 - y0) * s), lw;
	uint32_t accent = colors[SchemeSel][ColBg] >> 8, line, fill;
	WallBuffer *b;

	if (w < 4 || h < 4) {
		if (doodle.node) {
			wlr_scene_node_destroy(&doodle.node->node);
			doodle.node = NULL;
		}
		return;
	}
	if (doodle.node && w == doodle.lastw && h == doodle.lasth && (int)x0 == doodle.lastx && (int)y0 == doodle.lasty)
		return;
	doodle.lastw = w;
	doodle.lasth = h;
	doodle.lastx = (int)x0;
	doodle.lasty = (int)y0;
	lw = (int)MAX(2, 3 * s);
	line = doodlepremul(accent, 0xff);
	fill = doodlepremul(accent, 0x30);
	b = wallbuffer(w, h, 0);
	b->format = DRM_FORMAT_ARGB8888;
	for (int y = 0; y < h; y++) {
		uint32_t *row = (uint32_t *)((char *)b->data + (size_t)y * b->stride);
		double yc = y + 0.5;
		if (doodle.shape == 0) {
			if (y < lw || y >= h - lw) {
				doodlespan(row, w, 0, w, line);
			} else {
				doodlespan(row, w, 0, lw, line);
				doodlespan(row, w, lw, w - lw, fill);
				doodlespan(row, w, w - lw, w, line);
			}
		} else if (doodle.shape == 1) {
			double hw = yc / h * w / 2, t = lw * hypot(w / 2.0, h) / h, l = w / 2.0 - hw, r = w / 2.0 + hw;
			if (y >= h - lw || r - l <= 2 * t) {
				doodlespan(row, w, (int)l, (int)ceil(r), line);
			} else {
				doodlespan(row, w, (int)l, (int)ceil(l + t), line);
				doodlespan(row, w, (int)ceil(l + t), (int)(r - t), fill);
				doodlespan(row, w, (int)(r - t), (int)ceil(r), line);
			}
		} else {
			double ax = w / 2.0, ay = h / 2.0, ix = ax - lw, iy = ay - lw, cx = ax, dy = yc - ay, xo, xi;
			if (fabs(dy) >= ay)
				continue;
			xo = ax * sqrt(1 - dy * dy / (ay * ay));
			xi = ix > 0 && iy > 0 && fabs(dy) < iy ? ix * sqrt(1 - dy * dy / (iy * iy)) : 0;
			if (xi > 0) {
				doodlespan(row, w, (int)(cx - xo), (int)ceil(cx - xi), line);
				doodlespan(row, w, (int)ceil(cx - xi), (int)(cx + xi), fill);
				doodlespan(row, w, (int)(cx + xi), (int)ceil(cx + xo), line);
			} else {
				doodlespan(row, w, (int)(cx - xo), (int)ceil(cx + xo), line);
			}
		}
	}
	if (doodle.node)
		wlr_scene_node_destroy(&doodle.node->node);
	doodle.node = wlr_scene_buffer_create(layers[LyrBottom], &b->base);
	if (doodle.node)
		doodle.node->point_accepts_input = doodlenoinput;
	wlr_buffer_drop(&b->base);
	if (!doodle.node)
		return;
	wlr_scene_node_lower_to_bottom(&doodle.node->node);
	wlr_scene_buffer_set_dest_size(doodle.node, (int)(x1 - x0), (int)(y1 - y0));
	wlr_scene_node_set_position(&doodle.node->node, (int)x0, (int)y0);
}

static int
doodleshapetick(void *data)
{
	doodle.shapepending = 0;
	if (doodle.active && doodle.shape != 3 && doodle.m)
		doodleshape();
	return 0;
}

static void
doodledraw(void)
{
	if (doodle.shape == 3) {
		doodlefire();
		return;
	}
	if (!doodle.shapetimer)
		doodle.shapetimer = wl_event_loop_add_timer(event_loop, doodleshapetick, NULL);
	if (!doodle.shapepending) {
		doodle.shapepending = 1;
		wl_event_source_timer_update(doodle.shapetimer, 16);
	}
}

static void
achieve(const char *id)
{
	const char *argv[] = { "tinyhat-achieve", id, NULL };
	Arg a = { .v = argv };
	spawn(&a);
}

static void
doodleend(void)
{
	if (!doodle.active)
		return;
	doodle.active = 0;
	padhelpoffer();
	if (stickgone)
		return;
	if (doodle.shape == 3) {
		doodle.count++;
		switch (doodleclassify()) {
		case ShapePentagram:
			logoflip = !logoflip;
			drawbars();
			glitchstart(doodle.m ? doodle.m : selmon);
			break;
		case ShapeHeart:
			achieve("doodle-heart");
			heartlogo = !heartlogo;
			drawbars();
			heartstart(doodle.m ? doodle.m : selmon);
			break;
		case ShapeCircle:
			achieve("doodle-circle");
			doodle.huecycle = !doodle.huecycle;
			break;
		case ShapeSquare:
			achieve("doodle-square");
			doodle.pixel = !doodle.pixel;
			pixelstart(doodle.m ? doodle.m : selmon, doodle.fx, doodle.fy, doodle.fsize);
			break;
		case ShapeSpiral:
			achieve("doodle-spiral");
			doodle.rainbow = !doodle.rainbow;
			hypnostart(doodle.m ? doodle.m : selmon, doodle.fx, doodle.fy, doodle.fdir);
			break;
		}
		return;
	}
	if (doodle.shapetimer)
		wl_event_source_timer_update(doodle.shapetimer, 0);
	doodle.shapepending = 0;
	if (doodle.node) {
		wlr_scene_node_destroy(&doodle.node->node);
		doodle.node = NULL;
		doodle.count++;
	}
}

static void
dothide(void)
{
	if (dot.node)
		wlr_scene_node_destroy(&dot.node->node);
	dot.node = NULL;
	dot.c = NULL;
}

static void
dotplace(void)
{
	Client *c = dot.c;
	int x = c->geom.x + c->geom.width - DotIn, y = c->geom.y + c->geom.height - DotIn;

	wlr_scene_node_set_position(&dot.node->node, x, y);
}

static int
dothit(void)
{
	return dot.node && hypot(cursor->x - (dot.node->node.x + DotIn),
			cursor->y - (dot.node->node.y + DotIn)) <= DotReach;
}

static uint32_t
dotpixel(int x, int y, int bw, uint32_t line, uint32_t glow)
{
	int out = MAX(x, y), along = -MIN(x, y), depth = -2 - 2 * bw - x - y;
	if (out >= 0) {
		if (x + y > DotOut || along > DotIn - 1 - out)
			return 0;
		return out == 1 && along >= 4 && along <= 10 ? glow : line;
	}
	if (out >= -bw)
		return line;
	return depth <= 4 ? line : depth == 7 || depth == 8 ? glow : 0;
}

static void
dotupdate(Client *c, struct wlr_surface *surface)
{
	double right = 0, bottom = 0;
	uint32_t line, glow;
	WallBuffer *b;

	if (!c && !surface)
		c = borderat(cursor->x, cursor->y);
	else if (!surface)
		c = NULL;
	if (c && c->mon) {
		right = c->geom.x + c->geom.width;
		bottom = c->geom.y + c->geom.height;
	}
	if (!c || !c->mon || locked || seat->drag || active_constraint || client_is_unmanaged(c)
			|| c->isfullscreen || c->ismaximized || c->mon->gameclient == c
			|| c->geom.width < 4 * DotZone || c->geom.height < 3 * DotZone
			|| cursor->x < right - DotZone || cursor->y < bottom - DotZone
			|| (surface && wlr_xdg_popup_try_from_wlr_surface(surface))) {
		dothide();
		return;
	}
	if (!dot.node) {
		line = 0xff000000;
		for (int i = 0; i < 3; i++)
			line |= (uint32_t)lround(c->border[0]->color[i] * 255) << (16 - 8 * i);
		glow = 0xff000000 | ((line >> 1 & 0x7f7f7f) + 0x7f7f7f);
		b = wallbuffer(DotW, DotH, 0);
		b->format = DRM_FORMAT_ARGB8888;
		for (int y = 0; y < DotH; y++) {
			uint32_t *row = (uint32_t *)((char *)b->data + (size_t)y * b->stride);
			for (int x = 0; x < DotW; x++) {
				row[x] = dotpixel(x - DotIn, y - DotIn, (int)c->bw, line, glow);
			}
		}
		dot.node = wlr_scene_buffer_create(layers[LyrOverlay], &b->base);
		wlr_buffer_drop(&b->base);
		if (!dot.node)
			return;
		dot.node->point_accepts_input = doodlenoinput;
		wlr_scene_buffer_set_filter_mode(dot.node, WLR_SCALE_FILTER_NEAREST);
	}
	dot.c = c;
	dotplace();
}

static struct wlr_scene_buffer *tipnode;
static char tipshown[sizeof(notice)];

void
tipupdate(void)
{
	Monitor *m, *hm = NULL;
	const char *text = NULL;
	int ix0 = 0, ix1 = 0;
	static char held[sizeof(notice)];
	static int held0, held1;

	wl_list_for_each(m, &mons, link) {
		int cx;
		if (!m->wlr_output->enabled || !m->scene_buffer->node.enabled || m != selmon
				|| m->fullscreen_bg->node.enabled
				|| cursor->x < m->m.x || cursor->x >= m->m.x + m->m.width
				|| cursor->y < m->m.y + (topbar ? 0 : m->m.height - m->b.real_height)
				|| cursor->y >= m->m.y + (topbar ? m->b.real_height : m->m.height))
			continue;
		cx = (int)((cursor->x - m->m.x) * m->wlr_output->scale);
		for (int i = 0; i < m->ntips; i++)
			if (cx >= m->tipx[i][0] && cx < m->tipx[i][1]) {
				hm = m;
				text = m->tips[i];
				ix0 = m->tipx[i][0];
				ix1 = m->tipx[i][1];
			}
		if (!text && !held[0] && cx >= m->notex0 && cx < m->notex1) {
			snprintf(held, sizeof(held), "%s", notice);
			held0 = m->notex0;
			held1 = m->notex1;
		}
		if (!text && held[0] && cx >= held0 && cx < held1) {
			hm = m;
			text = held;
			ix0 = held0;
			ix1 = held1;
		}
	}
	if (text != held)
		held[0] = '\0';
	if (voltip[0] && text && strstr(text, "% volume"))
		text = voltip;
	else if (!text || !strstr(text, "% volume"))
		voltip[0] = '\0';
	if (cursor_mode != CurNormal)
		text = NULL;
	if (text && tipnode && !strcmp(text, tipshown))
		return;
	if (tipnode) {
		wlr_scene_node_destroy(&tipnode->node);
		tipnode = NULL;
		tipshown[0] = '\0';
	}
	if (!text)
		return;
	{
		double s = hm->wlr_output->scale;
		enum { MaxLines = 8 };
		static char lines[MaxLines][sizeof(notice)];
		int n = 0, tw = 0, pad = hm->lrpad / 2, maxw = hm->b.width - 2 * pad - 2, bw, bh, x, y;
		uint32_t scheme[3] = { colors[SchemeNorm][ColFg], colors[SchemeNorm][ColBg], colors[SchemeNorm][ColBorder] };
		WallBuffer *b;
		Drwl d = { 0 };
		for (const char *t = text; *t && n < MaxLines; n++) {
			size_t len = 0;
			for (size_t i = 1; ; i++) {
				if (t[i] && t[i] != ' ')
					continue;
				snprintf(lines[n], sizeof(lines[n]), "%.*s", (int)i, t);
				if (len && (int)drwl_font_getwidth(hm->drw, lines[n]) > maxw)
					break;
				len = i;
				if (!t[i])
					break;
			}
			snprintf(lines[n], sizeof(lines[n]), "%.*s", (int)len, t);
			tw = MAX(tw, (int)drwl_font_getwidth(hm->drw, lines[n]));
			t += len;
			while (*t == ' ')
				t++;
		}
		bw = MIN(tw, maxw) + 2 * pad + 2;
		bh = hm->b.height + (n - 1) * hm->drw->font->height;
		b = wallbuffer(bw, bh, 0);
		d.font = hm->drw->font;
		drwl_setimage(&d, b->image);
		drwl_setscheme(&d, (uint32_t[3]){ scheme[2], scheme[2], 0 });
		drwl_rect(&d, 0, 0, bw, bh, 1, 0);
		drwl_setscheme(&d, scheme);
		drwl_rect(&d, 1, 1, bw - 2, bh - 2, 1, 1);
		for (int i = 0; i < n; i++)
			drwl_text(&d, 1, (bh - (n - 2 * i) * hm->drw->font->height) / 2, bw - 2, hm->drw->font->height, pad, lines[i], 0);
		x = MAX(0, MIN((ix0 + ix1) / 2 - bw / 2, hm->b.width - bw));
		y = topbar ? hm->b.height : (int)(hm->m.height * s) - hm->b.height - bh;
		tipnode = wlr_scene_buffer_create(layers[LyrOverlay], &b->base);
		wlr_buffer_drop(&b->base);
		if (!tipnode)
			return;
		wlr_scene_buffer_set_dest_size(tipnode, (int)(bw / s + 0.5), (int)(bh / s + 0.5));
		wlr_scene_node_set_position(&tipnode->node, hm->m.x + (int)(x / s), hm->m.y + (int)(y / s));
		snprintf(tipshown, sizeof(tipshown), "%s", text);
	}
}

static struct {
	struct wlr_scene_buffer *node;
	struct wl_event_source *timer;
	Monitor *mon;
	Fnt *font;
	long long shown;
	int w, h;
} hk;

static void
hotkeyhide(void)
{
	if (hk.node)
		wlr_scene_node_destroy(&hk.node->node);
	hk.node = NULL;
	hk.mon = NULL;
	if (hk.timer)
		wl_event_source_timer_update(hk.timer, 0);
}

static void
hotkeypad(void)
{
	if (hk.node && nowms() > hk.shown + 400)
		hotkeyhide();
}

static int
hotkeyclick(double x, double y)
{
	if (!hk.node || !wlr_scene_node_at(&hk.node->node, x, y, NULL, NULL))
		return 0;
	hotkeyhide();
	return 1;
}

static void
hotkeyplace(void)
{
	Monitor *m;
	int found = 0, f, fw, fh;
	wl_list_for_each(m, &mons, link)
		found |= m == hk.mon;
	if (!hk.node || !found || !hk.mon->wlr_output->enabled) {
		hotkeyhide();
		return;
	}
	m = hk.mon;
	fw = m->m.width * 9 / 10 / hk.w;
	fh = m->m.height * 4 / 5 / hk.h;
	f = MAX(1, MIN(MIN(fw, fh), 3));
	wlr_scene_buffer_set_dest_size(hk.node, hk.w * f, hk.h * f);
	wlr_scene_node_set_position(&hk.node->node, m->m.x + (m->m.width - hk.w * f) / 2,
		m->m.y + (m->m.height - hk.h * f) / 2);
}

static int
hotkeytick(void *data)
{
	if (nowms() >= hk.shown + 12000) {
		hotkeyhide();
		return 0;
	}
	hotkeyplace();
	wl_event_source_timer_update(hk.timer, 300);
	return 0;
}

static int
hotkeyseen(const char *name)
{
	char dir[PATH_MAX], path[PATH_MAX];
	const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	int fd;
	if (!nohelppath(path, sizeof(path)) || !access(path, F_OK))
		return 1;
	if (state && *state == '/')
		snprintf(dir, sizeof(dir), "%s/tinyhat/hotkeys", state);
	else if (home && *home)
		snprintf(dir, sizeof(dir), "%s/.local/state/tinyhat/hotkeys", home);
	else
		return 1;
	if (snprintf(path, sizeof(path), "%s/%s", dir, name) >= (int)sizeof(path) || !access(path, F_OK))
		return 1;
	for (char *p = dir + 1; *p; p++)
		if (*p == '/') {
			*p = '\0';
			mkdir(dir, 0755);
			*p = '/';
		}
	mkdir(dir, 0755);
	if ((fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0644)) < 0)
		return 1;
	close(fd);
	return 0;
}

static void
hotkeyshow(Client *c)
{
	static const char *hkfonts[] = { "Terminus:pixelsize=12:weight=bold", "monospace:pixelsize=12" };
	char exe[PATH_MAX], path[PATH_MAX], real[PATH_MAX], line[256];
	char hkeys[12][32], acts[12][96], title[96] = "";
	uint32_t ink = 0x1a1b26ff, paper = 0xfdf6e3ff, head = colors[SchemeSel][ColBg], cap = 0xffffffff;
	pid_t pid = clientpid(c);
	int n = 0, kw = 0, aw = 0, rh, pad = 6, gap = 8, tw, fw, y;
	const char *foot = "Shown once - press a key, a button or click to hide";
	const char *base;
	ssize_t len;
	FILE *fp;
	WallBuffer *b;
	Drwl d = { 0 };

	if (pid <= 0 || !c->mon || handheld > 0 || hasenv(c, "TINYHAT_HOTKEYS=0"))
		return;
	snprintf(path, sizeof(path), "/proc/%d/exe", (int)pid);
	if ((len = readlink(path, exe, sizeof(exe) - 1)) <= 0)
		return;
	exe[len] = '\0';
	base = strrchr(exe, '/') ? strrchr(exe, '/') + 1 : exe;
	snprintf(path, sizeof(path), "/usr/share/tinyhat/hotkeys/%s", base);
	if ((len = readlink(path, real, sizeof(real) - 1)) > 0) {
		real[len] = '\0';
		base = strrchr(real, '/') ? strrchr(real, '/') + 1 : real;
	}
	if (hotkeyseen(base))
		return;
	if (!(fp = fopen(path, "r")))
		return;
	while (fgets(line, sizeof(line), fp)) {
		char *tab;
		line[strcspn(line, "\n")] = '\0';
		if (!title[0]) {
			snprintf(title, sizeof(title), "%s", line);
		} else if ((tab = strchr(line, '\t')) && n < (int)LENGTH(hkeys)) {
			*tab = '\0';
			snprintf(hkeys[n], sizeof(hkeys[0]), "%s", line);
			snprintf(acts[n], sizeof(acts[0]), "%s", tab + 1 + strspn(tab + 1, "\t"));
			n++;
		}
	}
	fclose(fp);
	if (!n)
		return;
	if (!hk.font && !(hk.font = fcft_from_name(LENGTH(hkfonts), hkfonts, NULL)))
		return;
	d.font = hk.font;
	for (int i = 0; i < n; i++) {
		kw = MAX(kw, (int)drwl_font_getwidth(&d, hkeys[i]));
		aw = MAX(aw, (int)drwl_font_getwidth(&d, acts[i]));
	}
	tw = drwl_font_getwidth(&d, title);
	fw = drwl_font_getwidth(&d, foot);
	rh = hk.font->height + 6;
	hk.w = MAX(MAX(2 * pad + kw + 8 + gap + aw, tw + 2 * pad), fw + 2 * pad) + 4;
	hk.h = rh + 4 + pad + n * (rh + 2) + rh + pad;
	hotkeyhide();
	b = wallbuffer(hk.w, hk.h, 0);
	drwl_setimage(&d, b->image);
	drwl_setscheme(&d, (uint32_t[3]){ ink, ink, 0 });
	drwl_rect(&d, 0, 0, hk.w, hk.h, 1, 0);
	drwl_setscheme(&d, (uint32_t[3]){ paper, paper, 0 });
	drwl_rect(&d, 2, 2, hk.w - 4, hk.h - 4, 1, 0);
	drwl_setscheme(&d, (uint32_t[3]){ 0xffffffff, head, 0 });
	drwl_text(&d, 2, 2, hk.w - 4, rh, (hk.w - 4 - tw) / 2, title, 0);
	drwl_setscheme(&d, (uint32_t[3]){ ink, ink, 0 });
	drwl_rect(&d, 2, 2 + rh, hk.w - 4, 2, 1, 0);
	y = 4 + rh + pad;
	for (int i = 0; i < n; i++, y += rh + 2) {
		int x = 2 + pad, w = (int)drwl_font_getwidth(&d, hkeys[i]) + 8;
		drwl_setscheme(&d, (uint32_t[3]){ ink, ink, 0 });
		drwl_rect(&d, x + 1, y, w - 2, rh - 1, 1, 0);
		drwl_rect(&d, x, y + 1, w, rh - 3, 1, 0);
		drwl_setscheme(&d, (uint32_t[3]){ ink, cap, 0 });
		drwl_text(&d, x + 1, y + 1, w - 2, rh - 4, 3, hkeys[i], 0);
		drwl_setscheme(&d, (uint32_t[3]){ ink, paper, 0 });
		drwl_text(&d, x + kw + 8 + gap, y, aw, rh - 1, 0, acts[i], 0);
	}
	drwl_setscheme(&d, (uint32_t[3]){ 0x8a8f98ff, paper, 0 });
	drwl_text(&d, 2, y, hk.w - 4, rh, (hk.w - 4 - fw) / 2, foot, 0);
	hk.node = wlr_scene_buffer_create(layers[LyrOverlay], &b->base);
	wlr_buffer_drop(&b->base);
	if (!hk.node)
		return;
	wlr_scene_buffer_set_filter_mode(hk.node, WLR_SCALE_FILTER_NEAREST);
	hk.mon = c->mon;
	hk.shown = nowms();
	hotkeyplace();
	if (!hk.timer)
		hk.timer = wl_event_loop_add_timer(event_loop, hotkeytick, NULL);
	wl_event_source_timer_update(hk.timer, 300);
}

static pixman_color_t
wallcolor(uint32_t rgb)
{
	return (pixman_color_t){ (rgb >> 16 & 0xff) * 0x101, (rgb >> 8 & 0xff) * 0x101, (rgb & 0xff) * 0x101, 0xffff };
}

static void
wallfreebits(pixman_image_t *image, void *data)
{
	free(data);
}

static pixman_image_t *
wallload(const char *path)
{
	png_image png = { .version = PNG_IMAGE_VERSION };
	pixman_image_t *image;
	uint32_t *px;

	if (!png_image_begin_read_from_file(&png, path))
		return NULL;
	png.format = PNG_FORMAT_BGRA;
	if (!(px = malloc(PNG_IMAGE_SIZE(png)))) {
		png_image_free(&png);
		return NULL;
	}
	if (!png_image_finish_read(&png, NULL, px, 0, NULL)) {
		free(px);
		return NULL;
	}
	for (size_t i = 0; i < (size_t)png.width * png.height; i++) {
		uint32_t p = px[i], a = p >> 24;
		px[i] = a << 24 | ((p >> 16 & 0xff) * a / 255) << 16 | ((p >> 8 & 0xff) * a / 255) << 8 | (p & 0xff) * a / 255;
	}
	if (!(image = pixman_image_create_bits(PIXMAN_a8r8g8b8, png.width, png.height, px, png.width * 4))) {
		free(px);
		return NULL;
	}
	pixman_image_set_destroy_function(image, wallfreebits, px);
	return image;
}

static int
wallgcd(int a, int b)
{
	while (b) {
		int t = a % b;
		a = b;
		b = t;
	}
	return a;
}

static int
wallunit(pixman_image_t *img)
{
	const uint32_t *px = pixman_image_get_data(img);
	int w = pixman_image_get_width(img), h = pixman_image_get_height(img), stride = pixman_image_get_stride(img) / 4;
	int unit = wallgcd(w, h);
	for (int y = 0; y < h && unit > 1; y++, px += stride)
		for (int x = 0; x < w; x++)
			if ((x % unit && px[x] != px[x - 1]) || (y % unit && px[x] != px[x - stride]))
				unit = wallgcd(wallgcd(unit, x % unit && px[x] != px[x - 1] ? x : 0), y % unit && px[x] != px[x - stride] ? y : 0);
	return unit;
}

static int
walltile(Monitor *m, pixman_image_t *img, const pixman_color_t *bg)
{
	int iw = pixman_image_get_width(img), ih = pixman_image_get_height(img), s = (int)m->wlr_output->scale;
	int tw = iw * ((255 + iw) / iw), th = ih * ((255 + ih) / ih);
	WallBuffer *b;
	if (s != m->wlr_output->scale || tw % s || th % s || tw * 2 > m->m.width * s || th * 2 > m->m.height * s)
		return 0;
	b = wallbuffer(tw, th, 1);
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, b->image, bg, 1, &(pixman_rectangle16_t){ 0, 0, tw, th });
	pixman_image_set_repeat(img, PIXMAN_REPEAT_NORMAL);
	pixman_image_composite32(PIXMAN_OP_OVER, img, NULL, b->image, 0, 0, 0, 0, 0, 0, tw, th);
	for (int y = 0; y < m->m.height; y += th / s) {
		for (int x = 0; x < m->m.width; x += tw / s) {
			int w = MIN(tw / s, m->m.width - x), h = MIN(th / s, m->m.height - y);
			struct wlr_scene_buffer *sb = wlr_scene_buffer_create(wall_tree, &b->base);
			if (!sb)
				continue;
			wlr_scene_buffer_set_source_box(sb, &(struct wlr_fbox){ 0, 0, w * s, h * s });
			wlr_scene_buffer_set_dest_size(sb, w, h);
			wlr_scene_node_set_position(&sb->node, m->m.x + x, m->m.y + y);
		}
	}
	wlr_buffer_drop(&b->base);
	return 1;
}

static void
wallimage(Monitor *m, pixman_image_t *img)
{
	double s = m->wlr_output->scale, W = m->m.width * s, H = m->m.height * s;
	double iw = pixman_image_get_width(img), ih = pixman_image_get_height(img);
	double kx = 1, ky = 1, dx = 0, dy = 0, bx = 0, by = 0, bw = W, bh = H;
	double w = 0, h = 0;
	int rgb565 = 0, repeat = 0, tiny = m->m.height <= 240, nparams = 0;
	pixman_fixed_t *params = NULL;
	pixman_transform_t t;
	pixman_color_t bg = wallcolor(wallrgb);
	WallBuffer *b;

	if (!strcmp(wallmode, "fill")) {
		kx = ky = MAX(W / iw, H / ih);
		dx = (W - iw * kx) / 2;
		dy = (H - ih * ky) / 2;
	} else if (!strcmp(wallmode, "fit")) {
		kx = ky = MIN(W / iw, H / ih);
		bw = iw * kx;
		bh = ih * ky;
		bx = (W - bw) / 2;
		by = (H - bh) / 2;
	} else if (!strcmp(wallmode, "stretch")) {
		kx = W / iw;
		ky = H / ih;
	} else if (!strcmp(wallmode, "tile")) {
		repeat = 1;
		rgb565 = 1;
	} else if (!strcmp(wallmode, "left")) {
		double part = tiny ? 0.16 : 0.1;
		kx = ky = MIN(1, MIN(H * part / ih, W * part / iw));
		bw = iw * kx;
		bh = ih * ky;
		bx = W * 0.1;
		by = H / 2 - bh / 2;
		rgb565 = 1;
	} else {
		if (tiny)
			kx = ky = MIN(1, MAX(1, round(MIN(H * 0.9 / ih, W * 0.9 / iw) * 8)) / 8);
		bw = MIN(iw * kx, W);
		bh = MIN(ih * ky, H);
		bx = (W - bw) / 2;
		by = (H - bh) / 2;
		dx = (bw - iw * kx) / 2;
		dy = (bh - ih * ky) / 2;
		if (m->m.width <= 640 && m->m.height <= 480) {
			double down = wallsmalldown * s * ky, nb = MIN(by + down, H - bh);
			down -= nb - by;
			by = nb;
			dy += down;
		}
		rgb565 = 1;
	}
	if ((int)bw < 1 || (int)bh < 1)
		return;
	if (repeat && !wallflat && walltile(m, img, &bg))
		return;
	if (!repeat && !wallflat && kx == ky && kx >= 1 && bw == iw * kx && bh == ih * ky) {
		int unit = wallunit(img);
		if (unit > 1 && unit * kx == floor(unit * kx)) {
			w = bw;
			h = bh;
			bw = iw / unit;
			bh = ih / unit;
			kx = ky = 1.0 / unit;
		}
	}
	b = wallbuffer((int)bw, (int)bh, rgb565);
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, b->image, &bg, 1, &(pixman_rectangle16_t){ 0, 0, (int)bw, (int)bh });
	pixman_transform_init_scale(&t, pixman_double_to_fixed(1 / kx), pixman_double_to_fixed(1 / ky));
	pixman_image_set_transform(img, &t);
	if (tiny && w <= 0 && kx < 0.5 && ky < 0.5)
		params = pixman_filter_create_separable_convolution(&nparams, pixman_double_to_fixed(1 / kx), pixman_double_to_fixed(1 / ky),
				PIXMAN_KERNEL_LINEAR, PIXMAN_KERNEL_LINEAR, PIXMAN_KERNEL_BOX, PIXMAN_KERNEL_BOX, 4, 4);
	if (w > 0)
		pixman_image_set_filter(img, PIXMAN_FILTER_NEAREST, NULL, 0);
	else if (params)
		pixman_image_set_filter(img, PIXMAN_FILTER_SEPARABLE_CONVOLUTION, params, nparams);
	else
		pixman_image_set_filter(img, kx == 1 && ky == 1 ? PIXMAN_FILTER_NEAREST : PIXMAN_FILTER_BILINEAR, NULL, 0);
	free(params);
	pixman_image_set_repeat(img, repeat ? PIXMAN_REPEAT_NORMAL : PIXMAN_REPEAT_NONE);
	pixman_image_composite32(PIXMAN_OP_OVER, img, NULL, b->image, (int)-dx, (int)-dy, 0, 0, 0, 0, (int)bw, (int)bh);
	wallplace(b, m, bx, by, w, h);
}

static uint32_t
wallmix(uint32_t a, uint32_t b, double t)
{
	uint32_t out = 0;
	for (int sh = 0; sh <= 16; sh += 8)
		out |= (uint32_t)((a >> sh & 0xff) * (1 - t) + (b >> sh & 0xff) * t + 0.5) << sh;
	return out;
}

typedef struct {
	double x, keyw;
	int row;
} HelpPos;

static int
lowdpi(Monitor *m)
{
	struct wlr_output *o = m->wlr_output;
	double dpi = physdpi(o, o->width, o->height);
	if (dpi > 0)
		return dpi < 72;
	return o->width < 1024 || o->height < 768;
}

static int
barzoom(Monitor *m)
{
	struct wlr_output *o = m->wlr_output;
	double dpi = physdpi(o, o->width, o->height);
	if (dpi > 0)
		return dpi / o->scale >= 144 && MAX(o->width, o->height) / o->scale >= 1024 ? 2 : 1;
	return o->width / o->scale > 2560 ? 2 : 1;
}

static int
burntext(WallBuffer *b, int x, int y, const char *text, uint32_t bg, uint32_t fg)
{
	int start = x;
	for (const unsigned char *p = (const unsigned char *)text; *p;) {
		uint32_t rune = *p++;
		size_t i;
		if (rune >= 0xc0) {
			rune &= rune >= 0xe0 ? 0x0f : 0x1f;
			while ((*p & 0xc0) == 0x80)
				rune = rune << 6 | (*p++ & 0x3f);
		}
		for (i = 0; i < LENGTH(burnfont) && burnfont[i].rune != rune; i++);
		if (i == LENGTH(burnfont)) {
			x += 4;
			continue;
		}
		for (int r = 0; b && r < 6 && y + r < b->base.height; r++) {
			uint16_t *row = (uint16_t *)((char *)b->data + (y + r) * b->stride);
			for (int k = 0; k < burnfont[i].width && x + k < b->base.width; k++) {
				int v = burnfont[i].rows[r] >> 2 * k & 3;
				uint32_t c = wallmix(bg, fg, v == 3 ? 1 : 0.25);
				if (v)
					row[x + k] = (c >> 8 & 0xf800) | (c >> 5 & 0x07e0) | (c >> 3 & 0x001f);
			}
		}
		x += burnfont[i].width + 1;
	}
	return x - start;
}

static int
helpwidth(Drwl *d, const char *text)
{
	return d->font ? (int)drwl_font_getwidth(d, text) : burntext(NULL, 0, 0, text, 0, 0);
}

static void
helpdraw(Drwl *d, WallBuffer *b, int x, int y, int lineh, const char *text, uint32_t bg, uint32_t fg)
{
	uint32_t scheme[3] = { fg << 8 | 0xff, bg << 8 | 0xff, 0 };
	if (!d->font) {
		burntext(b, x, y, text, bg, fg);
		return;
	}
	drwl_setscheme(d, scheme);
	drwl_text(d, x, y, helpwidth(d, text) + 1, lineh, 0, text, 0);
}

static void
helpmeasure(Drwl *d, char lines[][160], int from, int to, double *keyw, double *descw, double *headw)
{
	*keyw = *descw = *headw = 0;
	for (int i = from; i < to; i++) {
		char *tab = strchr(lines[i], '\t');
		if (tab) {
			*tab = '\0';
			*keyw = MAX(*keyw, helpwidth(d, lines[i]));
			*descw = MAX(*descw, helpwidth(d, tab + 1));
			*tab = '\t';
		} else {
			*headw = MAX(*headw, helpwidth(d, lines[i]));
		}
	}
}

static int
helplayout(Drwl *d, char lines[][160], int n, int split, double gap, double maxw, HelpPos *pos, double *w)
{
	double keyw, descw, headw, k1, d1, h1, k2, d2, h2;
	int row = 0;

	helpmeasure(d, lines, 0, n, &keyw, &descw, &headw);
	*w = split ? 0 : MAX(keyw + gap + descw, headw);
	for (int i = 0; i < n;) {
		int start = i, tabbed = 1, half;
		if (!lines[i][0]) {
			pos[i++] = (HelpPos){ 0, 0, row++ };
			continue;
		}
		while (i < n && lines[i][0])
			tabbed &= strchr(lines[i++], '\t') != NULL;
		half = (i - start + 1) / 2;
		if (split && tabbed && i - start > 1) {
			helpmeasure(d, lines, start, start + half, &k1, &d1, &h1);
			helpmeasure(d, lines, start + half, i, &k2, &d2, &h2);
			if (k1 + gap + d1 + gap * 2 + k2 + gap + d2 <= maxw) {
				for (int j = start; j < i; j++)
					pos[j] = j < start + half ? (HelpPos){ 0, k1, row + j - start }
						: (HelpPos){ k1 + gap + d1 + gap * 2, k2, row + j - start - half };
				row += half;
				*w = MAX(*w, k1 + gap + d1 + gap * 2 + k2 + gap + d2);
				continue;
			}
		}
		if (split) {
			helpmeasure(d, lines, start, i, &k1, &d1, &h1);
			*w = MAX(*w, MAX(k1 || d1 ? k1 + gap + d1 : 0, h1));
		} else {
			k1 = keyw;
		}
		for (int j = start; j < i; j++)
			pos[j] = (HelpPos){ 0, k1, row++ };
	}
	return row;
}

static int
helpwrap(Drwl *d, char text[][160], int ntext, char lines[][160], double maxw)
{
	char buf[160];
	int n = 0;
	for (int i = 0; i < ntext && n < 48; i++) {
		const char *p = text[i];
		if (strchr(p, '\t') || helpwidth(d, text[i]) <= maxw) {
			snprintf(lines[n++], sizeof(lines[0]), "%s", p);
			continue;
		}
		while (*p && n < 48) {
			int cut = (int)strlen(p);
			for (;;) {
				int sp = cut - 1;
				snprintf(buf, sizeof(buf), "%.*s", cut, p);
				if (helpwidth(d, buf) <= maxw)
					break;
				while (sp > 0 && p[sp] != ' ')
					sp--;
				if (sp <= 0)
					break;
				cut = sp;
			}
			snprintf(lines[n++], sizeof(lines[0]), "%.*s", cut, p);
			p += cut;
			while (*p == ' ')
				p++;
		}
	}
	return n;
}

static int
helpdrop(char lines[][160], int n, const HelpPos *pos)
{
	int best = -1, bestn = 1, end;
	for (int i = 0; i < n;) {
		int start = i, tabbed = 1;
		if (!lines[i][0]) {
			i++;
			continue;
		}
		while (i < n && lines[i][0])
			tabbed &= strchr(lines[i++], '\t') != NULL;
		if (tabbed && i - start > bestn && pos[i - 1].x == pos[start].x) {
			best = start;
			bestn = i - start;
		}
	}
	if (best < 0)
		return n;
	end = best + bestn;
	if (end < n && !lines[end][0])
		end++;
	memmove(lines[best], lines[end], (size_t)(n - end) * sizeof(lines[0]));
	return n - (end - best);
}

static void
wallhelp(Monitor *m)
{
	char text[48][160], lines[48][160];
	HelpPos pos[48];
	int n = 0, ntext = 0, rows;
	double s = m->wlr_output->scale, W = m->m.width * s, H = m->m.height * s;
	double size = MAX(9, H / 72), pad = size, gap = size * 1.5, margin = size * 2, r = size * 0.8;
	double w, pw, ph, x, y;
	static const int tersizes[] = { 28, 24, 22, 20, 18, 16, 14, 12 };
	int tiny = MAX(W, H) < 640 || MIN(W, H) < 480, small = MAX(W, H) < 1024, lowres = small || lowdpi(m);
	int ti = small && handheld > 0 && padhelpbuf ? 0 : 5;
	const char *names[] = { lowres ? "Terminus" : "JetBrains Mono NL" };
	char attrs[32];
	uint32_t panel = wallmix(wallrgb, 0x16161e, 0xd0 / 255.0);
	Drwl d = { 0 };
	WallBuffer *b;
	FILE *f;
	int bw, bh, lineh;
	double top, maxh;

	const char *ht = handheld > 0 && padhelpbuf ? padhelpbuf : tiny && shorthelpbuf ? shorthelpbuf : helptextbuf;
	if (!strcmp(helppath, "on") ? !ht || !(f = fmemopen((char *)ht, tiny && ht == helptextbuf ? helpfooter : strlen(ht), "r"))
			: !(f = fopen(helppath, "r")))
		return;
	while (ntext < 48 && fgets(text[ntext], sizeof(text[ntext]), f)) {
		text[ntext][strcspn(text[ntext], "\n")] = '\0';
		ntext++;
	}
	fclose(f);
	if (!ntext)
		return;
	if (lowres)
		size = tiny ? 8 : tersizes[ti];
	for (;;) {
		pad = tiny ? size / 2 : size, gap = tiny ? 5 : size * 1.5, margin = tiny ? 6 : size * 2, r = size * 0.8;
		top = tiny ? (topbar ? m->b.real_height * s : 0) + margin : margin * 1.5;
		maxh = tiny ? H - top - margin : H - margin * 2.5;
		snprintf(attrs, sizeof(attrs), "pixelsize=%d", (int)(size + 0.5));
		if (!tiny && !(d.font = fcft_from_name(1, names, attrs)))
			return;
		lineh = tiny ? 8 : d.font->height;
		n = helpwrap(&d, text, ntext, lines, W - margin * 2 - pad * 2);
		rows = helplayout(&d, lines, n, 0, gap, W - margin * 2 - pad * 2, pos, &w);
		if (rows * lineh + 2 * pad > maxh || w + 2 * pad > W - margin * 2)
			rows = helplayout(&d, lines, n, 1, gap, W - margin * 2 - pad * 2, pos, &w);
		pw = w + 2 * pad;
		ph = rows * lineh + 2 * pad;
		if (tiny || (lowres ? ti == LENGTH(tersizes) - 1 : size <= 9) || (ph <= maxh && pw <= W - margin * 2))
			break;
		fcft_destroy(d.font);
		size = lowres ? tersizes[++ti] : size - 1;
	}
	while (pw > W - margin * 2) {
		int widest = -1;
		double most = 0;
		for (int i = 0; i < n; i++) {
			double k, dw, hw;
			helpmeasure(&d, lines, i, i + 1, &k, &dw, &hw);
			if (strchr(lines[i], '\t') && k + dw > most) {
				most = k + dw;
				widest = i;
			}
		}
		if (widest < 0)
			break;
		memmove(lines[widest], lines[widest + 1], (size_t)(--n - widest) * sizeof(lines[0]));
		rows = helplayout(&d, lines, n, 1, gap, W - margin * 2 - pad * 2, pos, &w);
		pw = w + 2 * pad;
		ph = rows * lineh + 2 * pad;
	}
	while (ph > maxh) {
		int left = helpdrop(lines, n, pos);
		if (left == n)
			break;
		n = left;
		rows = helplayout(&d, lines, n, 1, gap, W - margin * 2 - pad * 2, pos, &w);
		pw = w + 2 * pad;
		ph = rows * lineh + 2 * pad;
	}
	x = MAX(margin, W - pw - margin);
	y = top;
	bw = (int)pw + 2;
	bh = (int)ph + 2;
	b = wallbuffer(bw, bh, 1);
	for (int py = 0; py < bh; py++) {
		uint16_t *row = (uint16_t *)((char *)b->data + py * b->stride);
		for (int px = 0; px < bw; px++) {
			double qx = fabs(px + 0.5 - bw / 2.0) - (pw / 2 - r), qy = fabs(py + 0.5 - bh / 2.0) - (ph / 2 - r);
			double dist = hypot(MAX(qx, 0), MAX(qy, 0)) + MIN(MAX(qx, qy), 0) - r;
			uint32_t c = wallmix(panel, wallrgb, MIN(1, MAX(0, dist + 0.5)));
			c = wallmix(c, 0x1a9e96, MIN(1, MAX(0, 1.5 - fabs(dist))));
			row[px] = (c >> 8 & 0xf800) | (c >> 5 & 0x07e0) | (c >> 3 & 0x001f);
		}
	}
	drwl_setimage(&d, b->image);
	for (int i = 0; i < n; i++) {
		int tx = 1 + (int)(pad + pos[i].x), ty = 1 + (int)pad + pos[i].row * lineh;
		char *tab = strchr(lines[i], '\t');
		if (tab) {
			*tab = '\0';
			helpdraw(&d, b, tx, ty, lineh, lines[i], panel, 0x7dcfff);
			helpdraw(&d, b, tx + (int)(pos[i].keyw + gap), ty, lineh, tab + 1, panel, 0xc0caf5);
		} else if (lines[i][0]) {
			helpdraw(&d, b, tx, ty, lineh, lines[i], panel, i == 0 ? 0x1a9e96 : 0xa9b1d6);
		}
	}
	if (d.font)
		fcft_destroy(d.font);
	wallplace(b, m, x - 1, y - 1, 0, 0);
}

static void
wallgone(Monitor *m)
{
	static const char *skull[] = {
		".....XXXXXX.....", "...XXXXXXXXXX...", "..XXXXXXXXXXXX..", ".XXXXXXXXXXXXXX.", ".XXXXXXXXXXXXXX.",
		"XXX....XX....XXX", "XX.....XX.....XX", "XX.....XX.....XX", "XXX...XXXX...XXX", ".XXXXXX..XXXXXX.",
		"..XXXXX..XXXXX..", "...XXXXXXXXXX...", "...X.X.XX.X.X...", "...XXXXXXXXXX...", "....X.X..X.X....",
	};
	static const char *hat[] = {
		"......XXXX......", "......XXXX......", "......BBBB......", "....XXXXXXXX....",
	};
	double s = m->wlr_output->scale;
	int hats = LENGTH(hat), W = (int)(m->m.width * s), H = (int)(m->m.height * s), rows = LENGTH(skull) + LENGTH(hat), u = MIN(W, H) / 2 / rows;
	pixman_color_t bone = convert_color(0xe6dccaff), white = convert_color(0xffffffff), band = convert_color(0x9a9a9aff);
	WallBuffer *b;

	if (u < 1)
		return;
	b = wallbuffer(16 * u, rows * u, 0);
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, b->image, &(pixman_color_t){ 0 }, 1,
		&(pixman_rectangle16_t){ 0, 0, 16 * u, rows * u });
	for (int r = 0; r < rows; r++)
		for (int c = 0; c < 16; c++)
			if ((r < hats ? hat[r] : skull[r - hats])[c] != '.')
				pixman_image_fill_rectangles(PIXMAN_OP_SRC, b->image, r >= hats ? &bone : hat[r][c] == 'B' ? &band : &white, 1,
					&(pixman_rectangle16_t){ c * u, r * u, u, u });
	wallplace(b, m, (W - 16 * u) / 2, (H - rows * u) / 2, 0, 0);
}

static int
wall565(void)
{
	return helppath[0] || (wallpath[0] && strcmp(wallmode, "fill") && strcmp(wallmode, "fit") && strcmp(wallmode, "stretch"));
}

void
wallupdate(void)
{
	struct wlr_scene_node *node, *tmp;
	pixman_image_t *img = NULL;
	uint32_t c = wallrgb;
	Monitor *m;

	if (!wall_tree)
		return;
	if (stickgone) {
		wlr_scene_rect_set_color(root_bg, (float[4]){ 0, 0, 0, 1 });
		wl_list_for_each_safe(node, tmp, &wall_tree->children, link)
			wlr_scene_node_destroy(node);
		wl_list_for_each(m, &mons, link)
			if (m->wlr_output->enabled && m->m.width > 0 && m->m.height > 0)
				wallgone(m);
		return;
	}
	if (wall565()) {
		uint32_t r5 = c >> 19 & 0x1f, g6 = c >> 10 & 0x3f, b5 = c >> 3 & 0x1f;
		c = (r5 << 3 | r5 >> 2) << 16 | (g6 << 2 | g6 >> 4) << 8 | (b5 << 3 | b5 >> 2);
	}
	wlr_scene_rect_set_color(root_bg, (float[4]){ (c >> 16 & 0xff) / 255.0f, (c >> 8 & 0xff) / 255.0f, (c & 0xff) / 255.0f, 1.0f });
	wl_list_for_each_safe(node, tmp, &wall_tree->children, link)
		wlr_scene_node_destroy(node);
	if (wallpath[0])
		img = wallload(wallpath);
	wl_list_for_each(m, &mons, link) {
		if (!m->wlr_output->enabled || m->m.width <= 0 || m->m.height <= 0)
			continue;
		if (img)
			wallimage(m, img);
		if (helppath[0])
			wallhelp(m);
	}
	if (img)
		pixman_image_unref(img);
	malloc_trim(0);
}

static int
statusw(Monitor *m)
{
	return stextw(m, stext) + 2 + (lowdpi(m) ? 7 : 0);
}

static uint32_t blendcolor(uint32_t a, uint32_t b, int cov);

static uint32_t tagscheme[3], selscheme[3];
static int graytags;
static uint32_t graysaved = 1;

static void
drawtagpill(Monitor *m, int x, int w)
{
	int shrink = lowdpi(m) ? 4 : 0, h = m->b.height - 1, pad = MAX(2, m->b.height / 8) + shrink, d = h - 2 * pad - 2;
	double r;
	pixman_color_t clr;

	x += shrink;
	w -= 2 * shrink;
	r = MIN(d, w) / 2.0;

	for (int j = 0; j < d; j++)
		for (int i = 0; i < w; i++) {
			int cov = 0;
			for (int sy = 0; sy < 4; sy++)
				for (int s = 0; s < 4; s++) {
					double px = i + (s + 0.5) / 4, py = j + (sy + 0.5) / 4;
					double cx = MAX(r, MIN(w - r, px));
					cov += (px - cx) * (px - cx) + (py - r) * (py - r) <= r * r;
				}
			if (!cov)
				continue;
			clr = convert_color(blendcolor(colors[SchemeNorm][ColBg], tagcolor, cov));
			pixman_image_fill_rectangles(PIXMAN_OP_SRC, m->drw->image, &clr, 1,
				&(pixman_rectangle16_t){ x + i, pad + 2 + j, 1, 1 });
		}
}

static void
selmonsave(Monitor *m)
{
	static char last[64];
	const char *dir = getenv("XDG_RUNTIME_DIR");
	char path[PATH_MAX], tmp[PATH_MAX];
	FILE *f;
	if (!dir || !*dir || !strncmp(last, m->wlr_output->name, sizeof(last)))
		return;
	snprintf(last, sizeof(last), "%s", m->wlr_output->name);
	snprintf(path, sizeof(path), "%s/tinyhat-output", dir);
	snprintf(tmp, sizeof(tmp), "%s/.tinyhat-output", dir);
	if (!(f = fopen(tmp, "w")))
		return;
	fprintf(f, "%s\n", last);
	if (fclose(f) || rename(tmp, path))
		unlink(tmp);
}

void
drawbar(Monitor *m)
{
	int x, w, tw = 0;
	int boxs = m->drw->font->height / 9;
	int boxw = m->drw->font->height / 6 + 2;
	int boxy = lowdpi(m) ? MAX(boxs, MAX(2, (int)m->b.height / 8)) + 4 : boxs;
	uint32_t i, occ = 0, urg = 0;
	Client *c;
	Buffer *buf;

	if (m == selmon)
		selmonsave(m);
	if (!m->scene_buffer->node.enabled)
		return;
	if (!(buf = bufmon(m)))
		return;

	/* draw status first so it can be overdrawn by tags later */
	if (m == selmon) { /* status is only drawn on selected monitor */
		drwl_setscheme(m->drw, colors[SchemeStatus]);
		tw = statusw(m);
		m->volx0 = m->volx1 = m->btx0 = m->btx1 = m->sshx0 = m->sshx1 = m->guardx0 = m->guardx1 = m->wifix0 = m->wifix1 = m->notex0 = m->notex1 = m->padx0 = m->padx1 = m->fanx0 = m->fanx1 = m->quietx0 = m->quietx1 = m->clockx0 = m->clockx1 = m->nlaunch = m->ntray = 0;
		drwl_rect(m->drw, m->b.width - tw, 0, tw, m->b.height, 1, 1);
		drawstext(m, m->b.width - tw, stext);
	}

	wl_list_for_each(c, &clients, link) {
		if (c->mon != m)
			continue;
		occ |= c->tags;
		if (c->isurgent)
			urg |= c->tags;
	}
	c = focustop(m);
	drwl_setscheme(m->drw, colors[SchemeNorm]);
	drwl_rect(m->drw, 0, 0, MENUW(m), m->b.height, 1, 1);
	drawlogo(m);
	x = MENUW(m);
	drwl_setscheme(m->drw, colors[SchemeNorm]);
	drwl_rect(m->drw, x, 0, m->lrpad / 2, m->b.height, 1, 1);
	x += m->lrpad / 2;
	{
		int tagw = 0;
		for (i = 0; i < NTAGS; i++)
			tagw += TAGW(m, tags[i]);
		drwl_rect(m->drw, x, 0, tagw, m->b.height, 1, 1);
		tagscheme[ColFg] = colors[SchemeNorm][ColFg];
		tagscheme[ColBg] = colors[SchemeNorm][ColBg];
		tagscheme[ColBorder] = colors[SchemeNorm][ColBorder];
		if (graytags && !onetag) {
			drawtagpill(m, x, tagw);
			tagscheme[ColBg] = 0;
		}
	}
	for (i = 0; i < NTAGS; i++) {
		w = TAGW(m, tags[i]);
		if (m->tagset[m->seltags] & 1 << i && !(urg & 1 << i)) {
			drawroundtag(m, x, w, tags[i]);
			x += w;
			continue;
		}
		drwl_setscheme(m->drw, m->tagset[m->seltags] & 1 << i ? colors[SchemeSel]
			: urg & 1 << i ? colors[SchemeNorm] : tagscheme);
		drwl_text(m->drw, x, 0, w, m->b.height, (w - (int)drwl_font_getwidth(m->drw, tags[i])) / 2, tags[i], urg & 1 << i);
		if (occ & 1 << i)
			drwl_rect(m->drw, lowdpi(m) ? x + (w - (int)drwl_font_getwidth(m->drw, tags[i])) / 2 - boxw : x + boxs, boxy, boxw, boxw,
				m == selmon && c && c->tags & 1 << i,
				urg & 1 << i);
		x += w;
	}
	w = LAYOUTW(m);
	drawlayout(m, x, w);
	x += w;

	if ((w = m->b.width - tw - x) > m->b.height) {
		if (notice[0]) {
			int nw = TEXTW(m, notice);
			if (nw - m->lrpad / 2 > w) {
				m->notex0 = x;
				m->notex1 = x + w;
			}
			drwl_setscheme(m->drw, colors[SchemeNorm]);
			drwl_text(m->drw, x, 0, w, m->b.height, nw < w ? (w - nw) / 2 + m->lrpad / 2 : m->lrpad / 2, notice, 0);
		} else {
			drawtasks(m, x, w);
		}
	} else {
		m->ntasks = 0;
	}

	drwl_setscheme(m->drw, colors[SchemeSel]);
	drwl_rect(m->drw, 0, m->b.height - 1, m->b.width, 1, 1, 1);
	if (m->b.top)
		memcpy(buf->data, buf->data + m->b.width, (size_t)m->b.width * 4);

	wlr_scene_buffer_set_dest_size(m->scene_buffer,
		m->b.real_width, m->b.real_height);
	wlr_scene_node_set_position(&m->scene_buffer->node, m->m.x,
		m->m.y + (topbar ? 0 : m->m.height - m->b.real_height));
	wlr_scene_buffer_set_buffer(m->scene_buffer, &buf->base);
	wlr_buffer_unlock(&buf->base);
}

void
drawlayout(Monitor *m, int x, int w)
{
	int s = m->b.height * 9 / 16, ix = x + (w - s) / 2, iy = (m->b.height - s) / 2;
	int t = MAX(2, s / 5), ws = s * 2 / 3, hw = (s - 1) / 2, n = 2;
	int win[4][4] = {{ix, iy, ws, ws}, {ix + s - ws, iy + s - ws, ws, ws}};

	drwl_setscheme(m->drw, colors[SchemeNorm]);
	drwl_rect(m->drw, x, 0, w, m->b.height, 1, 1);
	if (m->lt[m->sellt]->arrange) {
		n = 4;
		t = MAX(1, hw / 3);
		for (int i = 0; i < 4; i++) {
			win[i][0] = ix + (i % 2) * (s - hw);
			win[i][1] = iy + (i / 2) * (s - hw);
			win[i][2] = win[i][3] = hw;
		}
	}
	for (int i = 0; i < n; i++) {
		drwl_rect(m->drw, win[i][0], win[i][1], win[i][2], win[i][3], 1, 1);
		drwl_rect(m->drw, win[i][0], win[i][1], win[i][2], win[i][3], 0, 0);
		drwl_rect(m->drw, win[i][0], win[i][1], win[i][2], t, 1, 0);
	}
}

static void
fittext(Monitor *m, const char *text, int maxw, char *out, size_t size)
{
	size_t lo = 0, hi = strlen(text);
	if (hi > size - 4)
		hi = size - 4;
	while (hi > 0 && (text[hi] & 0xc0) == 0x80)
		hi--;
	while (lo < hi) {
		size_t mid = (lo + hi + 1) / 2;
		while (mid > lo && (text[mid] & 0xc0) == 0x80)
			mid--;
		snprintf(out, size, "%.*s…", (int)mid, text);
		if (mid > lo && (int)drwl_font_getwidth(m->drw, out) <= maxw) {
			lo = mid;
		} else {
			hi = mid > lo ? mid - 1 : lo;
			while (hi > lo && (text[hi] & 0xc0) == 0x80)
				hi--;
		}
	}
	while (lo > 0 && text[lo - 1] == ' ')
		lo--;
	snprintf(out, size, "%.*s…", (int)lo, text);
}

void
drawtasks(Monitor *m, int x, int w)
{
	Client *t, *sel = focustop(m);
	int n = 0, bw, total = 0, bws[32], gap = 3, pad = m->b.height / 8 + 1, bh = m->b.height - 2 * pad - 1;

	drwl_setscheme(m->drw, colors[SchemeNorm]);
	drwl_rect(m->drw, x, 0, w, m->b.height, 1, 1);
	m->titlex0 = m->titlex1 = 0;
	if (sel && sel->isminimized)
		sel = NULL;
	wl_list_for_each_reverse(t, &clients, link)
		if (t != sel && t->mon == m && (t->tags & m->tagset[m->seltags]) && n < (int)LENGTH(m->tasks))
			m->tasks[n++] = t;
	m->ntasks = n;
	if (sel)
		w -= m->b.height * 3;
	for (int i = 0; i < n; i++)
		total += bws[i] = MIN(m->b.height * 9, MAX(m->b.height * 2, TEXTW(m, client_get_title(m->tasks[i])) + gap));
	if (n && total > w - gap)
		for (int i = 0; i < n; i++)
			bws[i] = MIN((w - gap) / n, m->b.height * 9);
	if (sel)
		w += m->b.height * 3;
	m->taskx[0] = x + gap;
	for (int i = 0; i < n; i++) {
		int bx;
		t = m->tasks[i];
		bw = bws[i];
		bx = m->taskx[i];
		m->taskx[i + 1] = bx + bw;
		drwl_setscheme(m->drw, colors[m->taskhover == i + 1 ? SchemeTaskHover
			: t->isminimized ? SchemeTaskMin : SchemeTask]);
		drwl_text(m->drw, bx, pad, bw - gap, bh, m->lrpad / 2, client_get_title(t), 0);
		drwl_setscheme(m->drw, colors[SchemeNorm]);
		drwl_rect(m->drw, bx, pad, 1, 1, 1, 1);
		drwl_rect(m->drw, bx + bw - gap - 1, pad, 1, 1, 1, 1);
		drwl_rect(m->drw, bx, pad + bh - 1, 1, 1, 1, 1);
		drwl_rect(m->drw, bx + bw - gap - 1, pad + bh - 1, 1, 1, 1, 1);
	}
	if (sel && x + w - m->taskx[n] > m->b.height * 3) {
		const char *title = client_get_title(sel);
		char shown[256];
		int aw = x + w - m->taskx[n] - 2 * gap, tw = drwl_font_getwidth(m->drw, title);
		int r = bh / 3, margin = MAX(r, m->lrpad), pw;
		if (tw > MIN(aw, m->b.height * 20) - 2 * margin) {
			fittext(m, title, MIN(aw, m->b.height * 20) - 2 * margin, shown, sizeof(shown));
			title = shown;
			tw = drwl_font_getwidth(m->drw, title);
		}
		pw = MIN(tw + 2 * margin, MIN(aw, m->b.height * 20));
		int px = m->taskx[n] + gap + (aw - pw) / 2;
		drawpill(m, px, pad, pw, m->b.height - 1 - pad, r);
		m->titlex0 = px;
		m->titlex1 = px + pw;
		drwl_setscheme(m->drw, colors[SchemeSel]);
		drwl_text(m->drw, px + margin, pad, pw - 2 * margin, bh, tw < pw - 2 * margin ? (pw - 2 * margin - tw) / 2 : 0, title, 0);
	}
}

static uint32_t
blendcolor(uint32_t a, uint32_t b, int cov)
{
	uint32_t out = 0;
	for (int s = 0; s < 32; s += 8)
		out |= ((((a >> s) & 0xff) * (16 - cov) + ((b >> s) & 0xff) * cov) / 16) << s;
	return out;
}

void
drawpill(Monitor *m, int x, int y, int w, int h, int r)
{
	pixman_color_t clr = convert_color(colors[SchemeSel][ColBg]);

	r = MAX(0, MIN(r, MIN(w / 2, h)));
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, m->drw->image, &clr, 2, (pixman_rectangle16_t[2]){
		{ x + r, y, w - 2 * r, r }, { x, y + r, w, h - r }});
	roundtop(m, x, y, w, r);
}

void
drawroundtag(Monitor *m, int x, int w, const char *text)
{
	uint32_t base = graytags ? tagcolor : colors[SchemeNorm][ColBg];
	uint32_t sel = graytags ? tagselcolor : colors[SchemeSel][ColBg];
	int h = m->b.height - 1, pad = MAX(2, m->b.height / 8), pd = h - 2 * pad, d = (graytags ? pd - 4 : pd) - 2;
	int tw = drwl_font_getwidth(m->drw, text), fh = m->drw->font->height;
	int sw = MIN(w, MAX(d, tw + d / 2)), sx = x + (w - sw) / 2 - !!COMPACT(m);
	double r = d / 2.0;
	pixman_color_t clr;

	for (int j = 0; j < d; j++)
		for (int i = 0; i < sw; i++) {
			int cov = 0;
			for (int sy = 0; sy < 4; sy++)
				for (int s = 0; s < 4; s++) {
					double px = i + (s + 0.5) / 4, py = j + (sy + 0.5) / 4;
					double cx = MAX(r, MIN(sw - r, px));
					cov += (px - cx) * (px - cx) + (py - r) * (py - r) <= r * r;
				}
			if (!cov)
				continue;
			clr = convert_color(blendcolor(base, sel, cov));
			pixman_image_fill_rectangles(PIXMAN_OP_SRC, m->drw->image, &clr, 1,
				&(pixman_rectangle16_t){ sx + i, pad + (graytags ? 2 : 0) + 2 + j, 1, 1 });
		}
	selscheme[ColFg] = graytags ? tagselfg : colors[SchemeSel][ColFg];
	selscheme[ColBg] = 0;
	selscheme[ColBorder] = colors[SchemeSel][ColBorder];
	drwl_setscheme(m->drw, selscheme);
	drwl_text(m->drw, x + (w - tw) / 2, (m->b.height - fh) / 2, tw, fh, 0, text, 0);
}

void
roundtop(Monitor *m, int x, int y, int w, int r)
{
	uint32_t norm = colors[SchemeNorm][ColBg], sel = colors[SchemeSel][ColBg];
	pixman_color_t clr;

	r = MAX(0, MIN(r, w / 2));
	for (int j = 0; j < r; j++)
		for (int i = 0; i < r; i++) {
			int cov = 0;
			for (int sy = 0; sy < 4; sy++)
				for (int sx = 0; sx < 4; sx++) {
					float dx = r - i - (sx + 0.5f) / 4, dy = r - j - (sy + 0.5f) / 4;
					cov += dx * dx + dy * dy <= (float)(r * r);
				}
			clr = convert_color(blendcolor(norm, sel, cov));
			pixman_image_fill_rectangles(PIXMAN_OP_SRC, m->drw->image, &clr, 2, (pixman_rectangle16_t[2]){
				{ x + i, y + j, 1, 1 }, { x + w - 1 - i, y + j, 1, 1 }});
		}
}

bool
tabacceptsinput(struct wlr_scene_buffer *buffer, double *sx, double *sy)
{
	return true;
}

int
tabbed(Client *c)
{
	return (wintabs || c->winetitle) && c->mon && !c->isfullscreen && !c->ismaximized && !client_is_unmanaged(c);
}

int
tabheight(Monitor *m)
{
	return (int)ceil((m->drw->font->height + barvpad + 2) / m->wlr_output->scale);
}

struct wlr_box
tabslot(Client *c, struct wlr_box b)
{
	int th = tabbed(c) ? tabheight(c->mon) : 0;
	b.y += th;
	b.height -= th;
	return b;
}

void
tabplace(Client *c)
{
	wlr_scene_node_set_position(&c->tab->node, MAX(0, MIN(c->taboff, c->geom.width - c->tabw)), -c->tabh);
}

static uint32_t
tabmix(uint32_t a, uint32_t b, int t, int n)
{
	uint32_t out = 0;
	if (n <= 0)
		return a;
	for (int s = 0; s < 32; s += 8)
		out |= (uint32_t)((int)(a >> s & 0xff) * (n - t) / n + (int)(b >> s & 0xff) * t / n) << s;
	return out;
}

static void
tabfill(pixman_image_t *img, uint32_t color, int x, int y, int w, int h)
{
	pixman_color_t clr = convert_color(color);
	if (w > 0 && h > 0)
		pixman_image_fill_rectangles(PIXMAN_OP_SRC, img, &clr, 1,
			&(pixman_rectangle16_t){ x, y, (uint16_t)w, (uint16_t)h });
}

static void
tabgrad(pixman_image_t *img, uint32_t top, uint32_t bottom, int x, int y, int w, int h)
{
	for (int i = 0; i < h; i++)
		tabfill(img, tabmix(top, bottom, i, h - 1), x, y + i, w, 1);
}

static void
tabbevel(pixman_image_t *img, uint32_t light, uint32_t shadow, int x, int y, int w, int h, int u)
{
	tabfill(img, light, x, y, w, u);
	tabfill(img, light, x, y, u, h);
	tabfill(img, shadow, x, y + h - u, w, u);
	tabfill(img, shadow, x + w - u, y, u, h);
}

static void
tabsquare(pixman_image_t *img, const uint32_t *p, int x, int y, int sz, int u, int down)
{
	int in = sz - 2 * u;
	tabfill(img, p[TabFrame], x, y, sz, sz);
	if (in <= 0)
		return;
	if (down) {
		tabgrad(img, p[TabShadow], p[TabBottom], x + u, y + u, in, in);
		if (in > 2 * u)
			tabbevel(img, tabmix(p[TabShadow], p[TabFrame], 1, 2), p[TabTop], x + u, y + u, in, in, u);
	} else {
		tabgrad(img, p[TabLight], p[TabBottom], x + u, y + u, in, in);
		if (in > 2 * u)
			tabbevel(img, 0xffffffff, p[TabShadow], x + u, y + u, in, in, u);
	}
}

void
tabupdate(Client *c, Client *sel)
{
	Monitor *m = c->mon;
	char title[256], shown[256];
	const char *text = title;
	const uint32_t *p;
	int scheme, maxw, tw, bw, bh, pad, u, gap, bs, by, fixed, avail, zx;
	double s;
	WallBuffer *b;
	Drwl d = { 0 };

	if (!wintabs && !c->winetitle && c->tab) {
		wlr_scene_node_destroy(&c->tab->node);
		c->tab = NULL;
		c->tabtitle[0] = '\0';
	}
	if (!tabbed(c)) {
		if (c->tab)
			wlr_scene_node_set_enabled(&c->tab->node, 0);
		return;
	}
	s = m->wlr_output->scale;
	scheme = c->isurgent ? SchemeUrg : c == sel ? SchemeSel : SchemeNorm;
	maxw = MAX(1, (int)(c->geom.width * s));
	snprintf(title, sizeof(title), "%s", client_get_title(c));
	if (!c->tab || scheme != c->tabscheme || (float)s != c->tabscale || m->drw->font != c->tabfont
			|| tabheight(m) != c->tabh || strcmp(title, c->tabtitle) || MIN(maxw, c->tabnat) != c->tabbw
			|| c->tabpress != c->tabpressed) {
		p = tabcolors[scheme];
		c->tabh = tabheight(m);
		bh = MAX(1, (int)(c->tabh * s + 0.5));
		u = MAX(1, (int)(s + 0.5));
		bs = MAX(3 * u, (bh - u) * 3 / 5);
		gap = MAX(u, (bh - u - bs) / 2);
		by = u + (bh - u - bs) / 2;
		pad = m->lrpad / 2;
		tw = drwl_font_getwidth(m->drw, title);
		fixed = 2 * u + 2 * gap + 2 * bs + 2 * pad;
		c->tabnat = fixed + tw;
		bw = MIN(maxw, c->tabnat);
		avail = MAX(0, bw - fixed);
		if (tw > avail) {
			fittext(m, title, avail, shown, sizeof(shown));
			text = shown;
		}
		zx = bw - u - gap - bs;
		if (zx < u + gap + bs + u)
			zx = -1;
		b = wallbuffer(bw, bh, 0);
		tabgrad(b->image, p[TabTop], p[TabBottom], 0, 0, bw, bh);
		tabfill(b->image, p[TabLight], u, u, bw - 2 * u, u);
		tabfill(b->image, p[TabLight], u, u, u, bh - u);
		tabfill(b->image, p[TabShadow], bw - 2 * u, u, u, bh - u);
		tabfill(b->image, p[TabFrame], 0, 0, bw, u);
		tabfill(b->image, p[TabFrame], 0, 0, u, bh);
		tabfill(b->image, p[TabFrame], bw - u, 0, u, bh);
		tabsquare(b->image, p, u + gap, by, bs, u, c->tabpress == 1);
		if (zx >= 0) {
			int big = MAX(2 * u + 1, bs * 3 / 4), small = MAX(2 * u + 1, bs / 2);
			tabsquare(b->image, p, zx + bs - big, by + bs - big, big, u, c->tabpress == 2);
			tabsquare(b->image, p, zx, by, small, u, c->tabpress == 2);
		}
		if (avail > 0) {
			d.font = m->drw->font;
			drwl_setimage(&d, b->image);
			drwl_setscheme(&d, (uint32_t[3]){ p[TabText], 0, 0 });
			drwl_text(&d, u + gap + bs + pad, u, (unsigned int)avail, (unsigned int)MAX(1, bh - u), 0, text, 0);
		}
		if (!c->tab) {
			c->tab = wlr_scene_buffer_create(c->scene, &b->base);
			if (c->tab) {
				c->tab->point_accepts_input = tabacceptsinput;
				c->tab->node.data = c;
				wlr_scene_node_lower_to_bottom(&c->tab->node);
			}
		} else {
			wlr_scene_buffer_set_buffer(c->tab, &b->base);
		}
		wlr_buffer_drop(&b->base);
		if (!c->tab)
			return;
		c->tabw = (int)(bw / s + 0.5);
		wlr_scene_buffer_set_dest_size(c->tab, c->tabw, c->tabh);
		c->tabscheme = scheme;
		c->tabbw = bw;
		c->tabscale = (float)s;
		c->tabfont = m->drw->font;
		c->tabpressed = c->tabpress;
		c->tabclosex = u + gap + bs + pad / 2;
		c->tabzoomx = zx >= 0 ? zx - pad / 2 : bw + 1;
		snprintf(c->tabtitle, sizeof(c->tabtitle), "%s", title);
	}
	wlr_scene_node_set_enabled(&c->tab->node, 1);
	tabplace(c);
}

int
tabhitbox(Client *c)
{
	int lx, ly;
	double x, y;

	if (!c->tab || !c->tab->node.enabled || !wlr_scene_node_coords(&c->tab->node, &lx, &ly))
		return 0;
	x = (cursor->x - lx) * c->tabscale;
	y = cursor->y - ly;
	if (y < 0 || y >= c->tabh || x < 0 || x >= c->tabbw)
		return 0;
	return x < c->tabclosex ? 1 : x >= c->tabzoomx ? 2 : 0;
}

void
selborder(Client *c)
{
	client_set_border_color(c, (float[])COLOR((wintabs ? tabcolors[SchemeSel][TabBorder] : colors[SchemeSel][ColBorder])));
}

void
tabsupdate(void)
{
	Client *c, *sel = focustop(selmon);
	wl_list_for_each(c, &clients, link)
		tabupdate(c, sel);
}

void
settabs(int on)
{
	Client *c;
	Monitor *m;

	if (!on == !wintabs)
		return;
	wintabs = on;
	wl_list_for_each(c, &clients, link) {
		struct wlr_box *g = c->isfullscreen ? &c->prev : &c->geom;
		int th;
		if (!c->mon || client_is_unmanaged(c))
			continue;
		th = on ? tabheight(c->mon) : -tabheight(c->mon);
		if (c->ismaximized && !c->isfullscreen) {
			resize(c, tabslot(c, c->mon->w), 0);
			continue;
		}
		if (c->issnapped && !c->winetitle) {
			g->y += th;
			g->height -= th;
		}
		if (!c->isfullscreen && (c->isfloating || !c->mon->lt[c->mon->sellt]->arrange))
			resize(c, c->geom, 0);
	}
	if ((c = focustop(selmon)) && !c->isurgent && c->border[0])
		selborder(c);
	wl_list_for_each(m, &mons, link)
		arrange(m);
	drawbars();
}

Client *
borderat(double x, double y)
{
	Client *c;
	struct wlr_box g;
	int slack = 3;
	wl_list_for_each(c, &fstack, flink) {
		if (!c->mon || !VISIBLEON(c, c->mon) || c->bw <= 0 || c->isfullscreen || client_is_unmanaged(c))
			continue;
		g = c->geom;
		if (x < g.x - slack || x >= g.x + g.width + slack || y < g.y - slack || y >= g.y + g.height + slack)
			continue;
		if (x >= g.x + (int)c->bw && x < g.x + g.width - (int)c->bw
				&& y >= g.y + (int)c->bw && y < g.y + g.height - (int)c->bw)
			return NULL;
		return c;
	}
	return NULL;
}

void
toggletabs(const Arg *arg)
{
	settabs(!wintabs);
}

void
tabpress(const Arg *arg)
{
	Client *c = (Client *)arg->v;
	long long now = nowms();

	if (!c)
		return;
	tabdrag.c = c;
	tabdrag.x = cursor->x;
	tabdrag.y = cursor->y;
	tabdrag.slide = 0;
	if ((tabdrag.box = tabhitbox(c))) {
		tabdrag.last = NULL;
		c->tabpress = tabdrag.box;
		tabupdate(c, focustop(selmon));
		return;
	}
	if (c == tabdrag.last && now - tabdrag.lastms < 400) {
		tabdrag.last = NULL;
		tabdrag.c = NULL;
		taskmaximize(arg);
		return;
	}
	tabdrag.last = c;
	tabdrag.lastms = now;
}

void
tabrelease(void)
{
	Client *c = tabdrag.c;
	int box = tabdrag.box, hit;

	tabdrag.box = 0;
	if (!c || !box)
		return;
	hit = tabhitbox(c) == box;
	c->tabpress = 0;
	tabupdate(c, focustop(selmon));
	if (hit && box == 1)
		taskclose(&(Arg){ .v = c });
	else if (hit)
		taskmaximize(&(Arg){ .v = c });
}

void
tabslide(const Arg *arg)
{
	Client *c = (Client *)arg->v;

	if (!c || !c->tab)
		return;
	tabdrag.last = NULL;
	tabdrag.c = c;
	tabdrag.x = cursor->x;
	tabdrag.y = cursor->y;
	tabdrag.slide = 1;
	tabdrag.box = 0;
	tabdrag.off = MAX(0, MIN(c->taboff, c->geom.width - c->tabw));
}

void
drawbars(void)
{
	Monitor *m = NULL;

	wl_list_for_each(m, &mons, link)
		drawbar(m);
	tabsupdate();
}

void
focusclient(Client *c, int lift)
{
	struct wlr_surface *old = seat->keyboard_state.focused_surface;
	int unused_lx, unused_ly, old_client_type;
	Client *old_c = NULL;
	LayerSurface *old_l = NULL;

	if (locked)
		return;

	/* Raise client in stacking order if requested */
	if (c && lift)
		wlr_scene_node_raise_to_top(&c->scene->node);

	if (c && client_surface(c) == old)
		return;

	if ((old_client_type = toplevel_from_wlr_surface(old, &old_c, &old_l)) == XDGShell) {
		struct wlr_xdg_popup *popup, *tmp;
		wl_list_for_each_safe(popup, tmp, &old_c->surface.xdg->popups, link)
			wlr_xdg_popup_destroy(popup);
	}

	if (old_c && old_c == exclusive_focus && client_wants_focus(old_c))
		exclusive_focus = NULL;

	/* Put the new client atop the focus stack and select its monitor */
	if (c && !client_is_unmanaged(c)) {
		wl_list_remove(&c->flink);
		wl_list_insert(&fstack, &c->flink);
		selmon = c->mon;
		c->isurgent = 0;

		/* Don't change border color if there is an exclusive focus or we are
		 * handling a drag operation */
		if (!exclusive_focus && !seat->drag)
			selborder(c);
	}

	/* If an overlay is focused, don't focus or activate the client,
	 * but only update its position in fstack to render its border with its color
	 * and focus it after the overlay is closed. */
	if (old && (!c || client_surface(c) != old)
			&& old_client_type == LayerShell && wlr_scene_node_coords(
				&old_l->scene->node, &unused_lx, &unused_ly)
			&& old_l->layer_surface->current.layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP
			&& old_l->layer_surface->current.keyboard_interactive == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE)
		return;

	if (focused_client && focused_client != c && !(c && client_is_unmanaged(c))) {
		struct wlr_surface *s = client_surface(focused_client);
		if (c)
			client_set_border_color(focused_client, (float[])COLOR(colors[SchemeNorm][ColBorder]));
		if (s && s->mapped)
			client_activate_surface(s, 0);
		focused_client = NULL;
	}
	drawbars();

	if (!c) {
		/* With no client, all we have left is to clear focus */
		input_method_relay_set_focus(input_method_relay, NULL);
		wlr_seat_keyboard_notify_clear_focus(seat);
		notefocus();
		return;
	}

	/* Change cursor surface */
	motionnotify(0, NULL, 0, 0, 0, 0);

	input_method_relay_set_focus(input_method_relay, client_surface(c));

	/* Have a client, so focus its top-level wlr_surface */
	client_notify_enter(client_surface(c), seatkeyboard());

	/* Activate the new client */
	client_activate_surface(client_surface(c), 1);

	if (!client_is_unmanaged(c))
		focused_client = c;
	notefocus();
}

void
focusmon(const Arg *arg)
{
	int i = 0, nmons = wl_list_length(&mons);
	if (nmons) {
		do /* don't switch to disabled mons */
			selmon = dirtomon(arg->i);
		while (!selmon->wlr_output->enabled && i++ < nmons);
	}
	focusclient(focustop(selmon), 1);
}

static void
minimizeclient(Client *c)
{
	if (!c || c->isminimized)
		return;
	c->wasfullscreen = c->isfullscreen;
	if (c->isfullscreen)
		setfullscreen(c, 0);
	c->isminimized = 1;
}

static void
restoreclient(Client *c)
{
	if (!c->isminimized)
		return;
	c->isminimized = c->desktophidden = 0;
	if (c->wasfullscreen) {
		c->wasfullscreen = 0;
		setfullscreen(c, 1);
	}
}

void
altab(const Arg *arg)
{
	Client *c, *sel = focustop(selmon), *next = NULL, *only = NULL;
	int n = 0;

	if (!selmon)
		return;
	wl_list_for_each(c, &clients, link) {
		if (c->mon == selmon && (c->tags & selmon->tagset[selmon->seltags])) {
			only = c;
			n++;
		}
	}
	if (!n)
		return;
	if (n == 1) {
		if (!only->isminimized) {
			if (handheld > 0)
				return;
			only->isminimized = 1;
			arrange(selmon);
			focusclient(NULL, 0);
			return;
		}
		next = only;
	} else if (!sel) {
		wl_list_for_each(c, &clients, link) {
			if (c->mon == selmon && (c->tags & selmon->tagset[selmon->seltags])) {
				next = c;
				break;
			}
		}
	} else if (arg->i > 0) {
		wl_list_for_each(c, &sel->link, link) {
			if (&c->link == &clients)
				continue;
			if (c->mon == selmon && (c->tags & selmon->tagset[selmon->seltags])) {
				next = c;
				break;
			}
		}
	} else {
		wl_list_for_each_reverse(c, &sel->link, link) {
			if (&c->link == &clients)
				continue;
			if (c->mon == selmon && (c->tags & selmon->tagset[selmon->seltags])) {
				next = c;
				break;
			}
		}
	}
	if (!next)
		return;
	if (sel && sel != next && sel->isfullscreen && !client_has_children(sel)) {
		setfullscreen(sel, 0);
		sel->wasfullscreen = 1;
	}
	if (next->isminimized) {
		restoreclient(next);
		arrange(selmon);
	}
	focusclient(next, 1);
	if (next->wasfullscreen) {
		next->wasfullscreen = 0;
		setfullscreen(next, 1);
	}
	if (!next->isfullscreen && next->scene->node.parent != layers[LyrFS]) {
		wlr_scene_node_reparent(&next->scene->node, layers[LyrFloat]);
		wlr_scene_node_raise_to_top(&next->scene->node);
	}
}

void
minimize(const Arg *arg)
{
	Client *c = focustop(selmon);
	if (!c)
		return;
	minimizeclient(c);
	arrange(selmon);
	focusclient(focustop(selmon), 1);
	drawbars();
}

void
showdesktop(const Arg *arg)
{
	Client *c;
	int shown = 0;
	if (!selmon)
		return;
	wl_list_for_each(c, &clients, link)
		if (c->mon == selmon && (c->tags & selmon->tagset[selmon->seltags]) && !c->isminimized)
			shown = 1;
	wl_list_for_each(c, &clients, link) {
		if (c->mon != selmon || !(c->tags & selmon->tagset[selmon->seltags]))
			continue;
		if (shown && !c->isminimized) {
			minimizeclient(c);
			c->desktophidden = 1;
		} else if (!shown && c->desktophidden) {
			restoreclient(c);
		}
	}
	arrange(selmon);
	focusclient(focustop(selmon), 1);
	drawbars();
}

void
taskclick(const Arg *arg)
{
	Client *c, *t = NULL;
	wl_list_for_each(c, &clients, link)
		if (c == arg->v)
			t = c;
	if (!t)
		return;
	if (t == focustop(t->mon) && !t->isminimized) {
		minimizeclient(t);
		arrange(t->mon);
		focusclient(focustop(selmon), 1);
		drawbars();
		return;
	}
	restoreclient(t);
	selmon = t->mon;
	arrange(t->mon);
	focusclient(t, 1);
	if (!t->isfullscreen && t->scene->node.parent != layers[LyrFS]) {
		wlr_scene_node_reparent(&t->scene->node, layers[LyrFloat]);
		wlr_scene_node_raise_to_top(&t->scene->node);
	}
	drawbars();
}

void
taskclose(const Arg *arg)
{
	Client *c;
	wl_list_for_each(c, &clients, link)
		if (c == arg->v) {
			killclient(arg);
			return;
		}
}

void
taskmaximize(const Arg *arg)
{
	Client *c, *t = NULL;
	wl_list_for_each(c, &clients, link)
		if (c == arg->v)
			t = c;
	if (!t || t->isfullscreen)
		return;
	if (t->isminimized) {
		restoreclient(t);
		arrange(t->mon);
	}
	selmon = t->mon;
	setmaximized(t, !t->ismaximized);
	focusclient(t, 1);
	if (!t->isfullscreen)
		wlr_scene_node_raise_to_top(&t->scene->node);
	drawbars();
}

static int
samemaxsize(Client *c)
{
	struct wlr_box b = tabslot(c, c->mon->w);
	struct wlr_box min = {0}, max = {0};
	int bw = 2 * (int)c->bw;
	client_get_size_hints(c, &max, &min);
	b.width = MAX(min.width + bw, b.width);
	b.height = MAX(min.height + bw, b.height);
	if (max.width > 0 && bw <= INT_MAX - max.width)
		b.width = MIN(max.width + bw, b.width);
	if (max.height > 0 && bw <= INT_MAX - max.height)
		b.height = MIN(max.height + bw, b.height);
	return b.width == c->geom.width && b.height == c->geom.height;
}

static void
setmaximized(Client *c, int maximized)
{
	if (!c->mon || c->isfullscreen || client_is_unmanaged(c) || !maximized == !c->ismaximized)
		return;
	if (maximized && samemaxsize(c)) {
#ifdef XWAYLAND
		if (client_is_x11(c))
			return;
#endif
		if (c->surface.xdg->initialized)
			wlr_xdg_surface_schedule_configure(c->surface.xdg);
		return;
	}
	if (maximized) {
		if (!c->issnapped)
			c->presnap = c->geom;
		c->maxfloating = c->isfloating;
		c->issnapped = c->ismaximized = 1;
		setfloating(c, 1);
		resize(c, tabslot(c, c->mon->w), 0);
		wlr_scene_node_raise_to_top(&c->scene->node);
	} else {
		struct wlr_box b = c->presnap;
		if (b.width <= 0 || b.height <= 0) {
			b.width = c->mon->w.width * 3 / 4;
			b.height = c->mon->w.height * 3 / 4;
			b.x = c->mon->w.x + (c->mon->w.width - b.width) / 2;
			b.y = c->mon->w.y + (c->mon->w.height - b.height) / 2;
		}
		c->issnapped = c->ismaximized = 0;
		resize(c, b, 0);
		setfloating(c, c->maxfloating);
	}
	client_set_maximized(c, maximized);
}

void
client_set_maximized(Client *c, int maximized)
{
#ifdef XWAYLAND
	if (client_is_x11(c)) {
		wlr_xwayland_surface_set_maximized(c->surface.xwayland, maximized, maximized);
		drawbars();
		return;
	}
#endif
	wlr_xdg_toplevel_set_maximized(c->surface.xdg->toplevel, maximized);
	drawbars();
}

void
taskhover(void)
{
	Monitor *m;
	int hover, cx;

	wl_list_for_each(m, &mons, link) {
		hover = 0;
		if (m->scene_buffer->node.enabled && cursor->x >= m->m.x && cursor->x < m->m.x + m->m.width
				&& cursor->y >= m->m.y + (topbar ? 0 : m->m.height - m->b.real_height)
				&& cursor->y < m->m.y + (topbar ? m->b.real_height : m->m.height)) {
			cx = (int)((cursor->x - m->m.x) * m->wlr_output->scale);
			for (int i = 0; i < m->ntasks; i++)
				if (cx >= m->taskx[i] && cx < m->taskx[i + 1])
					hover = i + 1;
		}
		if (hover != m->taskhover) {
			m->taskhover = hover;
			drawbar(m);
		}
	}
	shakeupdate();
	tipupdate();
}

void
togglelayout(const Arg *arg)
{
	const Layout *l = selmon->lt[selmon->sellt];
	size_t i;
	for (i = 0; i < LENGTH(layouts) && !layouts[i].arrange == !l->arrange; i++);
	if (i < LENGTH(layouts))
		setlayout(&(Arg){.v = &layouts[i]});
}

void
focusstack(const Arg *arg)
{
	/* Focus the next or previous client (in tiling order) on selmon */
	Client *c, *sel = focustop(selmon);
	if (!sel || (sel->isfullscreen && !client_has_children(sel)))
		return;
	if (arg->i > 0) {
		wl_list_for_each(c, &sel->link, link) {
			if (&c->link == &clients)
				continue; /* wrap past the sentinel node */
			if (VISIBLEON(c, selmon))
				break; /* found it */
		}
	} else {
		wl_list_for_each_reverse(c, &sel->link, link) {
			if (&c->link == &clients)
				continue; /* wrap past the sentinel node */
			if (VISIBLEON(c, selmon))
				break; /* found it */
		}
	}
	/* If only one client is visible on selmon, then c == sel */
	focusclient(c, 1);
}

/* We probably should change the name of this: it sounds like it
 * will focus the topmost client of this mon, when actually will
 * only return that client */
Client *
focustop(Monitor *m)
{
	Client *c;
	wl_list_for_each(c, &fstack, flink) {
		if (VISIBLEON(c, m))
			return c;
	}
	return NULL;
}

void
fullscreennotify(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, fullscreen);
	int fullscreen = client_wants_fullscreen(c);
	if (fullscreen == c->isfullscreen || gamelocked(c)) {
		client_set_fullscreen(c, c->isfullscreen);
		return;
	}
	setfullscreen(c, fullscreen);
}

void
gpureset(struct wl_listener *listener, void *data)
{
	struct wlr_renderer *old_drw = drw;
	struct wlr_allocator *old_alloc = alloc;
	struct Monitor *m;
	if (!(drw = wlr_renderer_autocreate(backend)))
		die("couldn't recreate renderer");
	gpuprobe();

	if (!(alloc = wlr_allocator_autocreate(backend, drw)))
		die("couldn't recreate allocator");

	wl_list_remove(&gpu_reset.link);
	wl_signal_add(&drw->events.lost, &gpu_reset);

	wlr_compositor_set_renderer(compositor, drw);

	wl_list_for_each(m, &mons, link) {
		wlr_output_init_render(m->wlr_output, alloc, drw);
	}

	wlr_allocator_destroy(old_alloc);
	wlr_renderer_destroy(old_drw);
}

void
setfilter(struct wlr_scene_buffer *buffer, int sx, int sy, void *data)
{
	wlr_scene_buffer_set_filter_mode(buffer, *(enum wlr_scale_filter_mode *)data);
}

int
reloadkeymap(int signo, void *data)
{
	char line[256];
	struct xkb_rule_names names;
	struct xkb_context *context;
	struct xkb_keymap *keymap;

	if (!kb_group)
		return 0;
	confkeymap(&names, line, sizeof(line));
	context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if ((keymap = xkb_keymap_new_from_names(context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS))) {
		exportkeymap(&names);
		MemberKb *m;
		xkb_mod_mask_t locked = kb_group->wlr_group->keyboard.modifiers.locked;
		wl_list_for_each(m, &memberkbs, link) {
			wlr_keyboard_set_keymap(m->keyboard, keymap);
			setlocked(m->keyboard, locked);
		}
		wlr_keyboard_set_keymap(&kb_group->wlr_group->keyboard, keymap);
		setlocked(&kb_group->wlr_group->keyboard, locked);
		xkb_keymap_unref(keymap);
	}
	xkb_context_unref(context);
	return 0;
}

void
destroymemberkb(struct wl_listener *listener, void *data)
{
	MemberKb *m = wl_container_of(listener, m, destroy);
	wl_list_remove(&m->link);
	wl_list_remove(&m->destroy.link);
	wl_list_remove(&m->key.link);
	free(m);
	if (lastinput == 1 && !kbletters())
		inputseen(0);
	else
		handheldupdate();
	onetagcheck();
}

static void
memberkey(struct wl_listener *listener, void *data)
{
	MemberKb *m = wl_container_of(listener, m, key);
	struct wlr_keyboard_key_event *event = data;
	if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED && event->keycode < KEY_MUTE)
		inputseen(hasletters(m) ? 1 : 2);
}

void
unblocksignals(void)
{
	sigset_t set;
	sigemptyset(&set);
	sigprocmask(SIG_SETMASK, &set, NULL);
}

void
handlesig(int signo)
{
	if (signo == SIGCHLD) {
		pid_t pid;
		while ((pid = waitpid(-1, NULL, WNOHANG)) > 0)
			if (oneprogram && pid == child_pid) {
				child_pid = -1;
				quit(NULL);
			}
	} else if (signo == SIGINT || signo == SIGTERM)
		quit(NULL);
}

void
incnmaster(const Arg *arg)
{
	if (!arg || !selmon)
		return;
	selmon->nmaster = MAX(selmon->nmaster + arg->i, 0);
	arrange(selmon);
}

void
inputdevice(struct wl_listener *listener, void *data)
{
	/* This event is raised by the backend when a new input device becomes
	 * available. */
	struct wlr_input_device *device = data;
	uint32_t caps;

	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		createkeyboard(wlr_keyboard_from_input_device(device));
		break;
	case WLR_INPUT_DEVICE_POINTER:
		createpointer(wlr_pointer_from_input_device(device));
		break;
	default:
		/* TODO handle other input device types */
		break;
	}

	/* We need to let the wlr_seat know what our capabilities are, which is
	 * communiciated to the client. In dwl we always have a cursor, even if
	 * there are no pointer devices, so we always include that capability. */
	/* TODO do we actually require a cursor? */
	caps = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&kb_group->wlr_group->devices))
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	wlr_seat_set_capabilities(seat, caps);
}

const Key *
keybinding(uint32_t mods, xkb_keysym_t sym)
{
	/*
	 * Here we handle compositor keybindings. This is when the compositor is
	 * processing keys, rather than passing them on to the client for its own
	 * processing.
	 */
	const Key *k;
	if (confloaded) {
		for (int i = 0; i < conf.n; i++) {
			k = &conf.keys[i].key;
			if (conf.keys[i].bound && !conf.keys[i].removed && CLEANMASK(mods) == CLEANMASK(k->mod) && sym == k->keysym)
				return k;
		}
	}
	for (k = keys; k < END(keys); k++) {
		if (confloaded && k->func != quit)
			continue;
		if (CLEANMASK(mods) == CLEANMASK(k->mod) && sym == k->keysym && k->func)
			return k;
	}
	return NULL;
}

static void
keysound(xkb_keysym_t sym)
{
	static int fd = -1;
	static time_t tried;
	char c = sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter ? 'r'
		: sym == XKB_KEY_BackSpace ? 'b' : sym == XKB_KEY_space ? 's' : 'k';
	if (sym >= XKB_KEY_Shift_L && sym <= XKB_KEY_Hyper_R)
		return;
	if (fd < 0) {
		char path[256];
		const char *dir = getenv("XDG_RUNTIME_DIR");
		time_t now = time(NULL);
		if (now == tried)
			return;
		tried = now;
		snprintf(path, sizeof(path), "%s/tinyhat-keys", dir ? dir : "/tmp");
		if ((fd = open(path, O_WRONLY | O_NONBLOCK | O_CLOEXEC)) < 0)
			return;
	}
	if (write(fd, &c, 1) < 0 && errno != EAGAIN) {
		close(fd);
		fd = -1;
	}
}

void
keypress(struct wl_listener *listener, void *data)
{
	/* This event is raised when a key is pressed or released. */
	KeyboardGroup *group = wl_container_of(listener, group, key);
	struct wlr_keyboard_key_event *event = data;

	/* Translate libinput keycode -> xkbcommon */
	uint32_t keycode = event->keycode + 8;
	struct wlr_keyboard *kb = &group->wlr_group->keyboard;
	xkb_layout_index_t layout = xkb_state_key_get_layout(kb->xkb_state, keycode);
	int handled = 0;

	// Get the keysyms for level 0 (normal) and level 1 (shifted)
	// Only one keysym for each level:
	// multiple keysyms per keycode don't really exist in the real world
	for (int i = 0; i < 2; i++)
		group->keysyms[i] = keymap_get_one_sym_by_level(kb->keymap, keycode, layout, i);
	group->mods = wlr_keyboard_get_modifiers(&group->wlr_group->keyboard);

	wlr_idle_notifier_v1_notify_activity(idle_notifier, seat);

	/* On _press_ if there is no active screen locker,
	 * attempt to process a compositor keybinding. */
	if (!locked && event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		for (int i = 0; i < 2; i++) {
			const Key *key = keybinding(group->mods, group->keysyms[i]);
			if (key) {
				consumed[event->keycode] = 1;
				if ((group->mods & WLR_MODIFIER_ALT) && focused_client && iswine(focused_client)) {
					wlr_seat_set_keyboard(seat, &group->wlr_group->keyboard);
					wlr_seat_keyboard_notify_key(seat, event->time_msec, KEY_F24, WL_KEYBOARD_KEY_STATE_PRESSED);
					wlr_seat_keyboard_notify_key(seat, event->time_msec, KEY_F24, WL_KEYBOARD_KEY_STATE_RELEASED);
				}
				key->func(&key->arg);
				handled = 1;
				break;
			}
		}
		if (!handled && hk.node) {
			consumed[event->keycode] = 1;
			if (nowms() > hk.shown + 400)
				hotkeyhide();
		} else if (hk.node && nowms() > hk.shown + 2500) {
			hotkeyhide();
		} else if (!handled) {
			keysound(group->keysyms[0]);
		}
	}

	if (handled && group->wlr_group->keyboard.repeat_info.delay > 0)
		wl_event_source_timer_update(group->key_repeat_source,
				group->wlr_group->keyboard.repeat_info.delay);
	else
		wl_event_source_timer_update(group->key_repeat_source, 0);

	if (handled || input_method_keyboard_grab_forward_key(group, event))
		return;

	if (consumed[event->keycode]) {
		if (event->state == WL_KEYBOARD_KEY_STATE_RELEASED)
			consumed[event->keycode] = 0;
		return; /* Don't pass to the client the release event of a handled key-press */
	}
	if (group != kb_group)
		samenumlock(&group->wlr_group->keyboard);
	wlr_seat_set_keyboard(seat, &group->wlr_group->keyboard);
	/* Pass unhandled keycodes along to the client. */
	wlr_seat_keyboard_notify_key(seat, event->time_msec,
			event->keycode, event->state);
}

static xkb_mod_mask_t
nummod(struct wlr_keyboard *kb)
{
	xkb_mod_index_t num = kb->keymap ? xkb_keymap_mod_get_index(kb->keymap, XKB_MOD_NAME_NUM) : XKB_MOD_INVALID;
	return num != XKB_MOD_INVALID ? 1u << num : 0;
}

static int
samenumlock(struct wlr_keyboard *kb)
{
	struct wlr_keyboard *real = &kb_group->wlr_group->keyboard;
	xkb_mod_mask_t num = nummod(kb), want = real->modifiers.locked & nummod(real) ? num : 0;

	if ((kb->modifiers.locked & num) == want)
		return 0;
	setlocked(kb, (kb->modifiers.locked & ~num) | want);
	return (kb->modifiers.locked & num) == want;
}

static struct wlr_keyboard *
seatkeyboard(void)
{
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(seat);

	if (kb && kb_group && kb != &kb_group->wlr_group->keyboard)
		samenumlock(kb);
	return kb;
}

void
keypressmod(struct wl_listener *listener, void *data)
{
	/* This event is raised when a modifier key, such as shift or alt, is
	 * pressed. We simply communicate this to the client. */
	KeyboardGroup *group = wl_container_of(listener, group, modifiers);

	if (group != kb_group && samenumlock(&group->wlr_group->keyboard))
		return;

	if (input_method_keyboard_grab_forward_modifiers(group))
		return;

	wlr_seat_set_keyboard(seat, &group->wlr_group->keyboard);
	/* Send modifiers to the client. */
	wlr_seat_keyboard_notify_modifiers(seat,
			&group->wlr_group->keyboard.modifiers);
}

int
keyrepeat(void *data)
{
	KeyboardGroup *group = data;
	if (group->wlr_group->keyboard.repeat_info.rate <= 0)
		return 0;

	wl_event_source_timer_update(group->key_repeat_source,
			1000 / group->wlr_group->keyboard.repeat_info.rate);

	for (int i = 0; i < 2; i++) {
		const Key *key = keybinding(group->mods, group->keysyms[i]);
		if (key) {
			key->func(&key->arg);
			break;
		}
	}

	return 0;
}

typedef struct {
	Client *c;
	pid_t pid;
	struct wl_event_source *timer;
	int force;
} PendingKill;

static pid_t
clientpid(Client *c)
{
	pid_t pid = 0;

#ifdef XWAYLAND
	if (client_is_x11(c))
		return c->surface.xwayland->pid;
#endif
	wl_client_get_credentials(c->surface.xdg->client->client, &pid, NULL, NULL);
	return pid;
}

static int
forcekill(void *data)
{
	PendingKill *p = data;
	Client *c;
	pid_t pid;

	wl_list_for_each(c, &clients, link) {
		if (c != p->c)
			continue;
		pid = clientpid(c);
		if (pid == p->pid && p->force) {
			kill(p->pid, SIGKILL);
		} else if (pid == p->pid) {
			const char *title = client_get_title(c);
			char text[sizeof(notice)];
			snprintf(text, sizeof(text), "%.60s is still open. Alt+Shift+W closes it without saving",
					title && *title ? title : "The program");
			shownotice(text, 8000);
		}
		break;
	}
	wl_event_source_remove(p->timer);
	free(p);
	return 0;
}

void
killclient(const Arg *arg)
{
	Client *sel = arg->v ? (Client *)arg->v : focustop(selmon);
	LayerSurface *menu = arg->v ? NULL : launcher();
	PendingKill *p;
	long long now = nowms();
	int game;
	pid_t pid = 0;

	if (menu) {
		wlr_layer_surface_v1_destroy(menu->layer_surface);
		return;
	}
	if (!sel)
		return;
	client_send_close(sel);
	if (client_is_unmanaged(sel))
		return;
	if ((game = isgame(sel) || hasenv(sel, "TINYHAT_GAMES_RESULT="))) {
		const char *title = client_get_title(sel);
		char text[sizeof(notice)];
		snprintf(text, sizeof(text), "Closing %s...", title && *title ? title : "the game");
		shownotice(text, 10000);
		closingclient = sel;
	}
	pid = clientpid(sel);
	if (pid <= 1 || pid == getpid())
		return;
	if (!game && now - sel->closeasked >= 1500 && now - sel->closeasked < 20000) {
		kill(pid, SIGKILL);
		return;
	}
	if (now - sel->closeasked < 1500)
		return;
	sel->closeasked = now;
	p = ecalloc(1, sizeof(*p));
	p->c = sel;
	p->pid = pid;
	p->force = game;
	p->timer = wl_event_loop_add_timer(event_loop, forcekill, p);
	wl_event_source_timer_update(p->timer, 3000);
}

void
locksession(struct wl_listener *listener, void *data)
{
	struct wlr_session_lock_v1 *session_lock = data;
	SessionLock *lock;
	wlr_scene_node_set_enabled(&locked_bg->node, 1);
	if (cur_lock) {
		wlr_session_lock_v1_destroy(session_lock);
		return;
	}
	lock = session_lock->data = ecalloc(1, sizeof(*lock));
	focusclient(NULL, 0);

	lock->scene = wlr_scene_tree_create(layers[LyrBlock]);
	cur_lock = lock->lock = session_lock;
	locked = 1;

	LISTEN(&session_lock->events.new_surface, &lock->new_surface, createlocksurface);
	LISTEN(&session_lock->events.destroy, &lock->destroy, destroysessionlock);
	LISTEN(&session_lock->events.unlock, &lock->unlock, unlocksession);

	wlr_session_lock_v1_send_locked(session_lock);
}

void
mapnotify(struct wl_listener *listener, void *data)
{
	/* Called when the surface is mapped, or ready to display on-screen. */
	Client *p = NULL;
	Client *w, *c = wl_container_of(listener, c, map);
	Monitor *m;
	int i, toosmall = 0, askedw, askedh;

	struct wlr_ext_foreign_toplevel_handle_v1_state foreign_toplevel_state = {
		.app_id = client_get_appid(c),
		.title = client_get_title(c),
	};

	if (!strncmp(notice, "Starting ", 9) && hasenv(c, "TINYHAT_GAMES_RESULT=")) {
		notice[0] = '\0';
		drawbars();
	}

	/* Create scene tree for this client and its border */
	c->scene = client_surface(c)->data = wlr_scene_tree_create(layers[LyrTile]);
	/* Enabled later by a call to arrange() */
	wlr_scene_node_set_enabled(&c->scene->node, client_is_unmanaged(c));
	c->scene_surface = c->type == XDGShell
			? wlr_scene_xdg_surface_create(c->scene, c->surface.xdg)
			: wlr_scene_subsurface_tree_create(c->scene, client_surface(c));
	c->scene->node.data = c->scene_surface->node.data = c;

	client_get_geometry(c, &c->geom);

	/* Handle unmanaged clients first so we can return prior create borders */
	if (client_is_unmanaged(c)) {
		/* Unmanaged clients always are floating */
		wlr_scene_node_reparent(&c->scene->node, layers[LyrUnmanaged]);
		wlr_scene_node_set_position(&c->scene->node, c->geom.x, c->geom.y);
		if (client_wants_focus(c)) {
			focusclient(c, 1);
			exclusive_focus = c;
		}
		goto unset_fullscreen;
	}

	for (i = 0; i < 4; i++) {
		c->border[i] = wlr_scene_rect_create(c->scene, 0, 0,
			(float[])COLOR(colors[c->isurgent ? SchemeUrg : SchemeNorm][ColBorder]));
		c->border[i]->node.data = c;
	}

	/* Initialize client geometry with room for border */
	c->geom.width += 2 * c->bw;
	c->geom.height += 2 * c->bw;

	/* Insert this client into client lists. */
	wl_list_insert(&clients, &c->link);
	wl_list_insert(&fstack, &c->flink);

	c->foreign_toplevel_handle = wlr_ext_foreign_toplevel_handle_v1_create(
			foreign_toplevel_list, &foreign_toplevel_state);
	c->foreign_toplevel_handle->data = c;
	c->image_capture_scene = wlr_scene_create();
	if (c->type == XDGShell)
		c->capture.image_capture_tree = wlr_scene_xdg_surface_create(&c->image_capture_scene->tree, c->surface.xdg);
#ifdef XWAYLAND
	else
		c->capture.image_capture_scene_surface = wlr_scene_surface_create(&c->image_capture_scene->tree, c->surface.xwayland->surface);
#endif


	/* Set initial monitor, tags, floating status, and focus:
	 * we always consider floating, clients that have parent and thus
	 * we set the same tags and monitor as its parent.
	 * If there is no parent, apply rules */
	askedw = c->geom.width;
	askedh = c->geom.height;
	c->mapping = 1;
	if ((p = client_get_parent(c))) {
		c->isfloating = 1;
		setmon(c, p->mon, p->tags);
	} else {
		applyrules(c);
	}
	c->mapping = 0;
	if (c->type == XDGShell && !c->isfloating)
		client_set_tiled(c, WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT);
	toosmall = c->mon && COMPACT(c->mon) && (c->smallfull || (isgame(c) && (askedw > c->mon->w.width || askedh > c->mon->w.height)));
	if (c->mon && !c->isfullscreen && (c->isfloating || !c->mon->lt[c->mon->sellt]->arrange)) {
		Client *o;
		int moved = 1, step = 32, th;
		if (c->rulesize && !client_is_float_type(c)) {
			c->geom.width = c->mon->w.width * c->rulesize / 100;
			c->geom.height = c->mon->w.height * c->rulesize / 100;
		} else if (conf.winsize && !client_is_float_type(c) && !c->ownsize && !isgame(c)) {
			int pct = conf.winsize > 0 && conf.winsize <= 100 ? conf.winsize : 80;
			c->geom.width = c->mon->w.width * pct / 100;
			c->geom.height = c->mon->w.height * pct / 100;
		} else {
			c->geom.width = MIN(c->geom.width, c->mon->w.width);
			c->geom.height = MIN(c->geom.height, c->mon->w.height);
			c->selfsized = 1;
		}
		c->geom.x = c->mon->w.x + MAX(0, (c->mon->w.width - c->geom.width) / 2);
		th = tabbed(c) ? tabheight(c->mon) : 0;
		c->geom.y = c->mon->w.y + th + MAX(0, (c->mon->w.height - th - c->geom.height) / 2);
		while (moved) {
			moved = 0;
			wl_list_for_each(o, &clients, link) {
				if (o == c || !VISIBLEON(o, c->mon) || o->geom.x != c->geom.x || o->geom.y != c->geom.y
						|| c->geom.x + c->geom.width + step > c->mon->w.x + c->mon->w.width
						|| c->geom.y + c->geom.height + step > c->mon->w.y + c->mon->w.height)
					continue;
				c->geom.x += step;
				c->geom.y += step;
				moved = 1;
			}
		}
		resize(c, c->geom, 0);
		c->placew = c->geom.width;
		c->placeh = c->geom.height;
		startnote(c);
		if (!client_is_float_type(c) && !isgame(c)) {
			struct wlr_box min = {0}, max = {0};
			client_get_size_hints(c, &max, &min);
			if (toobig(c, min.width + 2 * (int)c->bw, min.height + 2 * (int)c->bw)) {
				c->automax = 1;
				setmaximized(c, 1);
			}
		}
	}
	notice[0] = '\0';
	c->maptime = nowms();
	if (!p && !oneprogram)
		hotkeyshow(c);
	if (c->mon == selmon && !c->isfullscreen && client_wants_focus(c) && c->isfloating)
		wlr_scene_node_raise_to_top(&c->scene->node);
	drawbars();
	if (!p && !c->isfullscreen && (oneprogram || (!client_is_float_type(c) && (toosmall || isgame(c) == 2))))
		setfullscreen(c, 1);

unset_fullscreen:
	m = c->mon ? c->mon : xytomon(c->geom.x, c->geom.y);
	wl_list_for_each(w, &clients, link) {
		if (w != c && w != p && w->isfullscreen && m == w->mon && (w->tags & c->tags))
			setfullscreen(w, 0);
	}
}

void
maximizenotify(struct wl_listener *listener, void *data)
{
	/* This event is raised when a client would like to maximize itself,
	 * typically because the user clicked on the maximize button on
	 * client-side decorations. dwl doesn't support maximization, but
	 * to conform to xdg-shell protocol we still must send a configure.
	 * Since xdg-shell protocol v5 we should ignore request of unsupported
	 * capabilities, just schedule a empty configure when the client uses <5
	 * protocol version
	 * wlr_xdg_surface_schedule_configure() is used to send an empty reply. */
	Client *c = wl_container_of(listener, c, maximize);
	if (c->mon && client_surface(c)->mapped && !c->surface.xdg->toplevel->requested.maximized != !c->ismaximized) {
		setmaximized(c, c->surface.xdg->toplevel->requested.maximized);
		drawbars();
		return;
	}
	if (c->surface.xdg->initialized
			&& wl_resource_get_version(c->surface.xdg->toplevel->resource)
					< XDG_TOPLEVEL_WM_CAPABILITIES_SINCE_VERSION)
		wlr_xdg_surface_schedule_configure(c->surface.xdg);
}

void
motionabsolute(struct wl_listener *listener, void *data)
{
	/* This event is forwarded by the cursor when a pointer emits an _absolute_
	 * motion event, from 0..1 on each axis. This happens, for example, when
	 * wlroots is running under a Wayland window rather than KMS+DRM, and you
	 * move the mouse over the window. You could enter the window from any edge,
	 * so we have to warp the mouse there. Also, some hardware emits these events. */
	struct wlr_pointer_motion_absolute_event *event = data;
	double lx, ly, dx, dy;

	if (!event->time_msec) /* this is 0 with virtual pointers */
		wlr_cursor_warp_absolute(cursor, &event->pointer->base, event->x, event->y);

	wlr_cursor_absolute_to_layout_coords(cursor, &event->pointer->base, event->x, event->y, &lx, &ly);
	dx = lx - cursor->x;
	dy = ly - cursor->y;
	motionnotify(event->time_msec, &event->pointer->base, dx, dy, dx, dy);
}

void
motionnotify(uint32_t time, struct wlr_input_device *device, double dx, double dy,
		double dx_unaccel, double dy_unaccel)
{
	int nx, ny;
	double sx = 0, sy = 0, sx_confined, sy_confined;
	Client *c = NULL, *w = NULL;
	LayerSurface *l = NULL, *focusedl = NULL;
	struct wlr_surface *surface = NULL;
	struct wlr_pointer_constraint_v1 *constraint;

	if (doodle.active)
		doodledraw();

	/* time is 0 in internal calls meant to restore pointer focus. */
	if (time) {
		wlr_relative_pointer_manager_v1_send_relative_motion(
				relative_pointer_mgr, seat, (uint64_t)time * 1000,
				dx, dy, dx_unaccel, dy_unaccel);

		wl_list_for_each(constraint, &pointer_constraints->constraints, link)
			cursorconstrain(constraint);

		if (active_constraint && cursor_mode != CurResize && cursor_mode != CurMove) {
			toplevel_from_wlr_surface(active_constraint->surface, &c, NULL);
			if (c && active_constraint->surface == seat->pointer_state.focused_surface) {
				sx = cursor->x - c->geom.x - c->bw;
				sy = cursor->y - c->geom.y - c->bw;
				if (wlr_region_confine(&active_constraint->region, sx, sy,
						sx + dx, sy + dy, &sx_confined, &sy_confined)) {
					dx = sx_confined - sx;
					dy = sy_confined - sy;
				}

				if (active_constraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED)
					return;
			}
		}

		wlr_cursor_move(cursor, device, dx, dy);
		wlr_idle_notifier_v1_notify_activity(idle_notifier, seat);

		/* Update selmon (even while dragging a window) */
		if (sloppyfocus)
			selmon = xytomon(cursor->x, cursor->y);
	}

	/* Update drag icon's position */
	wlr_scene_node_set_position(&drag_icon->node, (int)round(cursor->x), (int)round(cursor->y));

	taskhover();

	if (cursor_mode == CurPressed && tabdrag.c) {
		w = tabdrag.c;
		if (tabdrag.slide) {
			w->taboff = MAX(0, MIN(tabdrag.off + (int)round(cursor->x - tabdrag.x), w->geom.width - w->tabw));
			if (w->tab)
				tabplace(w);
			return;
		}
		if (tabdrag.box) {
			w->tabpress = tabhitbox(w) == tabdrag.box ? tabdrag.box : 0;
			if (w->tabpress != w->tabpressed)
				tabupdate(w, focustop(selmon));
		} else if (fabs(cursor->x - tabdrag.x) >= 4 || fabs(cursor->y - tabdrag.y) >= 4) {
			tabdrag.c = NULL;
			movestart(w, CurMove);
		}
		w = NULL;
	}

	/* If we are currently grabbing the mouse, handle and return */
	if (cursor_mode == CurMove) {
		/* Move the grabbed client to the new position. */
		nx = (int)round(cursor->x) - grabcx;
		ny = (int)round(cursor->y) - grabcy;
		if (abs(selmon->w.x - nx) < (int)snap)
			nx = selmon->w.x;
		else if (abs((selmon->w.x + selmon->w.width) - (nx + grabc->geom.width)) < (int)snap)
			nx = selmon->w.x + selmon->w.width - grabc->geom.width;
		if (abs(selmon->w.y - ny) < (int)snap)
			ny = selmon->w.y;
		else if (abs((selmon->w.y + selmon->w.height) - (ny + grabc->geom.height)) < (int)snap)
			ny = selmon->w.y + selmon->w.height - grabc->geom.height;
		resize(grabc, (struct wlr_box){.x = nx, .y = ny,
			.width = grabc->geom.width, .height = grabc->geom.height}, 1);
		snappreview();
		return;
	} else if (cursor_mode == CurResize) {
		struct wlr_box g = grabgeom;
		int rx = (int)round(cursor->x) - grabcx, ry = (int)round(cursor->y) - grabcy, min = 1 + 2 * (int)grabc->bw;
		if (grableft) {
			rx = MIN(rx, g.width - min);
			g.x += rx;
			g.width -= rx;
		} else {
			g.width += rx;
		}
		if (grabtop) {
			ry = MIN(ry, g.height - min);
			g.y += ry;
			g.height -= ry;
		} else {
			g.height += ry;
		}
		resize(grabc, g, 1);
		return;
	}

	/* Find the client under the pointer and send the event along. */
	xytonode(cursor->x, cursor->y, &surface, &c, &l, &sx, &sy);
	cursoroutside = !surface || !c || c != focused_client || dothit();
	notefocus();

	if (!dothit() || locked || seat->drag || active_constraint || !dot.c->mon || !VISIBLEON(dot.c, dot.c->mon))
		dotupdate(cursor_mode == CurNormal ? c : NULL, surface);
	if (dothit()) {
		wlr_cursor_set_xcursor(cursor, cursor_mgr, "se-resize");
		pointerfocus(dot.c, NULL, NULL, sx, sy, time);
		return;
	}

	if (cursor_mode == CurPressed && !seat->drag
			&& surface != seat->pointer_state.focused_surface
			&& toplevel_from_wlr_surface(seat->pointer_state.focused_surface, &w, &focusedl) >= 0) {
		c = w;
		surface = seat->pointer_state.focused_surface;
		sx = cursor->x - (focusedl ? focusedl->scene->node.x : w->geom.x);
		sy = cursor->y - (focusedl ? focusedl->scene->node.y : w->geom.y);
	}

	/* If there's no client surface under the cursor, set the cursor image to a
	 * default. This is what makes the cursor image appear when you move it
	 * off of a client or over its border. */
	if (!surface && !seat->drag)
		wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");

	pointerfocus(c, l, surface, sx, sy, time);
}

void
motionrelative(struct wl_listener *listener, void *data)
{
	/* This event is forwarded by the cursor when a pointer emits a _relative_
	 * pointer motion event (i.e. a delta) */
	struct wlr_pointer_motion_event *event = data;
	/* The cursor doesn't move unless we tell it to. The cursor automatically
	 * handles constraining the motion to the output layout, as well as any
	 * special configuration applied for the specific input device which
	 * generated the event. You can pass NULL for the device if you want to move
	 * the cursor around without any input. */
	motionnotify(event->time_msec, &event->pointer->base, event->delta_x, event->delta_y,
			event->unaccel_dx, event->unaccel_dy);
}

static void
clientgrab(Client *c, unsigned int mode)
{
	Client *under = NULL;
	if (!c || c->isfullscreen || (cursor_mode != CurNormal && cursor_mode != CurPressed))
		return;
	xytonode(cursor->x, cursor->y, NULL, &under, NULL, NULL, NULL);
	if (under != c)
		return;
	moveresize(&(Arg){ .ui = mode });
}

void
requestmove(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, request_move);
	clientgrab(c, CurMove);
}

void
requestresize(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, request_resize);
	clientgrab(c, CurResize);
}

void
moveresize(const Arg *arg)
{
	Client *c = NULL;

	if (cursor_mode != CurNormal && cursor_mode != CurPressed)
		return;
	xytonode(cursor->x, cursor->y, NULL, &c, NULL, NULL, NULL);
	movestart(c, arg->ui);
}

void
movestart(Client *c, unsigned int mode)
{
	grabc = c;
	if (!grabc || client_is_unmanaged(grabc) || grabc->isfullscreen)
		return;

	/* Float the window and tell motionnotify to grab it */
	setfloating(grabc, 1);
	grabc->usermoved = 1;
	switch (cursor_mode = mode) {
	case CurMove:
		if (grabc->ismaximized) {
			grabc->ismaximized = 0;
			client_set_maximized(grabc, 0);
		}
		if (grabc->issnapped && grabc->geom.width > 0 && grabc->geom.height > 0) {
			resize(grabc, (struct wlr_box){
				.x = (int)round(cursor->x - (cursor->x - grabc->geom.x) * grabc->presnap.width / grabc->geom.width),
				.y = (int)round(cursor->y - (cursor->y - grabc->geom.y) * grabc->presnap.height / grabc->geom.height),
				.width = grabc->presnap.width, .height = grabc->presnap.height}, 1);
		}
		grabc->issnapped = 0;
		grabcx = (int)round(cursor->x) - grabc->geom.x;
		grabcy = (int)round(cursor->y) - grabc->geom.y;
		wlr_cursor_set_xcursor(cursor, cursor_mgr, "all-scroll");
		break;
	case CurResize:
		if (dot.c != grabc)
			dothide();
		grabc->issnapped = 0;
		grabc->selfsized = 0;
		if (grabc->ismaximized) {
			grabc->ismaximized = 0;
			client_set_maximized(grabc, 0);
		}
		grabgeom = grabc->geom;
		grableft = cursor->x < grabgeom.x + grabgeom.width / 2.0;
		grabtop = cursor->y < grabgeom.y + grabgeom.height / 2.0;
		grabcx = (int)round(cursor->x);
		grabcy = (int)round(cursor->y);
		wlr_cursor_set_xcursor(cursor, cursor_mgr,
				grabtop ? (grableft ? "nw-resize" : "ne-resize") : (grableft ? "sw-resize" : "se-resize"));
		break;
	}
}

void
outputmgrapply(struct wl_listener *listener, void *data)
{
	struct wlr_output_configuration_v1 *config = data;
	outputmgrapplyortest(config, 0);
}

void
outputmgrapplyortest(struct wlr_output_configuration_v1 *config, int test)
{
	/*
	 * Called when a client such as wlr-randr requests a change in output
	 * configuration. This is only one way that the layout can be changed,
	 * so any Monitor information should be updated by updatemons() after an
	 * output_layout.change event, not here.
	 */
	struct wlr_output_configuration_head_v1 *config_head;
	size_t states_len, i;
	struct wlr_output_swapchain_manager swapchain_manager;
	struct wlr_backend_output_state *states;
	int ok = 0;

	wl_list_for_each(config_head, &config->heads, link) {
		struct wlr_output_head_v1_state *hs = &config_head->state;
		Monitor *m = hs->output->data;
		int w = hs->mode ? hs->mode->width : hs->custom_mode.width;
		int h = hs->mode ? hs->mode->height : hs->custom_mode.height;
		if (m && hs->enabled && w > 0 && h > 0 && (w != hs->output->width || h != hs->output->height)
				&& hs->scale == hs->output->scale)
			hs->scale = monscale(m, w, h);
	}
	states = wlr_output_configuration_v1_build_state(config, &states_len);

	if (!states) {
		wlr_output_configuration_v1_send_failed(config);
		return;
	}

	wlr_output_swapchain_manager_init(&swapchain_manager, backend);

	ok = wlr_output_swapchain_manager_prepare(&swapchain_manager, states, states_len);
	if (!ok || test)
		goto out;

	for (i = 0; i < states_len; i++) {
		struct wlr_swapchain *swapchain = wlr_output_swapchain_manager_get_swapchain(
				&swapchain_manager, states[i].output);
		Monitor *m = states[i].output->data;
		if (m && m->scene_output) {
			struct wlr_scene_output_state_options opts = { .swapchain = swapchain };
			if (!(ok = wlr_scene_output_build_state(m->scene_output, &states[i].base, &opts)))
				goto out;
		} else if (swapchain && !states[i].output->enabled) {
			wlr_output_state_set_buffer(&states[i].base, wlr_swapchain_acquire(swapchain));
		}
	}

	if (!(ok = wlr_backend_commit(backend, states, states_len)))
		goto out;

	wlr_output_swapchain_manager_apply(&swapchain_manager);

	wl_list_for_each(config_head, &config->heads, link) {
		struct wlr_output *wlr_output = config_head->state.output;
		Monitor *m = wlr_output->data;

		if (!m)
			continue;
		/* Ensure displays previously disabled by wlr-output-power-management-v1
		 * are properly handled*/
		m->asleep = 0;

		/* Don't move monitors if position wouldn't change. This avoids
		 * wlroots marking the output as manually configured.
		 * wlr_output_layout_add does not like disabled outputs */
		if (config_head->state.enabled
				&& (m->m.x != config_head->state.x || m->m.y != config_head->state.y
					|| !wlr_output_layout_get(output_layout, wlr_output))) {
			wlr_output_layout_add(output_layout, wlr_output,
					config_head->state.x, config_head->state.y);
		}
	}

out:
	wlr_output_swapchain_manager_finish(&swapchain_manager);
	for (i = 0; i < states_len; i++)
		wlr_output_state_finish(&states[i].base);

	free(states);

	if (ok)
		wlr_output_configuration_v1_send_succeeded(config);
	else
		wlr_output_configuration_v1_send_failed(config);
	wlr_output_configuration_v1_destroy(config);

	/* https://codeberg.org/dwl/dwl/issues/577 */
	updatemons(NULL, NULL);
}

void
outputmgrtest(struct wl_listener *listener, void *data)
{
	struct wlr_output_configuration_v1 *config = data;
	outputmgrapplyortest(config, 1);
}

void
pointerfocus(Client *c, LayerSurface *l, struct wlr_surface *surface, double sx, double sy,
		uint32_t time)
{
	struct timespec now;

	if (surface != seat->pointer_state.focused_surface && sloppyfocus && time) {
		if (c && (!client_is_unmanaged(c) || client_wants_focus(c))) {
			focusclient(c, 0);
		} else if (l && l->layer_surface->current.keyboard_interactive) {
			focusclient(NULL, 0);
			client_notify_enter(l->layer_surface->surface, seatkeyboard());
		}
	}

	/* If surface is NULL, clear pointer focus */
	if (!surface) {
		wlr_seat_pointer_notify_clear_focus(seat);
		return;
	}

	if (!time) {
		clock_gettime(CLOCK_MONOTONIC, &now);
		time = now.tv_sec * 1000 + now.tv_nsec / 1000000;
	}

	/* Let the client know that the mouse cursor has entered one
	 * of its surfaces, and make keyboard focus follow if desired.
	 * wlroots makes this a no-op if surface is already focused */
	wlr_seat_pointer_notify_enter(seat, surface, sx, sy);
	wlr_seat_pointer_notify_motion(seat, time, sx, sy);
}

void
powermgrsetmode(struct wl_listener *listener, void *data)
{
	struct wlr_output_power_v1_set_mode_event *event = data;
	struct wlr_output_state state = {0};
	Monitor *m = event->output->data;

	if (!m)
		return;

	m->gamma_lut_changed = 1; /* Reapply gamma LUT when re-enabling the output */
	wlr_output_state_set_enabled(&state, event->mode);
	wlr_output_commit_state(m->wlr_output, &state);

	m->asleep = !event->mode;
	updatemons(NULL, NULL);
}

void
quit(const Arg *arg)
{
	wl_display_terminate(dpy);
}

void
rendermon(struct wl_listener *listener, void *data)
{
	/* This function is called every time an output is ready to display a frame,
	 * generally at the output's refresh rate (e.g. 60Hz). */
	Monitor *m = wl_container_of(listener, m, frame);
	struct timespec now;

	if (!wlr_scene_output_needs_frame(m->scene_output)) {
		return;
	}

	wlr_scene_output_commit(m->scene_output, NULL);
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(m->scene_output, &now);
}

void
requestdecorationmode(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, set_decoration_mode);
	int title = c->decoration->requested_mode == WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
		&& (c->winetitle || iswine(c));
	if (title != c->winetitle) {
		c->winetitle = title;
		if (client_surface(c)->mapped && c->mon) {
			resize(c, c->geom, 0);
			tabsupdate();
		}
	}
	if (c->surface.xdg->initialized)
		wlr_xdg_toplevel_decoration_v1_set_mode(c->decoration,
				WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

void
requeststartdrag(struct wl_listener *listener, void *data)
{
	struct wlr_seat_request_start_drag_event *event = data;

	if (wlr_seat_validate_pointer_grab_serial(seat, event->origin,
			event->serial))
		wlr_seat_start_pointer_drag(seat, event->drag, event->serial);
	else
		wlr_data_source_destroy(event->drag->source);
}

void
requestmonstate(struct wl_listener *listener, void *data)
{
	struct wlr_output_event_request_state *event = data;
	wlr_output_commit_state(event->output, event->state);
	updatemons(NULL, NULL);
}

void
resize(Client *c, struct wlr_box geo, int interact)
{
	struct wlr_box *bbox;
	struct wlr_box clip;
	int placing, ownsize;

	if (!c->mon || !client_surface(c)->mapped)
		return;

	bbox = interact ? &sgeom : &c->mon->w;
	c->bw = c->isfullscreen || c->ismaximized || soletiled(c) ? 0 : borderpx;

	placing = c->mapping && !c->isfullscreen && (c->isfloating || !c->mon->lt[c->mon->sellt]->arrange);
	ownsize = c->selfsized && !client_is_x11(c) && !c->isfullscreen && !c->ismaximized && !c->issnapped
			&& (c->isfloating || !c->mon->lt[c->mon->sellt]->arrange);
	if (!placing && ownsize)
		client_set_bounds(c, c->mon->w.width * 19 / 20 - 2 * (int)c->bw, c->mon->w.height * 19 / 20 - 2 * (int)c->bw);
	else if (!placing)
		client_set_bounds(c, geo.width - 2 * (int)c->bw, geo.height - 2 * (int)c->bw);
	c->geom = geo;
	applybounds(c, bbox);
	if (tabbed(c) && !(c == grabc && (cursor_mode == CurMove || cursor_mode == CurResize))
			&& c->geom.y - tabheight(c->mon) < c->mon->w.y)
		c->geom.y = c->mon->w.y + tabheight(c->mon);

	/* Update scene-graph, including borders */
	wlr_scene_node_set_position(&c->scene->node, c->geom.x, c->geom.y);
	wlr_scene_node_set_position(&c->scene_surface->node, c->bw, c->bw);
	wlr_scene_node_for_each_buffer(&c->scene_surface->node, setfilter,
			c->isfullscreen || reducedscale(c) ? &(enum wlr_scale_filter_mode){WLR_SCALE_FILTER_NEAREST}
			: &(enum wlr_scale_filter_mode){WLR_SCALE_FILTER_BILINEAR});
	fsoffset(c);
	wlr_scene_rect_set_size(c->border[0], c->geom.width, c->bw);
	wlr_scene_rect_set_size(c->border[1], c->geom.width, c->bw);
	wlr_scene_rect_set_size(c->border[2], c->bw, c->geom.height - 2 * c->bw);
	wlr_scene_rect_set_size(c->border[3], c->bw, c->geom.height - 2 * c->bw);
	wlr_scene_node_set_position(&c->border[1]->node, 0, c->geom.height - c->bw);
	wlr_scene_node_set_position(&c->border[2]->node, 0, c->bw);
	wlr_scene_node_set_position(&c->border[3]->node, c->geom.width - c->bw, c->bw);

	if (!placing && ownsize)
		client_set_size(c, 0, 0);
	else if (!placing)
		client_set_size(c, c->geom.width - 2 * c->bw, c->geom.height - 2 * c->bw);
	client_get_clip(c, &clip);
	wlr_scene_subsurface_tree_set_clip(&c->scene_surface->node, &clip);
	tabupdate(c, focustop(selmon));
	if (c == dot.c) {
		if (c->isfullscreen || c->ismaximized)
			dothide();
		else
			dotplace();
	}
}

void
run(char *startup_cmd)
{
	/* Add a Unix socket to the Wayland display. */
	const char *socket = wl_display_add_socket_auto(dpy);
	if (!socket)
		die("startup: display_add_socket_auto");
	setenv("WAYLAND_DISPLAY", socket, 1);
	if (oneprogram && wlr_renderer_is_pixman(drw)) {
		setenv("SDL_RENDER_DRIVER", "software", 0);
		setenv("SDL_FRAMEBUFFER_ACCELERATION", "0", 0);
	}

	/* Start the backend. This will enumerate outputs and inputs, become the DRM
	 * master, etc */
	if (!wlr_backend_start(backend))
		die("startup: backend_start");

	/* Now that the socket exists and the backend is started, run the startup command */
	if (startup_cmd) {
		if ((child_pid = fork()) < 0)
			die("startup: fork:");
		if (child_pid == 0) {
			setpriority(PRIO_PROCESS, 0, 0);
			close(STDIN_FILENO);
			setsid();
			unprotect();
			unblocksignals();
			execl("/bin/sh", "/bin/sh", "-c", startup_cmd, NULL);
			die("startup: execl:");
		}
	}

	/* Mark stdout as non-blocking to avoid the startup script
	 * causing dwl to freeze when a user neither closes stdin
	 * nor consumes standard input in his startup script */

	if (fd_set_nonblock(STDOUT_FILENO) < 0)
		close(STDOUT_FILENO);

	drawbars();

	/* At this point the outputs are initialized, choose initial selmon based on
	 * cursor position, and set default cursor image */
	selmon = xytomon(cursor->x, cursor->y);

	/* TODO hack to get cursor to display in its initial location (100, 100)
	 * instead of (0, 0) and then jumping. Still may not be fully
	 * initialized, as the image/coordinates are not transformed for the
	 * monitor when displayed here */
	wlr_cursor_warp_closest(cursor, NULL, cursor->x, cursor->y);
	wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");

	/* Run the Wayland event loop. This does not return until you exit the
	 * compositor. Starting the backend rigged up all of the necessary event
	 * loop configuration to listen to libinput events, DRM events, generate
	 * frame events at the refresh rate, and so on. */
	wl_display_run(dpy);
}

void
setcursor(struct wl_listener *listener, void *data)
{
	/* This event is raised by the seat when a client provides a cursor image */
	struct wlr_seat_pointer_request_set_cursor_event *event = data;
	/* If we're "grabbing" the cursor, don't use the client's image, we will
	 * restore it after "grabbing" sending a leave event, followed by a enter
	 * event, which will result in the client requesting set the cursor surface */
	if (cursor_mode != CurNormal && cursor_mode != CurPressed)
		return;
	/* This can be sent by any client, so we check to make sure this one
	 * actually has pointer focus first. If so, we can tell the cursor to
	 * use the provided surface as the cursor image. It will set the
	 * hardware cursor on the output that it's currently on and continue to
	 * do so as the cursor moves between outputs. */
	if (event->seat_client == seat->pointer_state.focused_client)
		wlr_cursor_set_surface(cursor, event->surface,
				event->hotspot_x, event->hotspot_y);
}

void
setcursorshape(struct wl_listener *listener, void *data)
{
	struct wlr_cursor_shape_manager_v1_request_set_shape_event *event = data;
	if (cursor_mode != CurNormal && cursor_mode != CurPressed)
		return;
	/* This can be sent by any client, so we check to make sure this one
	 * actually has pointer focus first. If so, we can tell the cursor to
	 * use the provided cursor shape. */
	if (event->seat_client == seat->pointer_state.focused_client)
		wlr_cursor_set_xcursor(cursor, cursor_mgr,
				wlr_cursor_shape_v1_name(event->shape));
}

void
setfloating(Client *c, int floating)
{
	Client *p = client_get_parent(c);
	c->isfloating = floating;
	/* If in floating layout do not change the client's layer */
	if (!c->mon || !client_surface(c)->mapped || !c->mon->lt[c->mon->sellt]->arrange)
		return;
	wlr_scene_node_reparent(&c->scene->node, layers[c->isfullscreen ||
			(p && p->isfullscreen) ? LyrFS
			: c->isfloating ? LyrFloat : LyrTile]);
	arrange(c->mon);
	drawbars();
}

static int
toobig(Client *c, int w, int h)
{
	return c->mon && (w > c->mon->w.width * 19 / 20 || h > c->mon->w.height * 19 / 20);
}

static void
nearestbuffer(struct wlr_scene_buffer *buffer, int sx, int sy, void *data)
{
	(void)sx;
	(void)sy;
	(void)data;
	wlr_scene_buffer_set_filter_mode(buffer, WLR_SCALE_FILTER_NEAREST);
}

static int
reducedscale(Client *c)
{
	return c->renderscale > 0 && c->geom.width * c->geom.height > 700 * 520;
}

static float
clientrenderscale(Client *c)
{
	char path[64], buf[8192];
	pid_t pid = clientpid(c);
	size_t n;
	float scale = 0;
	FILE *f;
	if (pid <= 0)
		return 0;
	snprintf(path, sizeof(path), "/proc/%d/environ", (int)pid);
	if (!(f = fopen(path, "r")))
		return 0;
	if ((n = fread(buf, 1, sizeof(buf) - 1, f)) > 0) {
		buf[n] = '\0';
		for (size_t i = 0; i < n; i += strlen(buf + i) + 1)
			if (!strncmp(buf + i, "TINYHAT_RENDER_SCALE=", 21))
				scale = strtof(buf + i + 21, NULL);
	}
	fclose(f);
	return scale >= 0.25f && scale < 1 ? scale : 0;
}

static int
hasenv(Client *c, const char *prefix)
{
	char path[64], buf[8192];
	pid_t pid = clientpid(c);
	size_t n, len = strlen(prefix);
	int found = 0;
	FILE *f;
	if (pid <= 0)
		return 0;
	snprintf(path, sizeof(path), "/proc/%d/environ", (int)pid);
	if (!(f = fopen(path, "r")))
		return 0;
	if ((n = fread(buf, 1, sizeof(buf) - 1, f)) > 0) {
		buf[n] = '\0';
		for (size_t i = 0; i < n && !found; i += strlen(buf + i) + 1)
			found = !strncmp(buf + i, prefix, len);
	}
	fclose(f);
	return found;
}

static int
noticeexpire(void *data)
{
	if (!strcmp(notice, timednotice)) {
		notice[0] = '\0';
		drawbars();
	}
	return 0;
}

static void
shownotice(const char *text, int ms)
{
	snprintf(notice, sizeof(notice), "%s", text);
	snprintf(timednotice, sizeof(timednotice), "%s", notice);
	if (!noticetimer)
		noticetimer = wl_event_loop_add_timer(event_loop, noticeexpire, NULL);
	if (noticetimer)
		wl_event_source_timer_update(noticetimer, ms);
	drawbars();
}

int
isgame(Client *c)
{
	char path[64], buf[8192];
	pid_t pid = clientpid(c);
	size_t n;
	FILE *f;
	if (pid <= 0)
		return 0;
	snprintf(path, sizeof(path), "/proc/%d/environ", (int)pid);
	if (!(f = fopen(path, "r")))
		return 0;
	while ((n = fread(buf, 1, sizeof(buf) - 1, f)) > 0) {
		buf[n] = '\0';
		for (size_t i = 0; i < n; i += strlen(buf + i) + 1)
			if (!strcmp(buf + i, "TINYHAT_GAME=1") || !strcmp(buf + i, "TINYHAT_GAME=low")) {
				int low = buf[i + 13] == 'l';
				fclose(f);
				return low ? 2 : 1;
			}
		if (n < sizeof(buf) - 1)
			break;
	}
	fclose(f);
	return 0;
}

static int
boostable(Client *c)
{
	char path[64], comm[32] = "";
	pid_t pid;
	size_t n;
	FILE *f;
	if (c->boostable)
		return c->boostable == 2;
	if ((pid = clientpid(c)) <= 0)
		return 0;
	snprintf(path, sizeof(path), "/proc/%d/comm", (int)pid);
	if (!(f = fopen(path, "r")))
		return 0;
	if (!fgets(comm, sizeof(comm), f))
		comm[0] = '\0';
	fclose(f);
	comm[strcspn(comm, "\n")] = '\0';
	n = strlen(comm);
	c->boostable = n > 4 && !strcmp(comm + n - 4, ".exe") ? 2 : 1;
	for (size_t i = 0; c->boostable == 1 && i < LENGTH(gameprograms); i++)
		if (!strcmp(comm, gameprograms[i]))
			c->boostable = 2;
	if (c->boostable == 1 && isgame(c))
		c->boostable = 2;
	return c->boostable == 2;
}

void
setboost(Client *c, int on)
{
	char path[64];
	struct dirent *e;
	pid_t pid;
	DIR *d;
	on = on && boostable(c);
	if (on == c->boosted || (pid = clientpid(c)) <= 0)
		return;
	snprintf(path, sizeof(path), "/proc/%d/task", (int)pid);
	if (!(d = opendir(path)))
		return;
	if (on) {
		errno = 0;
		c->savednice = getpriority(PRIO_PROCESS, (id_t)pid);
		if (errno)
			c->savednice = 0;
	}
	while ((e = readdir(d))) {
		int tid = atoi(e->d_name);
		if (tid <= 0)
			continue;
		setpriority(PRIO_PROCESS, (id_t)tid, on ? MIN(c->savednice, gamenice) : c->savednice);
		syscall(SYS_ioprio_set, 1, tid, on ? 2 << 13 : 0);
	}
	closedir(d);
	snprintf(path, sizeof(path), "/proc/%d/autogroup", (int)pid);
	if (on) {
		FILE *g = fopen(path, "r");
		c->savedgroup = 0;
		if (g) {
			if (fscanf(g, "%*s nice %d", &c->savedgroup) != 1)
				c->savedgroup = 0;
			fclose(g);
		}
	}
	{
		FILE *g = fopen(path, "w");
		if (g) {
			fprintf(g, "%d\n", on ? MIN(c->savedgroup, gamenice) : c->savedgroup);
			fclose(g);
		}
	}
	c->boosted = on;
}

static int
slowgpu(Monitor *m)
{
	return gpuslow;
}

static void
gpuprobe(void)
{
	typedef unsigned int (*makecurrent_fn)(void *, void *, void *, void *);
	typedef const unsigned char *(*getstring_fn)(unsigned int);
	makecurrent_fn makecurrent = (makecurrent_fn)dlsym(RTLD_DEFAULT, "eglMakeCurrent");
	getstring_fn getstring = (getstring_fn)dlsym(RTLD_DEFAULT, "glGetString");
	const char *es;
	int major = 0, minor = 0;
	char text[512], version[256] = "", renderer[256] = "";
	struct wlr_egl *egl;

	gpuslow = 1;
	if (wlr_renderer_is_gles2(drw) && makecurrent && getstring && (egl = wlr_gles2_renderer_get_egl(drw))
			&& makecurrent(wlr_egl_get_display(egl), NULL, NULL, wlr_egl_get_context(egl))) {
		if (getstring(0x1F02))
			snprintf(version, sizeof(version), "%s", (const char *)getstring(0x1F02));
		if (getstring(0x1F01))
			snprintf(renderer, sizeof(renderer), "%s", (const char *)getstring(0x1F01));
		makecurrent(wlr_egl_get_display(egl), NULL, NULL, NULL);
		if ((es = strstr(version, "OpenGL ES ")))
			sscanf(es + 10, "%d.%d", &major, &minor);
		gpuslow = major < 3 || strstr(renderer, "llvmpipe") || strstr(renderer, "softpipe")
			|| strstr(renderer, "Software");
	} else if (!wlr_renderer_is_pixman(drw)) {
		gpuslow = 0;
	}
	snprintf(text, sizeof(text), "slow=%d\ngles=%d.%d\nrenderer=%s\n", gpuslow, major, minor, renderer);
	writestate("gpu", text);
	wlr_log(WLR_INFO, "GPU: %s, OpenGL ES %d.%d, %s", renderer, major, minor, gpuslow ? "slow" : "fast");
}

static struct wlr_output_mode *
gamemodefor(Monitor *m, struct wlr_output_mode *cur, int low)
{
	struct wlr_output_mode *mode, *best = NULL;
	const char *want = conf.gameres ? conf.gameres : "auto";
	int ww = 0, wh = 0, bestscore = -1;
	long budget = 1024L * 768;
	double aspect;
	if (!cur || !strcmp(want, "off"))
		return NULL;
	if (sscanf(want, "%dx%d", &ww, &wh) != 2)
		ww = wh = 0;
	if (ww)
		low = 0;
	if (!ww && !low && (long)cur->width * cur->height <= budget * 5 / 4)
		return NULL;
	aspect = (double)cur->width / cur->height;
	wl_list_for_each(mode, &m->wlr_output->modes, link) {
		int score;
		if (mode == m->vgamode && !ww)
			continue;
		if (ww ? mode->width != ww || mode->height != wh : (long)mode->width * mode->height > budget)
			continue;
		if (mode->width < (low ? 320 : 640) || mode->height < (low ? 200 : 480) || mode->refresh < 50000)
			continue;
		score = (fabs((double)mode->width / mode->height - aspect) < 0.02 ? 1 << 24 : 0)
			+ (low ? -(mode->width * mode->height >> 4) : mode->width * mode->height >> 4)
			- abs(mode->refresh - 60000) / 100;
		if (score > bestscore) {
			bestscore = score;
			best = mode;
		}
	}
	return best == cur ? NULL : best;
}

enum { GameEnterMs = 1, GameLeaveMs = 3000, GameGapMs = 2000, GameLockMs = 1000, GameFlipMs = 6000, GameFlipMax = 6 };

static void
savedrotation(const char *name, struct wlr_output_state *state)
{
	static const struct { const char *s; enum wl_output_transform t; } map[] = {
		{ "normal", WL_OUTPUT_TRANSFORM_NORMAL }, { "90", WL_OUTPUT_TRANSFORM_90 },
		{ "180", WL_OUTPUT_TRANSFORM_180 }, { "270", WL_OUTPUT_TRANSFORM_270 },
	};
	char path[PATH_MAX], out[64], val[16];
	FILE *f;
	confpath(path, sizeof(path), "/tinyhat/rotation");
	if (!(f = fopen(path, "r")))
		return;
	while (fscanf(f, "%63s %15s", out, val) == 2)
		if (!strcmp(out, name))
			for (size_t i = 0; i < LENGTH(map); i++)
				if (!strcmp(val, map[i].s))
					wlr_output_state_set_transform(state, map[i].t);
	fclose(f);
}

static int
wantsletterbox(Monitor *m)
{
	char path[PATH_MAX], line[128];
	FILE *f;
	int found = 0;
	confpath(path, sizeof(path), "/tinyhat/letterbox");
	if (!(f = fopen(path, "r")))
		return 0;
	while (!found && fgets(line, sizeof(line), f)) {
		line[strcspn(line, " \t\r\n")] = '\0';
		found = !strcmp(line, m->wlr_output->name);
	}
	fclose(f);
	return found;
}

static void
letterbox(Monitor *m)
{
	struct wlr_box full = m->m;
	int w = full.height * 4 / 3;
	m->boxed = wantsletterbox(m) && full.width > w;
	if (m->boxed) {
		m->m.x = full.x + (full.width - w) / 2;
		m->m.width = w;
	}
	wlr_scene_node_set_enabled(&m->sides[0]->node, m->boxed);
	wlr_scene_node_set_enabled(&m->sides[1]->node, m->boxed);
	if (!m->boxed)
		return;
	wlr_scene_node_set_position(&m->sides[0]->node, full.x, full.y);
	wlr_scene_rect_set_size(m->sides[0], m->m.x - full.x, full.height);
	wlr_scene_node_set_position(&m->sides[1]->node, m->m.x + m->m.width, full.y);
	wlr_scene_rect_set_size(m->sides[1], full.x + full.width - m->m.x - m->m.width, full.height);
}

static void
fitclients(Monitor *m)
{
	Client *c;
	wl_list_for_each(c, &clients, link) {
		struct wlr_box g;
		if (c->mon != m || !c->isfloating || c->isfullscreen || client_is_unmanaged(c)
				|| !client_surface(c)->mapped)
			continue;
		g = c->geom;
		g.width = MIN(g.width, m->w.width);
		g.height = MIN(g.height, m->w.height);
		g.x = MAX(m->w.x, MIN(g.x, m->w.x + m->w.width - g.width));
		g.y = MAX(m->w.y, MIN(g.y, m->w.y + m->w.height - g.height));
		if (g.x != c->geom.x || g.y != c->geom.y || g.width != c->geom.width || g.height != c->geom.height)
			resize(c, g, 0);
	}
}

static int
gamemodeset(Monitor *m, struct wlr_output_mode *mode)
{
	struct wlr_output_state state;
	int ok;
	wlr_output_state_init(&state);
	wlr_output_state_set_mode(&state, mode);
	wlr_output_state_set_scale(&state, monscale(m, mode->width, mode->height));
	gameswitching = 1;
	ok = wlr_output_test_state(m->wlr_output, &state) && wlr_output_commit_state(m->wlr_output, &state);
	gameswitching = 0;
	if (!ok)
		fprintf(stderr, "dwl: could not switch %s to %dx%d\n", m->wlr_output->name, mode->width, mode->height);
	else
		fprintf(stderr, "dwl: switched %s to %dx%d\n", m->wlr_output->name, mode->width, mode->height);
	wlr_output_state_finish(&state);
	return ok;
}

static int
iswine(Client *c)
{
	char path[64], exe[PATH_MAX];
	const char *base;
	pid_t pid = clientpid(c);
	ssize_t n;
	if (pid <= 0)
		return 0;
	snprintf(path, sizeof(path), "/proc/%d/exe", (int)pid);
	if ((n = readlink(path, exe, sizeof(exe) - 1)) <= 0)
		return 0;
	exe[n] = '\0';
	base = strrchr(exe, '/');
	return !strncmp(base ? base + 1 : exe, "wine", 4);
}

static Client *
gamewanted(Monitor *m)
{
	const char *want = conf.gameres ? conf.gameres : "auto";
	Client *c;
	if (!strcmp(want, "off"))
		return NULL;
	wl_list_for_each(c, &clients, link)
		if (c->mon == m && c->isfullscreen && !c->nogamemode && VISIBLEON(c, m)
				&& client_surface(c)->mapped && isgame(c) && !iswine(c))
			return strcmp(want, "auto") || slowgpu(m) || isgame(c) == 2 ? c : NULL;
	return NULL;
}

static int
gametick(void *data)
{
	Monitor *m = data;
	Client *c;
	struct wlr_output_mode *mode;
	long long now = nowms();
	if (m->gamelast && now < m->gamelast + GameGapMs) {
		wl_event_source_timer_update(m->gametimer, (int)(m->gamelast + GameGapMs - now));
		return 0;
	}
	if ((c = gamewanted(m))) {
		struct wlr_output_mode *base = m->gamesaved ? m->gamesaved : m->wlr_output->current_mode;
		if (!base || !(mode = gamemodefor(m, base, isgame(c) == 2)))
			return 0;
		if (mode == m->wlr_output->current_mode) {
			m->gameclient = c;
			return 0;
		}
		if (!gamemodeset(m, mode))
			return 0;
		if (!m->gamesaved)
			m->gamesaved = base;
		m->gameclient = c;
	} else {
		mode = m->gamesaved ? m->gamesaved : wlr_output_preferred_mode(m->wlr_output);
		if (!m->gamesaved && !m->gameclient)
			return 0;
		m->gameclient = NULL;
		m->gamesaved = NULL;
		if (!mode || mode == m->wlr_output->current_mode || !gamemodeset(m, mode))
			return 0;
	}
	m->gamelast = nowms();
	return 0;
}

static void
gameschedule(Monitor *m, int ms)
{
	if (!m)
		return;
	if (!m->gametimer)
		m->gametimer = wl_event_loop_add_timer(event_loop, gametick, m);
	if (m->gametimer)
		wl_event_source_timer_update(m->gametimer, ms);
}

static int
gamelocked(Client *c)
{
	return c->mon && c->mon->gamelast && nowms() < c->mon->gamelast + GameLockMs && isgame(c);
}

static void
gameflip(Client *c)
{
	long long now = nowms();
	if (now - c->flipt0 > GameFlipMs) {
		c->flipt0 = now;
		c->flips = 0;
	}
	if (++c->flips >= GameFlipMax && !c->nogamemode) {
		c->nogamemode = 1;
		fprintf(stderr, "dwl: %s switches fullscreen too often, keeping the display mode\n", client_get_appid(c) ? client_get_appid(c) : "a window");
	}
}

void
setfullscreen(Client *c, int fullscreen)
{
	c->isfullscreen = fullscreen;
	if (!c->mon || !client_surface(c)->mapped)
		return;
	c->bw = fullscreen ? 0 : borderpx;
	client_set_fullscreen(c, fullscreen);
	wlr_scene_node_reparent(&c->scene->node, layers[c->isfullscreen
			? LyrFS : c->isfloating ? LyrFloat : LyrTile]);

	gameflip(c);
	if (fullscreen) {
		c->recenter = 0;
		c->prev = c->geom;
		gameschedule(c->mon, GameEnterMs);
		gametick(c->mon);
		resize(c, c->mon->m, 0);
	} else {
		/* restore previous size instead of arrange for floating windows since
		 * client positions are set by the user and cannot be recalculated */
		resize(c, c->prev, 0);
		c->recenter = c->mon->gamesaved != NULL;
	}
	arrange(c->mon);
	drawbars();
	if (!fullscreen)
		gameschedule(c->mon, GameLeaveMs);
	notefocus();
}

void
notefocus(void)
{
	static char last[64];
	char line[64], path[PATH_MAX], tmp[PATH_MAX];
	const char *dir = getenv("XDG_RUNTIME_DIR");
	Client *c = focused_client;
	FILE *f;
	snprintf(line, sizeof(line), "%d %d %d %d%s\n", c ? (int)clientpid(c) : 0, c && (c->isfullscreen || isgame(c)),
			c && c->isfullscreen, exclusive_focus && ((LayerSurface *)exclusive_focus)->type == LayerShell,
			c && cursoroutside ? " 1" : "");
	if (!dir || !strcmp(line, last))
		return;
	snprintf(path, sizeof(path), "%s/tinyhat-focus", dir);
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	if (!(f = fopen(tmp, "w")))
		return;
	fputs(line, f);
	if (fclose(f) || rename(tmp, path))
		return;
	snprintf(last, sizeof(last), "%s", line);
}

void
autolayout(Monitor *m)
{
	const Layout *want = &layouts[COMPACT(m) ? LENGTH(layouts) - 1 : 0];
	Monitor *sel = selmon;
	if (conf.layout >= 0 || m->layoutchosen || m->m.width <= 0 || !m->drw || m->lt[m->sellt] == want)
		return;
	selmon = m;
	setlayout(&(Arg){.v = want});
	selmon = sel;
	m->layoutchosen = 0;
}

void
setlayout(const Arg *arg)
{
	Client *c;
	int wasfloat;

	if (!selmon)
		return;
	selmon->layoutchosen = 1;
	wasfloat = !selmon->lt[selmon->sellt]->arrange;
	if (wasfloat)
		wl_list_for_each(c, &clients, link)
			if (c->mon == selmon && !c->isfullscreen && (!c->isfloating || !c->isrulefloat))
				c->floatgeom = c->issnapped ? c->presnap : c->geom;
	if (!arg || !arg->v || arg->v != selmon->lt[selmon->sellt])
		selmon->sellt ^= 1;
	if (arg && arg->v)
		selmon->lt[selmon->sellt] = (Layout *)arg->v;
	strncpy(selmon->ltsymbol, selmon->lt[selmon->sellt]->symbol, sizeof(selmon->ltsymbol));
	if (wasfloat && selmon->lt[selmon->sellt]->arrange)
		wl_list_for_each(c, &clients, link) {
			if (c->mon != selmon || c->isfullscreen || !c->isfloating || c->isrulefloat || client_get_parent(c))
				continue;
			if (c->ismaximized) {
				c->ismaximized = 0;
				client_set_maximized(c, 0);
			}
			c->issnapped = 0;
			c->isfloating = 0;
			wlr_scene_node_reparent(&c->scene->node, layers[LyrTile]);
		}
	arrange(selmon);
	if (!wasfloat && !selmon->lt[selmon->sellt]->arrange)
		wl_list_for_each(c, &clients, link)
			if (c->mon == selmon && !c->isfloating && !c->isfullscreen && c->floatgeom.width)
				resize(c, c->floatgeom, 0);
	drawbar(selmon);
}

/* arg > 1.0 will set mfact absolutely */
void
setmfact(const Arg *arg)
{
	float f;

	if (!arg || !selmon || !selmon->lt[selmon->sellt]->arrange)
		return;
	f = arg->f < 1.0f ? arg->f + selmon->mfact : arg->f - 1.0f;
	if (f < 0.1 || f > 0.9)
		return;
	selmon->mfact = f;
	arrange(selmon);
}

void
setmon(Client *c, Monitor *m, uint32_t newtags)
{
	Monitor *oldmon = c->mon;

	if (oldmon == m)
		return;
	c->mon = m;
	c->prev = c->geom;

	/* Scene graph sends surface leave/enter events on move and resize */
	if (oldmon)
		arrange(oldmon);
	if (m) {
		/* Make sure window actually overlaps with the monitor */
		resize(c, c->geom, 0);
		c->tags = newtags ? newtags : onetag ? m->manytags : graytags && m->tagset[m->seltags] == TAGMASK ? graysaved : m->tagset[m->seltags]; /* assign tags of target monitor */
		setfullscreen(c, c->isfullscreen); /* This will call arrange(c->mon) */
		setfloating(c, c->isfloating);
	}
	focusclient(focustop(selmon), 1);
}

int
snapbox(double x, double y, struct wlr_box *box)
{
	Monitor *m = xytomon(x, y);
	int l, r, t, b, hw, hh, g = gappx;

	if (!m)
		return 0;
	l = x < m->m.x + snapedge;
	r = x >= m->m.x + m->m.width - snapedge;
	t = y < m->m.y + snapedge;
	b = y >= m->m.y + m->m.height - snapedge;
	if (l || r) {
		t = t || y < m->m.y + snapcorner;
		b = b || y >= m->m.y + m->m.height - snapcorner;
	} else if (t || b) {
		l = x < m->m.x + snapcorner;
		r = x >= m->m.x + m->m.width - snapcorner;
	}
	if (l == r && t == b)
		return 0;

	hw = (m->w.width - 3 * g) / 2;
	hh = (m->w.height - 3 * g) / 2;
	box->x = m->w.x + g;
	box->width = m->w.width - 2 * g;
	box->y = m->w.y + g;
	box->height = m->w.height - 2 * g;
	if (l != r) {
		box->x = l ? m->w.x + g : m->w.x + 2 * g + hw;
		box->width = l ? hw : m->w.width - 3 * g - hw;
	}
	if (t != b) {
		box->y = t ? m->w.y + g : m->w.y + 2 * g + hh;
		box->height = t ? hh : m->w.height - 3 * g - hh;
	}
	return 1;
}

void
snappreview(void)
{
	struct wlr_box b;
	int bw = (int)borderpx;

	if (cursor_mode != CurMove || !grabc || !snapbox(cursor->x, cursor->y, &b)) {
		wlr_scene_node_set_enabled(&snapframe->node, 0);
		return;
	}
	wlr_scene_node_set_position(&snapframe->node, b.x, b.y);
	wlr_scene_rect_set_size(snaprects[0], b.width, b.height);
	wlr_scene_rect_set_size(snaprects[1], b.width, bw);
	wlr_scene_rect_set_size(snaprects[2], b.width, bw);
	wlr_scene_node_set_position(&snaprects[2]->node, 0, b.height - bw);
	wlr_scene_rect_set_size(snaprects[3], bw, b.height);
	wlr_scene_rect_set_size(snaprects[4], bw, b.height);
	wlr_scene_node_set_position(&snaprects[4]->node, b.width - bw, 0);
	wlr_scene_node_reparent(&snapframe->node, grabc->scene->node.parent);
	wlr_scene_node_place_above(&snapframe->node, &grabc->scene->node);
	wlr_scene_node_set_enabled(&snapframe->node, 1);
}

void
setpsel(struct wl_listener *listener, void *data)
{
	/* This event is raised by the seat when a client wants to set the selection,
	 * usually when the user copies something. wlroots allows compositors to
	 * ignore such requests if they so choose, but in dwl we always honor them
	 */
	struct wlr_seat_request_set_primary_selection_event *event = data;
	wlr_seat_set_primary_selection(seat, event->source, event->serial);
}

void
setsel(struct wl_listener *listener, void *data)
{
	/* This event is raised by the seat when a client wants to set the selection,
	 * usually when the user copies something. wlroots allows compositors to
	 * ignore such requests if they so choose, but in dwl we always honor them
	 */
	struct wlr_seat_request_set_selection_event *event = data;
	wlr_seat_set_selection(seat, event->source, event->serial);
}

void
setup(void)
{
	int drm_fd, i, sig[] = {SIGCHLD, SIGINT, SIGTERM, SIGPIPE};
	struct sigaction sa = {.sa_flags = SA_RESTART, .sa_handler = handlesig};
	sigemptyset(&sa.sa_mask);

	for (i = 0; i < (int)LENGTH(sig); i++)
		sigaction(sig[i], &sa, NULL);


	wlr_log_init(log_level, NULL);

	/* The Wayland display is managed by libwayland. It handles accepting
	 * clients from the Unix socket, managing Wayland globals, and so on. */
	dpy = wl_display_create();
	event_loop = wl_display_get_event_loop(dpy);

	/* The backend is a wlroots feature which abstracts the underlying input and
	 * output hardware. The autocreate option will choose the most suitable
	 * backend based on the current environment, such as opening an X11 window
	 * if an X11 server is running. */
	if (!(backend = wlr_backend_autocreate(event_loop, &session)))
		die("couldn't create backend");

	/* Initialize the scene graph used to lay out windows */
	scene = wlr_scene_create();
	root_bg = wlr_scene_rect_create(&scene->tree, 0, 0, rootcolor);
	wall_tree = wlr_scene_tree_create(&scene->tree);
	wallrgb = (uint32_t)(rootcolor[0] * 255 + 0.5f) << 16 | (uint32_t)(rootcolor[1] * 255 + 0.5f) << 8 | (uint32_t)(rootcolor[2] * 255 + 0.5f);
	for (i = 0; i < NUM_LAYERS; i++)
		layers[i] = wlr_scene_tree_create(&scene->tree);
	drag_icon = wlr_scene_tree_create(&scene->tree);
	wlr_scene_node_place_below(&drag_icon->node, &layers[LyrBlock]->node);
	snapframe = wlr_scene_tree_create(layers[LyrFloat]);
	{
		const float edge[] = COLOR(colors[SchemeSel][ColBorder]);
		const float fill[] = {edge[0] * snapalpha, edge[1] * snapalpha, edge[2] * snapalpha, snapalpha};
		for (i = 0; i < (int)LENGTH(snaprects); i++)
			snaprects[i] = wlr_scene_rect_create(snapframe, 0, 0, i ? edge : fill);
	}
	wlr_scene_node_set_enabled(&snapframe->node, 0);

	/* Autocreates a renderer, either Pixman, GLES2 or Vulkan for us. The user
	 * can also specify a renderer using the WLR_RENDERER env var.
	 * The renderer is responsible for defining the various pixel formats it
	 * supports for shared memory, this configures that for clients. */
	if (!(drw = wlr_renderer_autocreate(backend)))
		die("couldn't create renderer");
	gpuprobe();
	wl_signal_add(&drw->events.lost, &gpu_reset);

	/* Create shm, drm and linux_dmabuf interfaces by ourselves.
	 * The simplest way is to call:
	 *      wlr_renderer_init_wl_display(drw);
	 * but we need to create the linux_dmabuf interface manually to integrate it
	 * with wlr_scene. */
	wlr_renderer_init_wl_shm(drw, dpy);

	if (wlr_renderer_get_texture_formats(drw, WLR_BUFFER_CAP_DMABUF)) {
		wlr_drm_create(dpy, drw);
		wlr_scene_set_linux_dmabuf_v1(scene,
				wlr_linux_dmabuf_v1_create_with_renderer(dpy, 5, drw));
	}

	if ((drm_fd = wlr_renderer_get_drm_fd(drw)) >= 0 && drw->features.timeline
			&& backend->features.timeline)
		wlr_linux_drm_syncobj_manager_v1_create(dpy, 1, drm_fd);

	/* Autocreates an allocator for us.
	 * The allocator is the bridge between the renderer and the backend. It
	 * handles the buffer creation, allowing wlroots to render onto the
	 * screen */
	if (!(alloc = wlr_allocator_autocreate(backend, drw)))
		die("couldn't create allocator");

	/* This creates some hands-off wlroots interfaces. The compositor is
	 * necessary for clients to allocate surfaces and the data device manager
	 * handles the clipboard. Each of these wlroots interfaces has room for you
	 * to dig your fingers in and play with their behavior if you want. Note that
	 * the clients cannot set the selection directly without compositor approval,
	 * see the setsel() function. */
	compositor = wlr_compositor_create(dpy, 6, drw);
	wlr_subcompositor_create(dpy);
	wlr_data_device_manager_create(dpy);
	wlr_export_dmabuf_manager_v1_create(dpy);
	wlr_screencopy_manager_v1_create(dpy);
	wlr_ext_image_copy_capture_manager_v1_create(dpy, 1);
	wlr_ext_output_image_capture_source_manager_v1_create(dpy, 1);
	wlr_data_control_manager_v1_create(dpy);
	wlr_ext_data_control_manager_v1_create(dpy, 1);
	wlr_primary_selection_v1_device_manager_create(dpy);
	wlr_viewporter_create(dpy);
	wlr_single_pixel_buffer_manager_v1_create(dpy);
	wlr_fractional_scale_manager_v1_create(dpy, 1);
	wlr_presentation_create(dpy, backend, 2);
	wlr_alpha_modifier_v1_create(dpy);

	/* Initializes the interface used to implement urgency hints */
	activation = wlr_xdg_activation_v1_create(dpy);
	wl_signal_add(&activation->events.request_activate, &request_activate);

	wlr_scene_set_gamma_control_manager_v1(scene, wlr_gamma_control_manager_v1_create(dpy));

	power_mgr = wlr_output_power_manager_v1_create(dpy);
	wl_signal_add(&power_mgr->events.set_mode, &output_power_mgr_set_mode);

	/* Creates an output layout, which is a wlroots utility for working with an
	 * arrangement of screens in a physical layout. */
	output_layout = wlr_output_layout_create(dpy);
	wl_signal_add(&output_layout->events.change, &layout_change);

    wlr_xdg_output_manager_v1_create(dpy, output_layout);

	/* Configure a listener to be notified when new outputs are available on the
	 * backend. */
	wl_list_init(&mons);
	wl_signal_add(&backend->events.new_output, &new_output);

	/* Set up our client lists, the xdg-shell and the layer-shell. The xdg-shell is a
	 * Wayland protocol which is used for application windows. For more
	 * detail on shells, refer to the article:
	 *
	 * https://drewdevault.com/2018/07/29/Wayland-shells.html
	 */
	wl_list_init(&clients);
	confinit();
	wl_list_init(&fstack);

	xdg_shell = wlr_xdg_shell_create(dpy, 6);
	wl_signal_add(&xdg_shell->events.new_toplevel, &new_xdg_toplevel);
	wl_signal_add(&xdg_shell->events.new_popup, &new_xdg_popup);

	layer_shell = wlr_layer_shell_v1_create(dpy, 4);
	wl_signal_add(&layer_shell->events.new_surface, &new_layer_surface);

	idle_notifier = wlr_idle_notifier_v1_create(dpy);

	idle_inhibit_mgr = wlr_idle_inhibit_v1_create(dpy);
	wl_signal_add(&idle_inhibit_mgr->events.new_inhibitor, &new_idle_inhibitor);

	session_lock_mgr = wlr_session_lock_manager_v1_create(dpy);
	wl_signal_add(&session_lock_mgr->events.new_lock, &new_session_lock);
	locked_bg = wlr_scene_rect_create(layers[LyrBlock], sgeom.width, sgeom.height,
			(float [4]){0.1f, 0.1f, 0.1f, 1.0f});
	wlr_scene_node_set_enabled(&locked_bg->node, 0);

	foreign_toplevel_list = wlr_ext_foreign_toplevel_list_v1_create(dpy,1);
	ext_foreign_toplevel_image_capture_source_manager_v1 =
            wlr_ext_foreign_toplevel_image_capture_source_manager_v1_create(dpy, 1);
	wl_signal_add(&ext_foreign_toplevel_image_capture_source_manager_v1->events.new_request,
			&new_foreign_toplevel_capture_request);

	/* Use decoration protocols to negotiate server-side decorations */
	wlr_server_decoration_manager_set_default_mode(
			wlr_server_decoration_manager_create(dpy),
			WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);
	xdg_decoration_mgr = wlr_xdg_decoration_manager_v1_create(dpy);
	wl_signal_add(&xdg_decoration_mgr->events.new_toplevel_decoration, &new_xdg_decoration);
	wlr_xdg_toplevel_icon_manager_v1_create(dpy, 1);

	pointer_constraints = wlr_pointer_constraints_v1_create(dpy);
	wl_signal_add(&pointer_constraints->events.new_constraint, &new_pointer_constraint);

	relative_pointer_mgr = wlr_relative_pointer_manager_v1_create(dpy);

	/*
	 * Creates a cursor, which is a wlroots utility for tracking the cursor
	 * image shown on screen.
	 */
	cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(cursor, output_layout);

	/* Creates an xcursor manager, another wlroots utility which loads up
	 * Xcursor themes to source cursor images from and makes sure that cursor
	 * images are available at all scale factors on the screen (necessary for
	 * HiDPI support). Scaled cursors will be loaded with each output. */
	cursor_mgr = wlr_xcursor_manager_create(cursor_theme, 24);
	setenv("XCURSOR_THEME", cursor_theme, 1);
	setenv("XCURSOR_SIZE", "24", 1);

	/*
	 * wlr_cursor *only* displays an image on screen. It does not move around
	 * when the pointer moves. However, we can attach input devices to it, and
	 * it will generate aggregate events for all of them. In these events, we
	 * can choose how we want to process them, forwarding them to clients and
	 * moving the cursor around. More detail on this process is described in
	 * https://drewdevault.com/2018/07/17/Input-handling-in-wlroots.html
	 *
	 * And more comments are sprinkled throughout the notify functions above.
	 */
	wl_signal_add(&cursor->events.motion, &cursor_motion);
	wl_signal_add(&cursor->events.motion_absolute, &cursor_motion_absolute);
	wl_signal_add(&cursor->events.button, &cursor_button);
	wl_signal_add(&cursor->events.axis, &cursor_axis);
	wl_signal_add(&cursor->events.frame, &cursor_frame);

	cursor_shape_mgr = wlr_cursor_shape_manager_v1_create(dpy, 1);
	wl_signal_add(&cursor_shape_mgr->events.request_set_shape, &request_set_cursor_shape);

	/*
	 * Configures a seat, which is a single "seat" at which a user sits and
	 * operates the computer. This conceptually includes up to one keyboard,
	 * pointer, touch, and drawing tablet device. We also rig up a listener to
	 * let us know when new input devices are available on the backend.
	 */
	wl_signal_add(&backend->events.new_input, &new_input_device);
	virtual_keyboard_mgr = wlr_virtual_keyboard_manager_v1_create(dpy);
	wl_signal_add(&virtual_keyboard_mgr->events.new_virtual_keyboard,
			&new_virtual_keyboard);
	virtual_pointer_mgr = wlr_virtual_pointer_manager_v1_create(dpy);
    wl_signal_add(&virtual_pointer_mgr->events.new_virtual_pointer,
            &new_virtual_pointer);

	seat = wlr_seat_create(dpy, "seat0");
	wl_signal_add(&seat->events.request_set_cursor, &request_cursor);
	wl_signal_add(&seat->events.request_set_selection, &request_set_sel);
	wl_signal_add(&seat->events.request_set_primary_selection, &request_set_psel);
	wl_signal_add(&seat->events.request_start_drag, &request_start_drag);
	wl_signal_add(&seat->events.start_drag, &start_drag);

	kb_group = createkeyboardgroup();
	wl_list_init(&kb_group->destroy.link);
	reloadkeymap(SIGUSR1, NULL);
	wl_event_loop_add_signal(event_loop, SIGUSR1, reloadkeymap, NULL);

	output_mgr = wlr_output_manager_v1_create(dpy);
	wl_signal_add(&output_mgr->events.apply, &output_mgr_apply);
	wl_signal_add(&output_mgr->events.test, &output_mgr_test);

	input_method_manager = wlr_input_method_manager_v2_create(dpy);
	text_input_manager = wlr_text_input_manager_v3_create(dpy);
	input_method_relay = input_method_relay_create();

	drwl_init();

	status_event_source = wl_event_loop_add_fd(wl_display_get_event_loop(dpy),
		STDIN_FILENO, WL_EVENT_READABLE, statusin, NULL);
	if ((sticktimer = wl_event_loop_add_timer(wl_display_get_event_loop(dpy), sticktick, NULL)))
		wl_event_source_timer_update(sticktimer, 1000);

	/* Make sure XWayland clients don't connect to the parent X server,
	 * e.g when running in the x11 backend or the wayland backend and the
	 * compositor has Xwayland support */
	unsetenv("DISPLAY");
#ifdef XWAYLAND
	/*
	 * Initialise the XWayland X server.
	 * It will be started when the first X client is started.
	 */
	if ((xwayland = wlr_xwayland_create(dpy, compositor, 1))) {
		wl_signal_add(&xwayland->events.ready, &xwayland_ready);
		wl_signal_add(&xwayland->events.new_surface, &new_xwayland_surface);

		setenv("DISPLAY", xwayland->display_name, 1);
	} else {
		fprintf(stderr, "failed to setup XWayland X server, continuing without it\n");
	}
#endif
}

int
menunotice(void *data)
{
	static const char msg[] = "Launching application menu...";
	if (menupending == 1) {
		menupending = 2;
		snprintf(notice, sizeof(notice), "%s", msg);
		drawbars();
		wl_event_source_timer_update(menutimer, 10000);
	} else if (menupending == 2 || !strcmp(notice, msg)) {
		menupending = 0;
		if (!strcmp(notice, msg)) {
			notice[0] = '\0';
			drawbars();
		}
	}
	return 0;
}

static LayerSurface *
launcher(void)
{
	Monitor *m;
	LayerSurface *l;
	int i;
	wl_list_for_each(m, &mons, link)
		for (i = 0; i < 4; i++)
			wl_list_for_each(l, &m->layers[i], link)
				if (l->layer_surface->namespace && !strcmp(l->layer_surface->namespace, "launcher"))
					return l;
	return NULL;
}

static void
execscoped(char **argv)
{
	static const char *const pre[] = { "systemd-run", "--user", "--scope", "--quiet", "--collect", "--slice=app.slice", "--" };
	const char *rt = getenv("XDG_RUNTIME_DIR");
	char bus[PATH_MAX];
	size_t n = 0, npre = sizeof(pre) / sizeof(pre[0]);
	while (argv[n])
		n++;
	if (rt && snprintf(bus, sizeof(bus), "%s/systemd/private", rt) < (int)sizeof(bus)
			&& access(bus, F_OK) == 0 && access("/usr/bin/systemd-run", X_OK) == 0) {
		char **all = calloc(npre + n + 1, sizeof(char *));
		if (all) {
			for (size_t i = 0; i < npre; i++)
				all[i] = (char *)pre[i];
			for (size_t i = 0; i < n; i++)
				all[npre + i] = argv[i];
			execv("/usr/bin/systemd-run", all);
			free(all);
		}
	}
	execvp(argv[0], argv);
}

static void
unprotect(void)
{
	int fd = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC);
	if (fd >= 0) {
		if (write(fd, "0", 1) < 0) {}
		close(fd);
	}
}

void
spawn(const Arg *arg)
{
	static const char *const fuzzelcmd[] = { "fuzzel", "--line-height=38px", "--lines=12", NULL };
	static const Arg direct = { .v = fuzzelcmd };
	static const char *const tinyfuzzelcmd[] = { "fuzzel", "--line-height=16px", "--lines=11", "--width=36",
		"--horizontal-pad=8", "--vertical-pad=4", "--inner-pad=2", NULL };
	static const Arg tinydirect = { .v = tinyfuzzelcmd };
	const char *const *argv = arg->v;
	const char *base = strrchr(argv[0], '/');
	int plain = (!strcmp(base ? base + 1 : argv[0], "tinyhat-menu") && !argv[1])
			|| (argv[1] && !strcmp(argv[1], "-c") && argv[2] && !strcmp(argv[2], "tinyhat-menu"));
	if (plain || !strcmp(base ? base + 1 : argv[0], "tinyhat-menu")
			|| (argv[1] && !strcmp(argv[1], "-c") && argv[2] && !strncmp(argv[2], "tinyhat-menu ", 13))) {
		if (plain && !menupending && !launcher())
			arg = selmon && TINY(selmon) ? &tinydirect : &direct;
		padhelpoffer();
		menupending = 1;
		if (!menutimer)
			menutimer = wl_event_loop_add_timer(event_loop, menunotice, NULL);
		wl_event_source_timer_update(menutimer, 200);
	}
	if (fork() == 0) {
		setpriority(PRIO_PROCESS, 0, 0);
		close(STDIN_FILENO);
		open("/dev/null", O_RDWR);
		dup2(STDERR_FILENO, STDOUT_FILENO);
		setsid();
		unprotect();
		unblocksignals();
		execscoped((char **)arg->v);
		die("dwl: execvp %s failed:", ((char **)arg->v)[0]);
	}
}

void
startdrag(struct wl_listener *listener, void *data)
{
	struct wlr_drag *drag = data;
	if (!drag->icon)
		return;

	drag->icon->data = &wlr_scene_drag_icon_create(drag_icon, drag->icon)->node;
	LISTEN_STATIC(&drag->icon->events.destroy, destroydragicon);
}

int
statusin(int fd, unsigned int mask, void *data)
{
	char status[PATH_MAX + 64];
	ssize_t n;
	int wallchanged = 0;

	if (mask & WL_EVENT_ERROR)
		die("status in event error");
	if (mask & WL_EVENT_HANGUP)
		wl_event_source_remove(status_event_source);

	n = read(fd, status, sizeof(status) - 1);
	if (n < 0 && errno != EWOULDBLOCK)
		die("read:");

	status[n] = '\0';
	for (char *line = status, *next; line && *line; line = next) {
		if ((next = strchr(line, '\n')))
			*next++ = '\0';
		if (!strncmp(line, "live ", 5))
			live = atoi(line + 5);
		else if (!strncmp(line, "rootcolor ", 10)) {
			unsigned long rgb = strtoul(line + 10, NULL, 16);
			float color[4] = { ((rgb >> 16) & 0xff) / 255.0f, ((rgb >> 8) & 0xff) / 255.0f, (rgb & 0xff) / 255.0f, 1.0f };
			wlr_scene_rect_set_color(root_bg, color);
			wallrgb = rgb & 0xffffff;
			wallchanged = 1;
		} else if (!strncmp(line, "wallpaper ", 10)) {
			char mode[16] = "", path[PATH_MAX] = "";
			if (sscanf(line + 10, "%15s %4095[^\n]", mode, path) == 2 && strcmp(mode, "none")) {
				snprintf(wallmode, sizeof(wallmode), "%s", mode);
				snprintf(wallpath, sizeof(wallpath), "%s", path);
				wallsmalldown = 0;
			} else {
				wallmode[0] = wallpath[0] = '\0';
			}
			wallchanged = 1;
		} else if (!strncmp(line, "helptext ", 9)) {
			snprintf(helppath, sizeof(helppath), "%s", strcmp(line + 9, "none") ? line + 9 : "");
			wallchanged = 1;
		} else if (!strncmp(line, "tray", 4) && (line[4] == ' ' || !line[4])) {
			trayline(line + 4);
		} else if (!strncmp(line, "notice", 6))
			snprintf(notice, sizeof(notice), "%s", line[6] ? line + 7 : "");
		else if (!strcmp(line, "togglelayout")) {
			if (selmon)
				togglelayout(NULL);
		} else {
			snprintf(stext, sizeof(stext), "%.255s", line);
			volumekeep();
		}
	}
	if (wallchanged)
		wallupdate();
	drawbars();
	tipupdate();

	return 0;
}

void
tag(const Arg *arg)
{
	Client *sel = focustop(selmon);
	if (onetag || !sel || (arg->ui & TAGMASK) == 0)
		return;

	sel->tags = arg->ui & TAGMASK;
	focusclient(focustop(selmon), 1);
	arrange(selmon);
	drawbars();
}

void
tagmon(const Arg *arg)
{
	Client *sel = focustop(selmon);
	if (sel)
		setmon(sel, dirtomon(arg->i), 0);
}

static int
soletiled(Client *c)
{
	Client *o;
	int n = 0;
	if (!c->mon || c->isfloating || c->isfullscreen || !c->mon->lt[c->mon->sellt]->arrange)
		return 0;
	wl_list_for_each(o, &clients, link)
		if (VISIBLEON(o, c->mon) && !o->isfloating && !o->isfullscreen)
			n++;
	return n == 1;
}

void
tile(Monitor *m)
{
	unsigned int mw, my, ty, g, r;
	int i, n = 0, th;
	Client *c;

	wl_list_for_each(c, &clients, link)
		if (VISIBLEON(c, m) && !c->isfloating && !c->isfullscreen)
			n++;
	if (n == 0)
		return;

	g = n > 1 ? gappx : 0;
	if (n > m->nmaster)
		mw = m->nmaster ? (int)roundf((m->w.width - 3 * g) * m->mfact) : 0;
	else
		mw = m->w.width - 2 * g;
	i = 0;
	my = ty = g;
	wl_list_for_each(c, &clients, link) {
		if (!VISIBLEON(c, m) || c->isfloating || c->isfullscreen)
			continue;
		c->bw = soletiled(c) ? 0 : borderpx;
		th = tabbed(c) ? tabheight(m) : 0;
		if (i < m->nmaster) {
			r = MIN(n, m->nmaster) - i;
			resize(c, (struct wlr_box){.x = m->w.x + g, .y = m->w.y + my + th, .width = mw,
				.height = (m->w.height - my - r * g) / r - th}, 0);
			my += c->geom.height + g + th;
		} else {
			r = n - i;
			resize(c, (struct wlr_box){.x = m->w.x + mw + (mw ? 2 * g : g), .y = m->w.y + ty + th,
				.width = m->w.width - mw - (mw ? 3 * g : 2 * g), .height = (m->w.height - ty - r * g) / r - th}, 0);
			ty += c->geom.height + g + th;
		}
		i++;
	}
}

void
togglebar(const Arg *arg)
{
	wlr_scene_node_set_enabled(&selmon->scene_buffer->node,
		!selmon->scene_buffer->node.enabled);
	arrangelayers(selmon);
	drawbars();
}

void
togglefloating(const Arg *arg)
{
	Client *sel = focustop(selmon);
	/* return if fullscreen */
	if (sel && !sel->isfullscreen)
		setfloating(sel, !sel->isfloating);
}

void
togglemaximize(const Arg *arg)
{
	Client *sel = focustop(selmon);
	if (sel)
		taskmaximize(&(Arg){.v = sel});
}

void
togglefullscreen(const Arg *arg)
{
	Client *sel = focustop(selmon);
	if (sel && !gamelocked(sel)) {
		sel->wasfullscreen = 0;
		setfullscreen(sel, !sel->isfullscreen);
	}
}

void
toggletag(const Arg *arg)
{
	uint32_t newtags;
	Client *sel = focustop(selmon);
	if (onetag || !sel || !(newtags = sel->tags ^ (arg->ui & TAGMASK)))
		return;

	sel->tags = newtags;
	focusclient(focustop(selmon), 1);
	arrange(selmon);
	drawbars();
}

void
toggletagstyle(const Arg *arg)
{
	if (onetag)
		return;
	graytags = !graytags;
	if (selmon && graytags) {
		graysaved = selmon->tagset[selmon->seltags];
		view(&(Arg){.ui = TAGMASK});
	} else if (selmon && selmon->tagset[selmon->seltags] == TAGMASK) {
		view(&(Arg){.ui = graysaved});
	}
	drawbars();
}

void
toggleview(const Arg *arg)
{
	uint32_t newtagset;
	if (onetag || !(newtagset = selmon ? selmon->tagset[selmon->seltags] ^ (arg->ui & TAGMASK) : 0))
		return;

	selmon->tagset[selmon->seltags] = newtagset;
	focusclient(focustop(selmon), 1);
	arrange(selmon);
	drawbars();
}

void
unlocksession(struct wl_listener *listener, void *data)
{
	SessionLock *lock = wl_container_of(listener, lock, unlock);
	destroylock(lock, 1);
}

void
unmaplayersurfacenotify(struct wl_listener *listener, void *data)
{
	LayerSurface *l = wl_container_of(listener, l, unmap);

	l->mapped = 0;
	wlr_scene_node_set_enabled(&l->scene->node, 0);
	if (l == exclusive_focus)
		exclusive_focus = NULL;
	if (l->layer_surface->output && (l->mon = l->layer_surface->output->data))
		arrangelayers(l->mon);
	if (l->layer_surface->surface == seat->keyboard_state.focused_surface)
		focusclient(focustop(selmon), 1);
	motionnotify(0, NULL, 0, 0, 0, 0);
}

void
unmapnotify(struct wl_listener *listener, void *data)
{
	/* Called when the surface is unmapped, and should no longer be shown. */
	Client *c = wl_container_of(listener, c, unmap);
	if (c == closingclient) {
		closingclient = NULL;
		if (!strncmp(notice, "Closing ", 8)) {
			notice[0] = '\0';
			drawbars();
		}
	}
	if (c == grabc) {
		cursor_mode = CurNormal;
		grabc = NULL;
		wlr_scene_node_set_enabled(&snapframe->node, 0);
	}
	if (c == dot.c)
		dothide();
	if (c == focused_client)
		focused_client = NULL;
	if (c == tabdrag.c)
		tabdrag.c = NULL;
	if (c == tabdrag.last)
		tabdrag.last = NULL;
	if (c->mon && c->mon->gameclient == c) {
		c->mon->gameclient = NULL;
		gameschedule(c->mon, GameEnterMs);
	}

	if (client_is_unmanaged(c)) {
		if (c == exclusive_focus) {
			exclusive_focus = NULL;
			focusclient(focustop(selmon), 1);
		}
	} else {
		wl_list_remove(&c->link);
		setmon(c, NULL, 0);
		wl_list_remove(&c->flink);
	}

	if (c->foreign_toplevel_handle) {
		wlr_ext_foreign_toplevel_handle_v1_destroy(c->foreign_toplevel_handle);
		c->foreign_toplevel_handle = NULL;
	}
#ifdef XWAYLAND
	if (c->type != XDGShell && c->capture.image_capture_scene_surface) {
		wlr_scene_node_destroy(&c->capture.image_capture_scene_surface->buffer->node);
		c->capture.image_capture_scene_surface = NULL;
	}
#endif

	wlr_scene_node_destroy(&c->image_capture_scene->tree.node);
	c->image_capture_scene = NULL;
	c->image_capture_source = NULL;
	wlr_scene_node_destroy(&c->scene->node);
	c->tab = NULL;
	c->tabtitle[0] = '\0';
	client_surface(c)->data = NULL;
	drawbars();
	motionnotify(0, NULL, 0, 0, 0, 0);
}

void
updatemons(struct wl_listener *listener, void *data)
{
	/*
	 * Called whenever the output layout changes: adding or removing a
	 * monitor, changing an output's mode or position, etc. This is where
	 * the change officially happens and we update geometry, window
	 * positions, focus, and the stored configuration in wlroots'
	 * output-manager implementation.
	 */
	struct wlr_output_configuration_v1 *config
			= wlr_output_configuration_v1_create();
	Client *c;
	struct wlr_output_configuration_head_v1 *config_head;
	struct wlr_box old;
	Monitor *m;

	/* First remove from the layout the disabled monitors */
	wl_list_for_each(m, &mons, link) {
		if (m->wlr_output->enabled)
			continue;
		config_head = wlr_output_configuration_head_v1_create(config, m->wlr_output);
		config_head->state.enabled = 0;
		if (m->asleep)
			continue;

		/* Remove this output from the layout to avoid cursor enter inside it */
		wlr_output_layout_remove(output_layout, m->wlr_output);
		closemon(m);
		m->m = m->w = (struct wlr_box){0};
	}
	/* Insert outputs that need to */
	wl_list_for_each(m, &mons, link) {
		if (m->wlr_output->enabled
				&& !wlr_output_layout_get(output_layout, m->wlr_output))
			wlr_output_layout_add_auto(output_layout, m->wlr_output);
	}

	/* Now that we update the output layout we can get its box */
	wlr_output_layout_get_box(output_layout, NULL, &sgeom);

	wlr_scene_node_set_position(&root_bg->node, sgeom.x, sgeom.y);
	wlr_scene_rect_set_size(root_bg, sgeom.width, sgeom.height);

	/* Make sure the clients are hidden when dwl is locked */
	wlr_scene_node_set_position(&locked_bg->node, sgeom.x, sgeom.y);
	wlr_scene_rect_set_size(locked_bg, sgeom.width, sgeom.height);

	wl_list_for_each(m, &mons, link) {
		if (!m->wlr_output->enabled)
			continue;
		config_head = wlr_output_configuration_head_v1_create(config, m->wlr_output);

		old = m->m;
		/* Get the effective monitor geometry to use for surfaces */
		wlr_output_layout_get_box(output_layout, m->wlr_output, &m->m);
		wlr_scene_output_set_position(m->scene_output, m->m.x, m->m.y);
		letterbox(m);
		m->w = m->m;

		wlr_scene_node_set_position(&m->fullscreen_bg->node, m->m.x, m->m.y);
		wlr_scene_rect_set_size(m->fullscreen_bg, m->m.width, m->m.height);

		if (m->lock_surface) {
			struct wlr_scene_tree *scene_tree = m->lock_surface->surface->data;
			wlr_scene_node_set_position(&scene_tree->node, m->m.x, m->m.y);
			wlr_session_lock_surface_v1_configure(m->lock_surface, m->m.width, m->m.height);
		}

		/* Calculate the effective monitor geometry to use for clients */
		arrangelayers(m);
		/* Don't move clients to the left output when plugging monitors */
		arrange(m);
		if (!gameswitching && !m->gamesaved && old.width > 0
				&& (m->m.width < old.width || m->m.height < old.height))
			fitclients(m);
		if (old.width > 0 && (m->m.width != old.width || m->m.height != old.height)) {
			wl_list_for_each(c, &clients, link) {
				struct wlr_box g;
				if (!c->recenter || c->mon != m)
					continue;
				c->recenter = 0;
				if (c->isfullscreen || !c->isfloating)
					continue;
				g = c->geom;
				g.x = m->w.x + MAX(0, (m->w.width - g.width) / 2);
				g.y = m->w.y + MAX(0, (m->w.height - g.height) / 2);
				resize(c, g, 0);
			}
		}
		/* make sure fullscreen clients have the right size */
		if ((c = focustop(m)) && c->isfullscreen)
			resize(c, m->m, 0);

		/* Try to re-set the gamma LUT when updating monitors,
		 * it's only really needed when enabling a disabled output, but meh. */
		m->gamma_lut_changed = 1;

		config_head->state.x = m->m.x;
		config_head->state.y = m->m.y;

		if (!selmon) {
			selmon = m;
		}
	}
	wallupdate();

	if (selmon && selmon->wlr_output->enabled) {
		wl_list_for_each(c, &clients, link) {
			if (!c->mon && client_surface(c)->mapped)
				setmon(c, selmon, c->tags);
		}
		focusclient(focustop(selmon), 1);
		if (selmon->lock_surface) {
			client_notify_enter(selmon->lock_surface->surface,
					seatkeyboard());
			client_activate_surface(selmon->lock_surface->surface, 1);
		}
	}

	if (stext[0] == '\0')
		strncpy(stext, "dwl-"VERSION, sizeof(stext));
	wl_list_for_each(m, &mons, link) {
		int th = tabheight(m);
		updatebar(m);
		drawbar(m);
		if (th != tabheight(m))
			arrange(m);
	}
	tabsupdate();

	/* FIXME: figure out why the cursor image is at 0,0 after turning all
	 * the monitors on.
	 * Move the cursor image where it used to be. It does not generate a
	 * wl_pointer.motion event for the clients, it's only the image what it's
	 * at the wrong position after all. */
	wlr_cursor_move(cursor, NULL, 0, 0);

	wlr_output_manager_v1_set_configuration(output_mgr, config);
}

void
updatebar(Monitor *m)
{
	size_t i;
	int rw, rh;
	char fontattrs[16];

	wlr_output_transformed_resolution(m->wlr_output, &rw, &rh);
	if (m->boxed)
		rw = (int)lroundf((float)m->m.width * m->wlr_output->scale);
	m->b.width = rw;
	m->b.real_width = (int)((float)m->b.width / m->wlr_output->scale);

	wlr_scene_node_set_enabled(&m->scene_buffer->node, m->wlr_output->enabled ? showbar : 0);

	for (i = 0; i < LENGTH(m->pool); i++)
		if (m->pool[i]) {
			wlr_buffer_drop(&m->pool[i]->base);
			m->pool[i] = NULL;
		}

	m->b.top = lowdpi(m);
	if (m->b.scale == m->wlr_output->scale && m->b.zoom == barzoom(m) && m->b.tiny == TINY(m) && m->drw) {
		m->b.real_height = (int)((float)(m->b.height + m->b.top) / m->wlr_output->scale);
		return;
	}

	drwl_font_destroy(m->drw->font);
	m->b.zoom = barzoom(m);
	snprintf(fontattrs, sizeof(fontattrs), "dpi=%.2f", 96. * m->wlr_output->scale * m->b.zoom);
	m->b.tiny = TINY(m);
	if (!(m->b.tiny ? drwl_font_create(m->drw, LENGTH(tinyfonts), tinyfonts, NULL)
			: drwl_font_create(m->drw, LENGTH(fonts), fonts, fontattrs)))
		die("Could not load font");

	m->b.scale = m->wlr_output->scale;
	m->lrpad = m->drw->font->height;
	m->b.height = m->drw->font->height + 2 + 2 * (m->b.tiny ? 2 : barvpad);
	if (m->b.scale > 1 && m->b.scale == (int)m->b.scale)
		m->b.height += ((int)m->b.scale - (m->b.height + m->b.top) % (int)m->b.scale) % (int)m->b.scale;
	m->b.real_height = (int)((float)(m->b.height + m->b.top) / m->wlr_output->scale);
}

void
updatetitle(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, set_title);
	if (c == focustop(c->mon))
		drawbars();
	else if (c->mon)
		tabupdate(c, focustop(selmon));

	if (c->foreign_toplevel_handle) {
		struct wlr_ext_foreign_toplevel_handle_v1_state foreign_toplevel_state = {
			.app_id = client_get_appid(c),
			.title = client_get_title(c),
		};
		wlr_ext_foreign_toplevel_handle_v1_update_state(c->foreign_toplevel_handle,
				&foreign_toplevel_state);
	}
}

void
urgent(struct wl_listener *listener, void *data)
{
	struct wlr_xdg_activation_v1_request_activate_event *event = data;
	Client *c = NULL;
	toplevel_from_wlr_surface(event->surface, &c, NULL);
	if (!c || c == focustop(selmon) || c->nofocus)
		return;
	if (client_surface(c)->mapped && c->maptime && nowms() - c->maptime < 3000 && !c->isminimized) {
		if (c->mon)
			selmon = c->mon;
		focusclient(c, 1);
		if (!c->isfullscreen)
			wlr_scene_node_raise_to_top(&c->scene->node);
		drawbars();
		return;
	}

	c->isurgent = 1;
	drawbars();

	if (client_surface(c)->mapped)
		client_set_border_color(c, (float[])COLOR(colors[SchemeUrg][ColBorder]));
}

void
view(const Arg *arg)
{
	if (onetag || !selmon || (arg->ui & TAGMASK) == selmon->tagset[selmon->seltags])
		return;
	selmon->seltags ^= 1; /* toggle sel tagset */
	if (arg->ui & TAGMASK)
		selmon->tagset[selmon->seltags] = arg->ui & TAGMASK;
	focusclient(focustop(selmon), 1);
	arrange(selmon);
	drawbars();
}

void
virtualkeyboard(struct wl_listener *listener, void *data)
{
	struct wlr_virtual_keyboard_v1 *kb = data;
	/* virtual keyboards shouldn't share keyboard group */
	KeyboardGroup *group = createkeyboardgroup();
	group->virtual_keyboard = &kb->keyboard;
	/* Set the keymap to match the group keymap */
	wlr_keyboard_set_keymap(&kb->keyboard, group->wlr_group->keyboard.keymap);
	LISTEN(&kb->keyboard.base.events.destroy, &group->destroy, destroykeyboardgroup);

	/* Add the new keyboard to the group */
	wlr_keyboard_group_add_keyboard(group->wlr_group, &kb->keyboard);
	wlr_seat_set_keyboard(seat, &kb_group->wlr_group->keyboard);
	wlr_seat_set_capabilities(seat, seat->capabilities | WL_SEAT_CAPABILITY_KEYBOARD);
}

void
virtualpointer(struct wl_listener *listener, void *data)
{
	struct wlr_virtual_pointer_v1_new_pointer_event *event = data;
	struct wlr_input_device *device = &event->new_pointer->pointer.base;

	wlr_cursor_attach_input_device(cursor, device);
	if (event->suggested_output)
		wlr_cursor_map_input_to_output(cursor, device, event->suggested_output);
	wlr_seat_set_capabilities(seat, seat->capabilities | WL_SEAT_CAPABILITY_POINTER);
}

Monitor *
xytomon(double x, double y)
{
	struct wlr_output *o = wlr_output_layout_output_at(output_layout, x, y);
	return o ? o->data : NULL;
}

/* Whether there is nothing but the background under (x, y) */
int
ondesktop(double x, double y)
{
	int layer;

	for (layer = NUM_LAYERS - 1; layer > LyrBg; layer--)
		if (wlr_scene_node_at(&layers[layer]->node, x, y, NULL, NULL))
			return 0;
	return 1;
}

void
xytonode(double x, double y, struct wlr_surface **psurface,
		Client **pc, LayerSurface **pl, double *nx, double *ny)
{
	struct wlr_scene_node *node;
	struct wlr_surface *surface = NULL;
	struct wlr_scene_surface *scene_surface = NULL;
	struct wlr_scene_buffer *buffer;
	Client *tab = NULL;
	int layer;

	for (layer = NUM_LAYERS - 1; !surface && !tab && layer >= 0; layer--) {
		if (layer == LyrIMPopup ||
				!(node = wlr_scene_node_at(&layers[layer]->node, x, y, nx, ny)))
			continue;

		if (node->type == WLR_SCENE_NODE_BUFFER) {
			buffer = wlr_scene_buffer_from_node(node);
			if (buffer->point_accepts_input == tabacceptsinput) {
				tab = node->data;
				continue;
			}
			scene_surface = wlr_scene_surface_try_from_buffer(buffer);
			if (!scene_surface) continue;
			surface = scene_surface->surface;
			if ((layer == LyrTile || layer == LyrFloat) && inbar(x, y)) {
				Client *c = NULL;
				toplevel_from_wlr_surface(surface, &c, NULL);
				if (c && surface == client_surface(c) && (x < c->geom.x || x >= c->geom.x + c->geom.width
						|| y < c->geom.y || y >= c->geom.y + c->geom.height))
					surface = NULL;
			}
		}
	}

	if (psurface) *psurface = surface;
	if (tab) {
		if (pc)
			*pc = tab;
	} else {
		toplevel_from_wlr_surface(surface, pc, pl);
	}
}

int
inbar(double x, double y)
{
	Monitor *m;
	wl_list_for_each(m, &mons, link)
		if (m->scene_buffer->node.enabled && x >= m->m.x && x < m->m.x + m->m.width
				&& y >= m->m.y + (topbar ? 0 : m->m.height - m->b.real_height)
				&& y < m->m.y + (topbar ? m->b.real_height : m->m.height))
			return 1;
	return 0;
}

void
zoom(const Arg *arg)
{
	Client *c, *sel = focustop(selmon);

	if (!sel || !selmon || !selmon->lt[selmon->sellt]->arrange || sel->isfloating)
		return;

	/* Search for the first tiled window that is not sel, marking sel as
	 * NULL if we pass it along the way */
	wl_list_for_each(c, &clients, link) {
		if (VISIBLEON(c, selmon) && !c->isfloating) {
			if (c != sel)
				break;
			sel = NULL;
		}
	}

	/* Return if no other tiled window was found */
	if (&c->link == &clients)
		return;

	/* If we passed sel, move c to the front; otherwise, move sel to the
	 * front */
	if (!sel)
		sel = c;
	wl_list_remove(&sel->link);
	wl_list_insert(&clients, &sel->link);

	focusclient(sel, 1);
	arrange(selmon);
}

#ifdef XWAYLAND
void
activatex11(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, activate);

	/* Only "managed" windows can be activated */
	if (!client_is_unmanaged(c))
		wlr_xwayland_surface_activate(c->surface.xwayland, 1);
}

void
associatex11(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, associate);

	LISTEN(&client_surface(c)->events.map, &c->map, mapnotify);
	LISTEN(&client_surface(c)->events.unmap, &c->unmap, unmapnotify);
	LISTEN(&client_surface(c)->events.commit, &c->commit, commitx11);
}

void
configurex11(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, configure);
	struct wlr_xwayland_surface_configure_event *event = data;
	if (!client_surface(c) || !client_surface(c)->mapped
			|| client_is_unmanaged(c)) {
		wlr_xwayland_surface_configure(c->surface.xwayland,
				event->x, event->y, event->width, event->height);
		return;
	}
	if (c->isfullscreen) {
		resize(c, c->geom, 0);
		return;
	}
	if ((c->isfloating && c != grabc) || !c->mon->lt[c->mon->sellt]->arrange) {
		resize(c, (struct wlr_box){.x = event->x - c->bw,
				.y = event->y - c->bw, .width = event->width + c->bw * 2,
				.height = event->height + c->bw * 2}, 0);
	} else {
		arrange(c->mon);
	}
}

void
createnotifyx11(struct wl_listener *listener, void *data)
{
	struct wlr_xwayland_surface *xsurface = data;
	Client *c;

	/* Allocate a Client for this surface */
	c = xsurface->data = ecalloc(1, sizeof(*c));
	c->surface.xwayland = xsurface;
	c->type = X11;
	c->bw = client_is_unmanaged(c) ? 0 : borderpx;

	/* Listen to the various events it can emit */
	LISTEN(&xsurface->events.associate, &c->associate, associatex11);
	LISTEN(&xsurface->events.destroy, &c->destroy, destroynotify);
	LISTEN(&xsurface->events.dissociate, &c->dissociate, dissociatex11);
	LISTEN(&xsurface->events.request_activate, &c->activate, activatex11);
	LISTEN(&xsurface->events.request_configure, &c->configure, configurex11);
	LISTEN(&xsurface->events.request_fullscreen, &c->fullscreen, fullscreennotify);
	LISTEN(&xsurface->events.set_geometry, &c->set_geometry, setgeometryx11);
	LISTEN(&xsurface->events.set_hints, &c->set_hints, sethints);
	LISTEN(&xsurface->events.set_title, &c->set_title, updatetitle);
}

void
dissociatex11(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, dissociate);
	wl_list_remove(&c->map.link);
	wl_list_remove(&c->unmap.link);
	wl_list_remove(&c->commit.link);
}

void
commitx11(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, commit);

	if (c->isfullscreen && client_surface(c)->mapped)
		fsoffset(c);
}

void
setgeometryx11(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, set_geometry);

	if (!client_is_unmanaged(c) || !client_surface(c)
			|| !client_surface(c)->mapped)
		return;

	client_get_geometry(c, &c->geom);
	wlr_scene_node_set_position(&c->scene->node, c->geom.x, c->geom.y);
}

void
sethints(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, set_hints);
	struct wlr_surface *surface = client_surface(c);
	if (c == focustop(selmon) || !c->surface.xwayland->hints)
		return;

	c->isurgent = xcb_icccm_wm_hints_get_urgency(c->surface.xwayland->hints);
	drawbars();

	if (c->isurgent && surface && surface->mapped)
		client_set_border_color(c, (float[])COLOR(colors[SchemeUrg][ColBorder]));
}

void
xwaylandready(struct wl_listener *listener, void *data)
{
	struct wlr_xcursor *xcursor;

	/* assign the one and only seat */
	wlr_xwayland_set_seat(xwayland, seat);

	/* Set the default XWayland cursor to match the rest of dwl. */
	if ((xcursor = wlr_xcursor_manager_get_xcursor(cursor_mgr, "default", 1)))
		wlr_xwayland_set_cursor(xwayland, wlr_xcursor_image_get_buffer(xcursor->images[0]),
				xcursor->images[0]->hotspot_x, xcursor->images[0]->hotspot_y);
}
#endif

int
main(int argc, char *argv[])
{
	char *startup_cmd = NULL;
	int c;

	setpriority(PRIO_PROCESS, 0, -15);

	while ((c = getopt(argc, argv, "s:hdvp1")) != -1) {
		if (c == 'p') {
			confunset(&conf);
			confdef.sloppy = sloppyfocus;
			confdef.border = (int)borderpx;
			confdef.gap = (int)gappx;
			confdef.showbar = showbar;
			confdef.topbar = topbar;
			confdef.rate = repeat_rate;
			confdef.delay = repeat_delay;
			confload(0);
			if (helptextbuf)
				fputs(helptextbuf, stdout);
			return helptextbuf ? EXIT_SUCCESS : EXIT_FAILURE;
		} else if (c == 's')
			startup_cmd = optarg;
		else if (c == '1')
			oneprogram = 1;
		else if (c == 'd')
			log_level = WLR_DEBUG;
		else if (c == 'v')
			die("dwl " VERSION);
		else
			goto usage;
	}
	if (optind < argc || (oneprogram && !startup_cmd))
		goto usage;
	if (oneprogram)
		showbar = 0;

	/* Wayland requires XDG_RUNTIME_DIR for creating its communications socket */
	if (!getenv("XDG_RUNTIME_DIR"))
		die("XDG_RUNTIME_DIR must be set");
	setup();
	run(startup_cmd);
	cleanup();
	return EXIT_SUCCESS;

usage:
	die("Usage: %s [-v] [-d] [-p] [-1] [-s startup command]", argv[0]);
}
