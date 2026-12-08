// Robot Fight: a small fighting game in Brim, a dialect of C.
// Press Ctrl+Space in this editor to build, or press it twice in rapid succession to build and run.
// Brim extras used here: const NAME = value, defer, or, cstr, for-each loops and println.
// Music and sound effects come from FluidSynth and the General MIDI soundfont, played through SDL and PipeWire.
#pragma comment(lib, "SDL3")
#pragma comment(lib, "fluidsynth")
#include <SDL3/SDL.h>
#include <fluidsynth.h>

const W = 320;
const H = 180;
const FLOOR = 156;
const TOP = 24;
const MAX_STARS = 32;
const MAX_HATS = 8;
const MAX_BITS = 160;
const CELL = 6;
const ROBOT_W = 7 * CELL;
const ROBOT_H = 9 * CELL;

typedef struct {
    float x, y, vx, vy, spin;
    bool alive;
} Shot;

typedef struct {
    float x, y, vx, vy, size;
    int life;
    Uint8 r, g, b;
} Bit;

typedef struct {
    float x, y, walk;
    int hp, hurt, cooldown;
    bool moving, facing_right;
} Player;

typedef struct {
    float x, y, tx, ty, shown_hp;
    int hp, hurt, timer, arm_up;
} Robot;

enum { PLAYING, YOU_WIN, ROBOT_WINS };

static SDL_Renderer *ren;
static Player player;
static Robot robot;
static Shot stars[MAX_STARS];
static Shot hats[MAX_HATS];
static Bit bits[MAX_BITS];
static float shake, shake_x, shake_y, player_shown_hp;
static int state, intro, frame, hats_thrown, hits;

const RATE = 44100;
const STEPS = 32;
const CHUNK = 512;
const DRUMS = 9;
const FX = 2;

// One step is an eighth note. 0 means: keep playing the previous note.
static const Uint8 lead[STEPS] = {
    69, 72, 76, 72, 81, 79, 76, 74, 72, 74, 76, 79, 77, 76, 74, 72,
    71, 74, 77, 74, 79, 77, 74, 71, 72, 76, 81, 76, 83, 81, 79, 76,
};
static const Uint8 bass[STEPS] = {
    33, 45, 33, 45, 33, 45, 33, 45, 29, 41, 29, 41, 29, 41, 29, 41,
    31, 43, 31, 43, 31, 43, 31, 43, 28, 40, 28, 40, 28, 40, 28, 40,
};
static const Uint8 win_tune[8] = { 72, 76, 79, 84, 0, 79, 84, 0 };
static const Uint8 lose_tune[8] = { 76, 0, 72, 0, 69, 0, 64, 0 };

static fluid_settings_t *settings;
static fluid_synth_t *synth;
static SDL_AudioStream *stream;
static SDL_AtomicInt song, fast;
static int step, frames_left, lead_note, bass_note, playing_song = -1;

static void note(int channel, int *playing, int n, int velocity)
{
    if (*playing)
        fluid_synth_noteoff(synth, channel, *playing);
    *playing = n;
    if (n)
        fluid_synth_noteon(synth, channel, n, velocity);
}

static void play_step(void)
{
    int now = SDL_GetAtomicInt(&song);
    if (now != playing_song) {
        note(0, &lead_note, 0, 0);
        note(1, &bass_note, 0, 0);
        playing_song = now;
        step = 0;
    }
    if (now != PLAYING) {
        const Uint8 *tune = now == YOU_WIN ? win_tune : lose_tune;
        if (step < 8 && tune[step])
            note(0, &lead_note, tune[step], 100);
        else if (step == 10)
            note(0, &lead_note, 0, 0);
        step = SDL_min(step + 1, 11);
        return;
    }
    if (lead[step])
        note(0, &lead_note, lead[step], 75);
    note(1, &bass_note, bass[step], 95);
    fluid_synth_noteon(synth, DRUMS, 42, 40);
    if (step % 4 == 0)
        fluid_synth_noteon(synth, DRUMS, 36, 100);
    else if (step % 8 == 6)
        fluid_synth_noteon(synth, DRUMS, 38, 80);
    step = (step + 1) % STEPS;
}

// SDL calls this from its audio thread whenever it needs more sound
static void SDLCALL feed(void *userdata, SDL_AudioStream *s, int additional, int total)
{
    float buf[CHUNK * 2];
    int frames = additional / (int)(2 * sizeof(float));
    while (frames > 0) {
        if (frames_left == 0) {
            play_step();
            frames_left = RATE * 60 / (SDL_GetAtomicInt(&fast) ? 176 : 150) / 2;
        }
        int n = SDL_min(frames, SDL_min(frames_left, CHUNK));
        fluid_synth_write_float(synth, n, buf, 0, 2, buf, 1, 2);
        SDL_PutAudioStreamData(s, buf, n * 2 * (int)sizeof(float));
        frames -= n;
        frames_left -= n;
    }
}

static void music_stop(void)
{
    SDL_DestroyAudioStream(stream);
    stream = NULL;
    if (synth)
        delete_fluid_synth(synth);
    synth = NULL;
    if (settings)
        delete_fluid_settings(settings);
    settings = NULL;
}

static void music_start(void)
{
    settings = new_fluid_settings();
    fluid_settings_setnum(settings, "synth.sample-rate", RATE);
    fluid_settings_setnum(settings, "synth.gain", 0.5);
    fluid_settings_setint(settings, "synth.dynamic-sample-loading", 1);
    fluid_settings_setint(settings, "synth.polyphony", 48);
    fluid_settings_setint(settings, "synth.reverb.active", 0);
    fluid_settings_setint(settings, "synth.chorus.active", 0);
    synth = new_fluid_synth(settings);
    if (fluid_synth_sfload(synth, "/usr/share/soundfonts/default.sf2", 1) == FLUID_FAILED) {
        SDL_Log("Could not load the soundfont, playing without sound");
        music_stop();
        return;
    }
    fluid_synth_program_change(synth, 0, 80);
    fluid_synth_program_change(synth, 1, 38);
    fluid_synth_program_change(synth, FX, 118);
    SDL_AudioSpec spec = { SDL_AUDIO_F32, 2, RATE };
    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, feed, NULL);
    if (!stream) {
        SDL_Log("Could not open the audio device: %s", SDL_GetError());
        music_stop();
        return;
    }
    SDL_ResumeAudioStreamDevice(stream);
}

// A drum sound, or with channel FX a synth drum at the given pitch
static void sound(int channel, int n, int velocity)
{
    if (stream)
        fluid_synth_noteon(synth, channel, n, velocity);
}

// The robot, one square per character. a: antenna tip, e: eye, m: mouth, #: steel, |: antenna
static cstr robot_art[] = {
    "...a...",
    "...|...",
    ".#####.",
    ".#e#e#.",
    ".#mmm#.",
    "..###..",
    ".#####.",
    ".#####.",
    ".#...#.",
};

static void color(int r, int g, int b)
{
    SDL_SetRenderDrawColor(ren, (Uint8)r, (Uint8)g, (Uint8)b, 0xff);
}

static void box(float x, float y, float w, float h)
{
    SDL_RenderFillRect(ren, &(SDL_FRect){ x + shake_x, y + shake_y, w, h });
}

static void text(cstr s, float x, float y)
{
    SDL_RenderDebugText(ren, x + shake_x, y + shake_y, s);
}

static void centered(cstr s, float y)
{
    text(s, (W - 8 * (float)SDL_strlen(s)) / 2, y);
}

static void burst(float x, float y, int n, int r, int g, int b)
{
    for (Bit *p : bits) {
        if (n == 0)
            break;
        if (p->life > 0)
            continue;
        *p = (Bit){ x, y, SDL_randf() * 5 - 2.5f, -SDL_randf() * 4 - 1, 2 + (float)SDL_rand(3), 50 + SDL_rand(40),
                    (Uint8)r, (Uint8)g, (Uint8)b };
        n--;
    }
}

static void reset(void)
{
    player = (Player){ .x = 30, .y = 100, .hp = 100, .facing_right = true };
    robot = (Robot){ .x = 250, .y = 80, .tx = 250, .ty = 80, .hp = 100, .timer = 60 };
    player_shown_hp = 100;
    robot.shown_hp = 100;
    for (Shot *s : stars)
        s->alive = false;
    for (Shot *h : hats)
        h->alive = false;
    for (Bit *p : bits)
        p->life = 0;
    state = PLAYING;
    intro = 100;
}

static bool raging(void)
{
    return robot.hp <= 50;
}

static float robot_cx(void)
{
    return robot.x + ROBOT_W / 2.0f;
}

static float robot_cy(void)
{
    return robot.y + ROBOT_H / 2.0f;
}

static bool player_is_left(void)
{
    return player.x + 7 < robot_cx();
}

static void throw_star(float x, float y, float angle, float speed)
{
    for (Shot *s : stars) {
        if (!s->alive) {
            *s = (Shot){ x, y, SDL_cosf(angle) * speed, SDL_sinf(angle) * speed, 0, true };
            return;
        }
    }
}

static void robot_attack(void)
{
    float hx = player_is_left() ? robot.x - CELL : robot.x + ROBOT_W + CELL;
    float hy = robot.y + 6 * CELL;
    float aim = SDL_atan2f(player.y + 15 - hy, player.x + 7 - hx);
    float speed = raging() ? 2.8f : 2.2f;
    robot.arm_up = 14;
    sound(DRUMS, 81, raging() ? 110 : 90);
    switch (SDL_rand(raging() ? 4 : 2)) {
    case 0:
        throw_star(hx, hy, aim, speed);
        break;
    case 1:
        for (int i = -1; i <= 1; i++)
            throw_star(hx, hy, aim + (float)i * 0.3f, speed);
        break;
    case 2:
        for (int i = 0; i < 8; i++)
            throw_star(robot_cx(), robot_cy(), (float)i * 0.785f + (float)frame * 0.01f, speed * 0.8f);
        break;
    default:
        throw_star(hx, hy, aim, speed * 1.4f);
        throw_star(hx, hy + CELL, aim, speed * 1.4f);
        break;
    }
}

static void throw_hat(void)
{
    if (player.cooldown > 0)
        return;
    for (Shot *h : hats) {
        if (!h->alive) {
            float x = player.facing_right ? player.x + 16 : player.x - 2;
            float y = player.y + 13;
            float aim = SDL_atan2f(robot_cy() - y, robot_cx() - x);
            *h = (Shot){ x, y, SDL_cosf(aim) * 4.5f, SDL_sinf(aim) * 4.5f, 0, true };
            player.cooldown = 20;
            hats_thrown++;
            sound(DRUMS, 76, 100);
            return;
        }
    }
}

static bool hits_player(float x, float y, float radius)
{
    float nx = SDL_clamp(x, player.x, player.x + 14);
    float ny = SDL_clamp(y, player.y, player.y + 30);
    float dx = x - nx, dy = y - ny;
    return dx * dx + dy * dy < radius * radius;
}

static void hurt_player(int damage, float from_x, float from_y)
{
    player.hp -= damage;
    player.hurt = 60;
    float dx = player.x + 7 - from_x, dy = player.y + 15 - from_y;
    float len = SDL_max(SDL_sqrtf(dx * dx + dy * dy), 1.0f);
    player.x += dx / len * 10;
    player.y += dy / len * 10;
    shake = 4;
    sound(FX, 40, 120);
    sound(DRUMS, 57, 70);
}

static void update_player(const bool *keys, SDL_Gamepad *pad)
{
    float dx = 0, dy = 0;
    if (keys[SDL_SCANCODE_LEFT] || keys[SDL_SCANCODE_A])
        dx -= 1;
    if (keys[SDL_SCANCODE_RIGHT] || keys[SDL_SCANCODE_D])
        dx += 1;
    if (keys[SDL_SCANCODE_UP] || keys[SDL_SCANCODE_W])
        dy -= 1;
    if (keys[SDL_SCANCODE_DOWN] || keys[SDL_SCANCODE_S])
        dy += 1;
    if (pad) {
        dx += (float)SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) -
              (float)SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        dy += (float)SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN) -
              (float)SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP);
        dx += (float)SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
        dy += (float)SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
    }
    float len = SDL_sqrtf(dx * dx + dy * dy);
    player.moving = len > 0.25f;
    if (player.moving) {
        float speed = 1.8f / SDL_max(len, 1.0f);
        player.x += dx * speed;
        player.y += dy * speed;
        player.walk += 0.25f;
    }
    player.x = SDL_clamp(player.x, 2.0f, W - 16.0f);
    player.y = SDL_clamp(player.y, (float)TOP, H - 32.0f);
    player.facing_right = player_is_left();
    bool touching = player.x + 14 > robot.x && player.x < robot.x + ROBOT_W && player.y + 30 > robot.y + 2 * CELL &&
                    player.y < robot.y + ROBOT_H;
    if (touching && player.hurt == 0 && state == PLAYING && intro == 0) {
        hurt_player(10, robot_cx(), robot_cy());
        burst(player.x + 7, player.y + 15, 10, 60, 90, 220);
    }
    if (player.cooldown > 0)
        player.cooldown--;
    if (player.hurt > 0)
        player.hurt--;
}

static void pick_robot_target(void)
{
    if (raging() && SDL_rand(3) == 0) {
        robot.tx = player.x - ROBOT_W / 2.0f;
        robot.ty = player.y - ROBOT_H / 2.0f;
    } else {
        robot.tx = 4 + (float)SDL_rand(W - ROBOT_W - 8);
        robot.ty = TOP + (float)SDL_rand(H - TOP - ROBOT_H - 4);
    }
    robot.tx = SDL_clamp(robot.tx, 4.0f, (float)(W - ROBOT_W - 4));
    robot.ty = SDL_clamp(robot.ty, (float)TOP, (float)(H - ROBOT_H - 4));
}

static void update_robot(void)
{
    float speed = raging() ? 1.6f : 0.9f;
    float dx = robot.tx - robot.x, dy = robot.ty - robot.y;
    float dist = SDL_sqrtf(dx * dx + dy * dy);
    if (dist < 3) {
        pick_robot_target();
    } else {
        robot.x += dx / dist * speed;
        robot.y += dy / dist * speed;
    }
    if (intro == 0 && --robot.timer <= 0) {
        robot_attack();
        robot.timer = raging() ? 36 + SDL_rand(20) : 60 + SDL_rand(40);
    }
    if (robot.hurt > 0)
        robot.hurt--;
    if (robot.arm_up > 0)
        robot.arm_up--;
}

static void update_shots(void)
{
    for (Shot *s : stars) {
        if (!s->alive)
            continue;
        s->x += s->vx;
        s->y += s->vy;
        s->spin += 0.35f;
        if (s->x < -10 || s->x > W + 10 || s->y < -10 || s->y > H + 10)
            s->alive = false;
        if (s->alive && state == PLAYING && player.hurt == 0 && hits_player(s->x, s->y, 5)) {
            s->alive = false;
            hurt_player(12, s->x - s->vx * 4, s->y - s->vy * 4);
            burst(s->x, s->y, 14, 200, 205, 215);
        }
    }
    for (Shot *h : hats) {
        if (!h->alive)
            continue;
        h->x += h->vx;
        h->y += h->vy;
        h->spin += 0.3f;
        if (h->x < -10 || h->x > W + 10 || h->y < -10 || h->y > H + 10)
            h->alive = false;
        for (Shot *s : stars) {
            if (h->alive && s->alive && SDL_fabsf(h->x - s->x) < 8 && SDL_fabsf(h->y - s->y) < 8) {
                h->alive = s->alive = false;
                burst(s->x, s->y, 12, 220, 225, 235);
                sound(DRUMS, 54, 100);
            }
        }
        bool inside = h->x > robot.x && h->x < robot.x + ROBOT_W && h->y > robot.y + 2 * CELL && h->y < robot.y + ROBOT_H;
        if (h->alive && state == PLAYING && inside) {
            h->alive = false;
            robot.hp -= 5;
            robot.hurt = 8;
            hits++;
            shake = 2;
            sound(FX, 60 - robot.hp / 5, 110);
            burst(h->x, h->y, 5, 150, 160, 170);
        }
    }
    for (Bit *p : bits) {
        if (p->life <= 0)
            continue;
        p->life--;
        p->vy += 0.15f;
        p->x += p->vx;
        p->y += p->vy;
        if (p->y > H - p->size) {
            p->y = H - p->size;
            p->vy *= -0.4f;
            p->vx *= 0.7f;
        }
    }
}

static void check_winner(void)
{
    if (state != PLAYING)
        return;
    if (robot.hp <= 0) {
        robot.hp = 0;
        state = YOU_WIN;
        shake = 8;
        for (int i = 0; i < 6; i++)
            burst(robot_cx(), robot_cy(), 20, 140 + SDL_rand(80), 150, 160);
        sound(DRUMS, 49, 120);
        sound(FX, 30, 127);
        println("You win! {{hits}} of {{hats_thrown}} tiny hats hit the robot.");
    } else if (player.hp <= 0) {
        player.hp = 0;
        state = ROBOT_WINS;
        shake = 6;
        burst(player.x + 7, player.y + 15, 40, 60, 90, 220);
        println("Robot wins! {{hits}} of {{hats_thrown}} tiny hats hit the robot.");
    }
}

static void draw_background(void)
{
    for (int y = 0; y < FLOOR; y++) {
        float t = (float)y / FLOOR;
        color(40 + (int)(150 * t), 20 + (int)(60 * t), 80 - (int)(30 * t));
        box(0, (float)y, W, 1);
    }
    color(110, 50, 90);
    for (int i = 0; i < 12; i++)
        box((float)(i * 28), (float)(FLOOR - 12 - (i * 37) % 24), 24, 40);
    color(50, 40, 60);
    box(0, FLOOR, W, H - FLOOR);
    color(80, 64, 90);
    for (int x = -(frame / 2 % 16); x < W; x += 16)
        box((float)x, FLOOR + 2, 8, 2);
}

static void draw_tiny_hat(float x, float y, float tilt)
{
    color(20, 20, 24);
    box(x - 5, y + tilt, 11, 2);
    box(x - 3, y - 6, 7, 6);
    color(220, 40, 60);
    box(x - 3, y - 2, 7, 2);
}

static void draw_shuriken(float x, float y, float spin)
{
    color(200, 205, 215);
    for (int blade = 0; blade < 4; blade++) {
        float a = spin + (float)blade * 1.571f;
        for (int r = 1; r <= 6; r++) {
            float size = r < 3 ? 3 : (float)(7 - r) * 0.7f + 1;
            box(x + SDL_cosf(a) * (float)r - size / 2, y + SDL_sinf(a) * (float)r - size / 2, size, size);
        }
    }
    color(60, 60, 70);
    box(x - 1, y - 1, 2, 2);
}

// Draw a box on the player, mirrored when the player faces left
static void player_box(float off_x, float off_y, float w, float h)
{
    float x = player.facing_right ? player.x + off_x : player.x + 14 - off_x - w;
    box(x, player.y + off_y, w, h);
}

static void draw_player(void)
{
    if (state == ROBOT_WINS || (player.hurt > 0 && player.hurt / 4 % 2))
        return;
    float step = player.moving ? SDL_sinf(player.walk) * 3 : 0;
    color(40, 40, 70);
    player_box(3 + step, 22, 3, 8);
    player_box(8 - step, 22, 3, 8);
    color(60, 110, 220);
    player_box(2, 10, 10, 12);
    color(240, 190, 140);
    bool throwing = player.cooldown > 12;
    player_box(10, throwing ? 9 : 12, throwing ? 8 : 5, 3);
    player_box(3, 2, 8, 8);
    color(20, 20, 30);
    player_box(8, 4, 2, 2);
    draw_tiny_hat(player.x + 7, player.y + 2, 0);
}

static void draw_robot(void)
{
    if (state == YOU_WIN)
        return;
    float wild = raging() ? 1.6f : 0.4f;
    float t = (float)frame / 60;
    int row = 0;
    for (cstr line : robot_art) {
        for (int col = 0; line[col]; col++) {
            char c = line[col];
            if (c == '.')
                continue;
            float jx = SDL_sinf(t * 13 + (float)(row * 7 + col)) * wild;
            float jy = SDL_cosf(t * 11 + (float)(col * 5 + row)) * wild;
            if (robot.hurt > 0)
                color(255, 255, 255);
            else if (c == 'e')
                color(255, raging() ? 40 : 230, 40);
            else if (c == 'm')
                color(frame / 8 % 2 ? 30 : 200, 30, 30);
            else if (c == 'a')
                color(255, frame / 15 % 2 ? 60 : 200, 60);
            else if (c == '|')
                color(90, 90, 100);
            else
                color(130 + (row * 13 + col * 7) % 40, 140, 155);
            box(robot.x + (float)(col * CELL) + jx, robot.y + (float)(row * CELL) + jy, CELL - 1, CELL - 1);
        }
        row++;
    }
    float shoulder = robot.y + 6 * CELL;
    int throwing_side = player_is_left() ? 0 : 1;
    for (int side = 0; side < 2; side++) {
        float base = side ? robot.x + ROBOT_W : robot.x - CELL;
        float swing = SDL_sinf(t * (raging() ? 18 : 7) + (float)side * 2) * (raging() ? 1.2f : 0.5f);
        if (side == throwing_side && robot.arm_up > 0)
            swing = -1.4f;
        for (int i = 0; i < 3; i++) {
            float a = 1.57f + swing;
            float dx = SDL_cosf(a) * (float)(i * CELL) * (side ? 1 : -1);
            float dy = SDL_sinf(a) * (float)(i * CELL);
            color(robot.hurt > 0 ? 255 : 110, robot.hurt > 0 ? 255 : 120, robot.hurt > 0 ? 255 : 135);
            box(base + dx, shoulder + dy, CELL - 1, CELL - 1);
        }
    }
}

static void draw_shots(void)
{
    for (Shot s : stars) {
        if (s.alive)
            draw_shuriken(s.x, s.y, s.spin);
    }
    for (Shot h : hats) {
        if (h.alive)
            draw_tiny_hat(h.x, h.y, SDL_sinf(h.spin) * 2);
    }
    for (Bit p : bits) {
        if (p.life > 0) {
            color(p.r, p.g, p.b);
            box(p.x, p.y, p.size, p.size);
        }
    }
}

static void life_bar(float x, int hp, float shown, bool right_side)
{
    color(255, 255, 255);
    box(x - 1, 11, 122, 9);
    color(60, 10, 20);
    box(x, 12, 120, 7);
    float w = 1.2f * shown, now = 1.2f * (float)hp;
    color(255, 220, 60);
    box(right_side ? x + 120 - w : x, 12, w, 7);
    if (right_side)
        color(255, 120, 30);
    else
        color(60, 220, 90);
    box(right_side ? x + 120 - now : x, 12, now, 7);
}

static void draw_hud(void)
{
    life_bar(8, player.hp, player_shown_hp, false);
    life_bar(W - 128, robot.hp, robot.shown_hp, true);
    color(255, 255, 255);
    text("YOU", 8, 2);
    text("ROBOT", W - 48, 2);
    centered("VS", 12);
    if (intro > 0)
        centered(intro > 40 ? "READY?" : "FIGHT!", 60);
    else if (state == YOU_WIN)
        centered("You win!", 60);
    else if (state == ROBOT_WINS)
        centered("Robot wins!", 60);
    if (state != PLAYING)
        centered("Enter: fight again  Esc: quit", 76);
    color(200, 190, 220);
    centered("Arrows: move  Space: throw hat", H - 10);
}

static int fail(cstr what)
{
    SDL_Log("%s failed: %s", what, SDL_GetError());
    return 1;
}

int main(void)
{
    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD) or return fail("SDL_Init");
    defer SDL_Quit();
    music_start();
    defer music_stop();

    SDL_Window *window = NULL;
    SDL_CreateWindowAndRenderer("Robot Fight", W * 3, H * 3, SDL_WINDOW_RESIZABLE, &window, &ren) or
        return fail("SDL_CreateWindowAndRenderer");
    defer SDL_DestroyWindow(window);
    defer SDL_DestroyRenderer(ren);
    SDL_SetRenderLogicalPresentation(ren, W, H, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(ren, 1);
    SDL_HideCursor();

    SDL_Gamepad *pad = NULL;
    defer {
        if (pad)
            SDL_CloseGamepad(pad);
    }

    reset();
    const Uint64 step = SDL_NS_PER_SECOND / 60;
    Uint64 prev = SDL_GetTicksNS(), lag = 0;
    for (bool running = true; running;) {
        Uint64 now = SDL_GetTicksNS();
        lag = SDL_min(lag + now - prev, step * 15);
        prev = now;

        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (event.type == SDL_EVENT_GAMEPAD_ADDED && !pad) {
                pad = SDL_OpenGamepad(event.gdevice.which);
            } else if (event.type == SDL_EVENT_GAMEPAD_REMOVED && pad && SDL_GetGamepadID(pad) == event.gdevice.which) {
                SDL_CloseGamepad(pad);
                pad = NULL;
            } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
                if (state != PLAYING)
                    reset();
                else if (intro == 0)
                    throw_hat();
            } else if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
                switch (event.key.key) {
                case SDLK_ESCAPE:
                    running = false;
                    break;
                case SDLK_RETURN:
                    if (event.key.mod & SDL_KMOD_ALT)
                        SDL_SetWindowFullscreen(window, !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN));
                    else if (state != PLAYING)
                        reset();
                    break;
                case SDLK_SPACE:
                case SDLK_X:
                case SDLK_LCTRL:
                    if (state == PLAYING && intro == 0)
                        throw_hat();
                    break;
                }
            }
        }

        for (; lag >= step; lag -= step) {
            frame++;
            if (intro > 0 && --intro == 40)
                sound(DRUMS, 49, 110);
            if (state != ROBOT_WINS)
                update_player(SDL_GetKeyboardState(NULL), pad);
            if (state != YOU_WIN)
                update_robot();
            update_shots();
            check_winner();
            SDL_SetAtomicInt(&song, state);
            SDL_SetAtomicInt(&fast, raging());
            player_shown_hp += ((float)player.hp - player_shown_hp) * 0.05f;
            robot.shown_hp += ((float)robot.hp - robot.shown_hp) * 0.05f;
            shake *= 0.85f;
            shake_x = (SDL_randf() - 0.5f) * shake;
            shake_y = (SDL_randf() - 0.5f) * shake;
        }

        draw_background();
        draw_robot();
        draw_player();
        draw_shots();
        draw_hud();
        SDL_RenderPresent(ren);
    }
    return 0;
}
