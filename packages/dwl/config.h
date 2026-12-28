/* Taken from https://github.com/djpohly/dwl/issues/466 */
#define COLOR(hex)    { ((hex >> 24) & 0xFF) / 255.0f, \
                        ((hex >> 16) & 0xFF) / 255.0f, \
                        ((hex >> 8) & 0xFF) / 255.0f, \
                        (hex & 0xFF) / 255.0f }
/* appearance */
static int sloppyfocus               = 0;  /* focus follows mouse */
static const int bypass_surface_visibility = 0;  /* 1 means idle inhibitors will disable idle tracking even if it's surface isn't visible  */
static unsigned int borderpx         = 2;  /* border pixel of windows */
static unsigned int gappx            = 6;  /* gap between windows */
static const int snapedge                  = 8;
static const int snapcorner                = 96;
static const float snapalpha               = 0.25f;
static const unsigned int snap             = 0;
static const int barvpad                   = 4;  /* vertical padding in the bar */
static int showbar                   = 1; /* 0 means no bar */
static int topbar                    = 1; /* 0 means bottom bar */
static const char *fonts[]                 = {"JetBrains Mono NL:size=10"};
static const char *tinyfonts[]             = {"Terminus:pixelsize=12:antialias=false"};
#define TINYFONTS                         "/etc/tinyhat/fonts-tiny.conf"
static const char *cursor_theme            = "Vanilla-DMZ";
static const int gamenice                  = -10;
static const char *const gameprograms[]    = { "dosbox-x", "scummvm", "x64sc", "x128", "xvic", "zsnes", "zsnes-bin",
	"mgba", "mgba-bin", "tic80", "love", "pyxel", "tinyhat-retro", "fuse", "godot" };
static const float rootcolor[]             = COLOR(0x1a1b26ff);
static const uint32_t tagcolor             = 0x383b45ff;
static const uint32_t tagselcolor          = 0x4c505dff;
static const uint32_t tagselfg             = 0xffffffff;
/* This conforms to the xdg-protocol. Set the alpha to zero to restore the old behavior */
static const float fullscreen_bg[]         = {0.0f, 0.0f, 0.0f, 1.0f}; /* You can also use glsl colors */
static uint32_t colors[][3]                = {
    /*               fg          bg          border    */
    [SchemeNorm] = { 0xc0caf5ff, 0x292e42ff, 0x414868ff },
    [SchemeSel]  = { 0x1a1b26ff, 0x1a9e96ff, 0x1a9e96ff },
    [SchemeUrg]  = { 0x1a1b26ff, 0xf7768eff, 0xf7768eff },
    [SchemeTask]      = { 0xc0caf5ff, 0x343b58ff, 0x343b58ff },
    [SchemeTaskSel]   = { 0xffffffff, 0x414868ff, 0x414868ff },
    [SchemeTaskHover] = { 0xffffffff, 0x4a5275ff, 0x4a5275ff },
    [SchemeTaskMin]   = { 0x737aa2ff, 0x2f344bff, 0x2f344bff },
    [SchemeStatus]    = { 0x7dcfffff, 0x292e42ff, 0x414868ff },
};
#ifndef HAT_COLOR
#define HAT_COLOR 0x922424
#endif
#ifndef HAT_HIGHLIGHT_COLOR
#define HAT_HIGHLIGHT_COLOR 0xf7768e
#endif
#define HATHIGHLIGHT      ((uint32_t)HAT_HIGHLIGHT_COLOR << 8 | 0xff)
#define HATRGBA           ((uint32_t)HAT_COLOR << 8 | 0xff)
#define TABRGBA           0xffcb00ff
#define TABCH(to, n, s)   (((TABRGBA >> (s) & 0xff) * (16 - (n)) + ((uint32_t)(to) >> (s) & 0xff) * (n)) / 16 << (s))
#define TABMIX(to, n)     (TABCH(to, n, 24) | TABCH(to, n, 16) | TABCH(to, n, 8) | 0xff)
static const uint32_t tabcolors[][7]       = {
    [SchemeNorm] = { TABMIX(0x1a1b26ff, 9), TABMIX(0x1a1b26ff, 12), 0xe6e0ccff, TABMIX(0x1a1b26ff, 6), TABMIX(0x000000ff, 12), TABMIX(0x000000ff, 13), 0x414868ff },
    [SchemeSel]  = { TABRGBA, TABMIX(0x000000ff, 2), 0x000000ff, TABMIX(0xffffffff, 9), TABMIX(0x000000ff, 5), TABMIX(0x000000ff, 9), 0x1a9e96ff },
    [SchemeUrg]  = { 0xffb0b0ff, 0xf07a7aff, 0x000000ff, 0xffdcdcff, 0xb84a4aff, 0x6e2020ff, 0xf7768eff },
};

/* tagging */
static char *tags[] = { "1", "2", "3", "4" };

/* logging */
static int log_level = WLR_ERROR;

static const Rule rules[] = {
    /* app_id             title       tags mask     isfloating   monitor */
    { "dosbox-x",         NULL,       0,            1,           -1 },
    { NULL,               "ScummVM",  0,            1,           -1 },
    { NULL,               "ZSNES",    0,            1,           -1 },
    { NULL,               "TIC-80",   0,            1,           -1 },
    { NULL,               "Tiny Hat", 0,            1,           -1 },
    { NULL,               "Fasttracker II", 0,      1,           -1 },
};

/* layout(s) */
static const Layout layouts[] = {
    /* symbol     arrange function */
    { "><>",      NULL },    /* no layout function means floating behavior */
    { "[]=",      tile },
};

/* monitors */
/* (x=-1, y=-1) is reserved as an "autoconfigure" monitor position indicator
 * WARNING: negative values other than (-1, -1) cause problems with Xwayland clients due to
 * https://gitlab.freedesktop.org/xorg/xserver/-/issues/899 */
static const MonitorRule monrules[] = {
   /* name        mfact  nmaster scale layout       rotate/reflect                x    y
    * example of a HiDPI laptop monitor:
    { "eDP-1",    0.5f,  1,      2,    &layouts[0], WL_OUTPUT_TRANSFORM_NORMAL,   -1,  -1 }, */
    { NULL,       0.55f, 1,      0,    &layouts[0], WL_OUTPUT_TRANSFORM_NORMAL,   -1,  -1 },
    /* default monitor rule: can be changed but cannot be eliminated; at least one monitor rule must exist */
};

/* keyboard */
static const struct xkb_rule_names xkb_rules = {
    /* can specify fields: rules, model, layout, variant, options */
    /* example:
    .options = "ctrl:nocaps",
    */
    .options = NULL,
};

static int repeat_rate = 25;
static int repeat_delay = 600;

/* Trackpad */
static const int tap_to_click = 1;
static const int tap_and_drag = 1;
static const int drag_lock = 1;
static const int natural_scrolling = 0;
static const int disable_while_typing = 1;
static const int left_handed = 0;
static const int middle_button_emulation = 0;
/* You can choose between:
LIBINPUT_CONFIG_SCROLL_NO_SCROLL
LIBINPUT_CONFIG_SCROLL_2FG
LIBINPUT_CONFIG_SCROLL_EDGE
LIBINPUT_CONFIG_SCROLL_ON_BUTTON_DOWN
*/
static const enum libinput_config_scroll_method scroll_method = LIBINPUT_CONFIG_SCROLL_2FG;

/* You can choose between:
LIBINPUT_CONFIG_CLICK_METHOD_NONE
LIBINPUT_CONFIG_CLICK_METHOD_BUTTON_AREAS
LIBINPUT_CONFIG_CLICK_METHOD_CLICKFINGER
*/
static const enum libinput_config_click_method click_method = LIBINPUT_CONFIG_CLICK_METHOD_BUTTON_AREAS;

/* You can choose between:
LIBINPUT_CONFIG_SEND_EVENTS_ENABLED
LIBINPUT_CONFIG_SEND_EVENTS_DISABLED
LIBINPUT_CONFIG_SEND_EVENTS_DISABLED_ON_EXTERNAL_MOUSE
*/
static const uint32_t send_events_mode = LIBINPUT_CONFIG_SEND_EVENTS_ENABLED;

/* You can choose between:
LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT
LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE
*/
static const enum libinput_config_accel_profile accel_profile = LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE;
static const double accel_speed = 0.0;

/* You can choose between:
LIBINPUT_CONFIG_TAP_MAP_LRM -- 1/2/3 finger tap maps to left/right/middle
LIBINPUT_CONFIG_TAP_MAP_LMR -- 1/2/3 finger tap maps to left/middle/right
*/
static const enum libinput_config_tap_button_map button_map = LIBINPUT_CONFIG_TAP_MAP_LRM;

/* If you want to use the windows key for MODKEY, use WLR_MODIFIER_LOGO */
#define MODKEY WLR_MODIFIER_LOGO

#define TAGKEYS(KEY,SKEY,TAG) \
    { MODKEY,                    KEY,            view,            {.ui = 1 << TAG} }, \
    { MODKEY|WLR_MODIFIER_CTRL,  KEY,            toggleview,      {.ui = 1 << TAG} }, \
    { MODKEY|WLR_MODIFIER_SHIFT, SKEY,           tag,             {.ui = 1 << TAG} }, \
    { MODKEY|WLR_MODIFIER_CTRL|WLR_MODIFIER_SHIFT,SKEY,toggletag, {.ui = 1 << TAG} }

/* helper for spawning shell commands in the pre dwm-5.0 fashion */
#define SHCMD(cmd) { .v = (const char*[]){ "/bin/sh", "-c", cmd, NULL } }

/* commands */
static const char *termcmd[] = { "tinyhat-term", NULL };
static const char *filescmd[] = { "tinyhat-files", NULL };
static const char *codecmd[] = { "tinyhat-code", NULL };
static const char *fennelcmd[] = { "tinyhat-fennel", NULL };
static const char *gbacmd[] = { "tinyhat-gba", NULL };
static const char *snesdevcmd[] = { "tinyhat-snesdev", NULL };
static const char *c64devcmd[] = { "tinyhat-c64dev", NULL };
static const char *bluetoothcmd[] = { "tiny-tooth", NULL };
static const char *octocmd[] = { "tinyhat-run", "-l", "octo-de", NULL };
static const char *scummvmcmd[] = { "tinyhat-run", "-l", "tinyhat-scummvm", NULL };
static const char *scangamescmd[] = { "tinyhat-scan-games", "-f", NULL };
static const char *playcmd[] = { "tinyhat-run", "-l", "tinyhat-play", NULL };
static const char *vicemd[] = { "tinyhat-run", "-l", "tinyhat-emulate", "c64", NULL };
static const char *dosboxcmd[] = { "tinyhat-run", "-l", "tinyhat-dosbox", NULL };
static const char *zsnescmd[] = { "tinyhat-run", "-l", "zsnes", NULL };
static const char *tic80cmd[] = { "tinyhat-run", "-l", "tic80", NULL };
static const char *screenshotcmd[] = { "tinyhat-screenshot", NULL };
static const char *browsercmd[] = { "tinyhat-run", "-n", "TinySurf", "tinysurf", NULL };
static const char *watcomcmd[] = { "tinyhat-watcom", NULL };
static const char *bookcmd[] = { "tinyhat-book", NULL };
static const char *adventurecmd[] = { "tinyhat-adventure", NULL };
static const char *introcmd[] = { "tinyhat-intro", NULL };
static const char *pyxelcmd[] = { "tinyhat-pyxel", NULL };
static const char *wificmd[] = { "tinyhat-wifi", NULL };
static const char *soundscmd[] = { "tinyhat-sounds", NULL };
static const char *runcmd[] = { "tinyhat-run", NULL };
static const char *librespritecmd[] = { "tinyhat-run", "-g", "-n", "LibreSprite", "libresprite", NULL };
static const char *keyboardcmd[] = { "tinyhat-keyboard", NULL };
static const char *sharecmd[] = { "tinyhat-share", NULL };
static const char *lockcmd[] = { "tinyhat-lock", NULL };
static const char *menucmd[] = { "tinyhat-menu", NULL };
static const char *barmenucmd[] = { "tinyhat-menu", "--from-bar", NULL };
static const char *resolutioncmd[] = { "tinyhat-resolution", "--from-bar", NULL };
static const char *poweroffcmd[] = { "poweroff", NULL };
static const char *rebootcmd[] = { "reboot", "--no-wall", NULL };
static const char *brightup[] = { "tinyhat-brightness", "up", NULL };
static const char *brightdown[] = { "tinyhat-brightness", "down", NULL };

static const Key keys[] = {
    /* Note that Shift changes certain key codes: 2 -> at, etc. */
    /* modifier                  key                  function          argument */
    { MODKEY,                    XKB_KEY_p,           spawn,            {.v = menucmd} },
    { MODKEY,                    XKB_KEY_Return,      spawn,            {.v = termcmd} },
    { MODKEY|WLR_MODIFIER_SHIFT, XKB_KEY_Return,      zoom,             {0} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_8,  spawn,            {.v = tic80cmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_r,  spawn,            {.v = termcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_c,  spawn,            {.v = codecmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_f,  spawn,            {.v = fennelcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_g,  spawn,            {.v = gbacmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_j,  spawn,            {.v = snesdevcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_u,  spawn,            {.v = c64devcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_n,  spawn,            {.v = playcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_i,  spawn,            {.v = librespritecmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_s,  spawn,            {.v = scummvmcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_h,  spawn,            {.v = sharecmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_b,  spawn,            {.v = bluetoothcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_d,  spawn,            {.v = dosboxcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_x,  spawn,            {.v = introcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_p,  spawn,            {.v = pyxelcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_z,  spawn,            {.v = zsnescmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_t,  spawn,            {.v = browsercmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_a,  spawn,            {.v = scangamescmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_v,  spawn,            {.v = vicemd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_0,  spawn,            {.v = octocmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_e,  spawn,            {.v = watcomcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_o,  spawn,            {.v = bookcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_w,  spawn,            {.v = wificmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_y,  spawn,            {.v = soundscmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_m,  spawn,            {.v = adventurecmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_k,  spawn,            {.v = keyboardcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_l,  spawn,            {.v = lockcmd} },
    { MODKEY,                    XKB_KEY_l,           spawn,            {.v = lockcmd} },
    { WLR_MODIFIER_ALT,          XKB_KEY_space,       spawn,            {.v = menucmd} },
    { WLR_MODIFIER_ALT|WLR_MODIFIER_SHIFT, XKB_KEY_W, killclient,       {0} },
    { WLR_MODIFIER_ALT,          XKB_KEY_F4,          killclient,       {0} },
    { WLR_MODIFIER_ALT,          XKB_KEY_F2,          spawn,            {.v = runcmd} },
    { MODKEY,                    XKB_KEY_r,           spawn,            {.v = runcmd} },
    { WLR_MODIFIER_ALT|WLR_MODIFIER_SHIFT, XKB_KEY_F, togglefullscreen, {0} },
    { WLR_MODIFIER_ALT|WLR_MODIFIER_SHIFT, XKB_KEY_S, trayclicklast,   {0} },
    { 0,                         XKB_KEY_XF86AudioRaiseVolume, volumestep, {.i = 5} },
    { 0,                         XKB_KEY_XF86AudioLowerVolume, volumestep, {.i = -5} },
    { 0,                         XKB_KEY_XF86AudioMute, volumestep,     {.i = 0} },
    { 0,                         XKB_KEY_XF86MonBrightnessUp, spawn,    {.v = brightup} },
    { 0,                         XKB_KEY_XF86MonBrightnessDown, spawn,  {.v = brightdown} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_Up, volumestep,       {.i = 5} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_Down, volumestep,     {.i = -5} },
    { WLR_MODIFIER_ALT,          XKB_KEY_Tab,         altab,            {.i = +1} },
    { WLR_MODIFIER_ALT|WLR_MODIFIER_SHIFT, XKB_KEY_ISO_Left_Tab, altab, {.i = -1} },
    { MODKEY,                    XKB_KEY_j,           focusstack,       {.i = +1} },
    { MODKEY,                    XKB_KEY_k,           focusstack,       {.i = -1} },
    { MODKEY,                    XKB_KEY_i,           incnmaster,       {.i = +1} },
    { MODKEY,                    XKB_KEY_d,           showdesktop,      {0} },
    { MODKEY|WLR_MODIFIER_SHIFT, XKB_KEY_H,           setmfact,         {.f = -0.05f} },
    { MODKEY|WLR_MODIFIER_SHIFT, XKB_KEY_L,           setmfact,         {.f = +0.05f} },
    { MODKEY,                    XKB_KEY_Tab,         view,             {0} },
    { MODKEY|WLR_MODIFIER_SHIFT, XKB_KEY_c,           killclient,       {0} },
    { MODKEY,                    XKB_KEY_t,           setlayout,        {.v = &layouts[1]} },
    { MODKEY,                    XKB_KEY_f,           setlayout,        {.v = &layouts[0]} },
    { MODKEY,                    XKB_KEY_e,           spawn,            {.v = filescmd} },
    { MODKEY,                    XKB_KEY_space,       spawn,            {.v = menucmd} },
    { 0,                         XKB_KEY_Menu,        spawn,            {.v = menucmd} },
    { 0,                         XKB_KEY_Print,       spawn,            {.v = screenshotcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT|WLR_MODIFIER_SHIFT, XKB_KEY_Q, spawn, {.v = poweroffcmd} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT, XKB_KEY_Delete, spawn,        {.v = rebootcmd} },
    { MODKEY|WLR_MODIFIER_CTRL,  XKB_KEY_space,       setlayout,        {0} },
    { MODKEY|WLR_MODIFIER_SHIFT, XKB_KEY_space,       togglefloating,   {0} },
    { MODKEY,                    XKB_KEY_Left,        snapside,           {.i = WLR_DIRECTION_LEFT} },
    { MODKEY,                    XKB_KEY_Right,       snapside,           {.i = WLR_DIRECTION_RIGHT} },
    { MODKEY,                    XKB_KEY_Up,          snapside,           {.i = WLR_DIRECTION_UP} },
    { MODKEY,                    XKB_KEY_Down,        snapside,           {.i = WLR_DIRECTION_DOWN} },
    { WLR_MODIFIER_ALT|WLR_MODIFIER_SHIFT, XKB_KEY_M, togglemaximize,   {0} },
    { WLR_MODIFIER_ALT|WLR_MODIFIER_SHIFT, XKB_KEY_T, toggletabs,       {0} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT|WLR_MODIFIER_SHIFT, XKB_KEY_Left, tagstep, {.i = -1} },
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT|WLR_MODIFIER_SHIFT, XKB_KEY_Right, tagstep, {.i = +1} },
    { MODKEY,                    XKB_KEY_0,           view,             {.ui = ~0} },
    { MODKEY|WLR_MODIFIER_SHIFT, XKB_KEY_0,           tag,              {.ui = ~0} },
    { MODKEY,                    XKB_KEY_comma,       focusmon,         {.i = WLR_DIRECTION_LEFT} },
    { MODKEY,                    XKB_KEY_period,      focusmon,         {.i = WLR_DIRECTION_RIGHT} },
    { MODKEY|WLR_MODIFIER_SHIFT, XKB_KEY_less,        tagmon,           {.i = WLR_DIRECTION_LEFT} },
    { MODKEY|WLR_MODIFIER_SHIFT, XKB_KEY_greater,     tagmon,           {.i = WLR_DIRECTION_RIGHT} },
    TAGKEYS(          XKB_KEY_1, XKB_KEY_1,                             0),
    TAGKEYS(          XKB_KEY_2, XKB_KEY_2,                             1),
    TAGKEYS(          XKB_KEY_3, XKB_KEY_3,                             2),
    TAGKEYS(          XKB_KEY_4, XKB_KEY_4,                             3),
    { MODKEY|WLR_MODIFIER_SHIFT, XKB_KEY_q,           quit,             {0} },

    /* Ctrl-Alt-Backspace and Ctrl-Alt-Fx used to be handled by X server */
    { WLR_MODIFIER_CTRL|WLR_MODIFIER_ALT,XKB_KEY_BackSpace, quit, {0} },
};

static const Button buttons[] = {
    { ClkLtSymbol, 0,      BTN_LEFT,   togglelayout,   {0} },
    { ClkBorder,   0,      BTN_LEFT,   toggletabs,     {0} },
    { ClkTab,      0,      BTN_LEFT,   tabpress,       {0} },
    { ClkTab,      WLR_MODIFIER_SHIFT, BTN_LEFT, tabslide, {0} },
    { ClkTab,      0,      BTN_MIDDLE, taskclose,      {0} },
    { ClkTitle,    0,      BTN_LEFT,   taskmaximize,   {0} },
    { ClkTitle,    0,      BTN_MIDDLE, taskclose,      {0} },
    { ClkTitle,    0,      BTN_RIGHT,  taskclick,      {0} },
    { ClkRoot,     0,      BTN_RIGHT,  rootright,      {0} },
    { ClkMenu,     0,      BTN_LEFT,   spawn,          {.v = barmenucmd} },
    { ClkMenu,     0,      BTN_RIGHT,  spawn,          {.v = resolutioncmd} },
    { ClkMenu,     0,      BTN_MIDDLE, togglehatcolor, {0} },
    { ClkClient,   MODKEY, BTN_LEFT,   moveresize,     {.ui = CurMove} },
    { ClkClient,   MODKEY, BTN_MIDDLE, killclient,     {0} },
    { ClkClient,   MODKEY, BTN_RIGHT,  moveresize,     {.ui = CurResize} },
    { ClkClient,   WLR_MODIFIER_ALT, BTN_LEFT,  moveresize, {.ui = CurMove} },
    { ClkClient,   WLR_MODIFIER_ALT, BTN_RIGHT, moveresize, {.ui = CurResize} },
    { ClkTagBar,   0,      BTN_LEFT,   view,           {0} },
    { ClkTagBar,   0,      BTN_RIGHT,  toggletagstyle, {0} },
    { ClkTagBar,   MODKEY, BTN_LEFT,   tag,            {0} },
    { ClkTagBar,   MODKEY, BTN_RIGHT,  toggletag,      {0} },
};

static const Axis axes[] = {
    {0},
};
