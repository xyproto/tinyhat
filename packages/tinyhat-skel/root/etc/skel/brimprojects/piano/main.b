// Press Ctrl+Space in this editor to build, or press it twice in rapid succession to build and run it.
#include <SDL3/SDL.h>
#include <fluidsynth.h>
#include <stdlib.h>

const WIDTH = 640;
const HEIGHT = 480;
const LOW = 48;
const NOTES = 29;
const RATE = 44100;
const CHUNK = 512;
const TOP = 130;
const WHITE_H = 220;
const BLACK_H = 135;

typedef struct {
    SDL_Scancode code;
    int note;
} Binding;

static const Binding bindings[] = {
    { SDL_SCANCODE_Z, 48 }, { SDL_SCANCODE_S, 49 }, { SDL_SCANCODE_X, 50 }, { SDL_SCANCODE_D, 51 },
    { SDL_SCANCODE_C, 52 }, { SDL_SCANCODE_V, 53 }, { SDL_SCANCODE_G, 54 }, { SDL_SCANCODE_B, 55 },
    { SDL_SCANCODE_H, 56 }, { SDL_SCANCODE_N, 57 }, { SDL_SCANCODE_J, 58 }, { SDL_SCANCODE_M, 59 },
    { SDL_SCANCODE_COMMA, 60 }, { SDL_SCANCODE_L, 61 }, { SDL_SCANCODE_PERIOD, 62 },
    { SDL_SCANCODE_SEMICOLON, 63 }, { SDL_SCANCODE_SLASH, 64 },
    { SDL_SCANCODE_Q, 60 }, { SDL_SCANCODE_2, 61 }, { SDL_SCANCODE_W, 62 }, { SDL_SCANCODE_3, 63 },
    { SDL_SCANCODE_E, 64 }, { SDL_SCANCODE_R, 65 }, { SDL_SCANCODE_5, 66 }, { SDL_SCANCODE_T, 67 },
    { SDL_SCANCODE_6, 68 }, { SDL_SCANCODE_Y, 69 }, { SDL_SCANCODE_7, 70 }, { SDL_SCANCODE_U, 71 },
    { SDL_SCANCODE_I, 72 }, { SDL_SCANCODE_9, 73 }, { SDL_SCANCODE_O, 74 }, { SDL_SCANCODE_0, 75 },
    { SDL_SCANCODE_P, 76 },
};

static const int programs[] = { 0, 80, 19, 25, 56 };
static const cstr names[] = { "Piano", "Square lead", "Church organ", "Guitar", "Trumpet" };

static fluid_synth_t *synth;
static int held[NOTES];

static void SDLCALL feed(void *userdata, SDL_AudioStream *stream, int additional, int total)
{
    (void)userdata;
    (void)total;
    float buf[CHUNK * 2];
    for (int frames = additional / (int)(2 * sizeof(float)); frames > 0;) {
        int n = SDL_min(frames, CHUNK);
        fluid_synth_write_float(synth, n, buf, 0, 2, buf, 1, 2);
        SDL_PutAudioStreamData(stream, buf, n * 2 * (int)sizeof(float));
        frames -= n;
    }
}

static int fail(cstr what)
{
    SDL_Log("%s failed: %s", what, SDL_GetError());
    return EXIT_FAILURE;
}

static bool black(int note)
{
    int n = note % 12;
    return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
}

static int whites_before(int note)
{
    int count = 0;
    for (int n = LOW; n < note; n++)
        if (!black(n))
            count++;
    return count;
}

static float white_w(void)
{
    return (WIDTH - 40) / (float)whites_before(LOW + NOTES);
}

static SDL_FRect key_rect(int note)
{
    float w = white_w();
    float x = 20 + whites_before(note) * w;
    if (black(note))
        return (SDL_FRect){ x - w * 0.3f, TOP, w * 0.6f, BLACK_H };
    return (SDL_FRect){ x, TOP, w - 2, WHITE_H };
}

static int note_at(float x, float y)
{
    SDL_FPoint p = { x, y };
    for (int note = LOW; note < LOW + NOTES; note++) {
        SDL_FRect r = key_rect(note);
        if (black(note) && SDL_PointInRectFloat(&p, &r))
            return note;
    }
    for (int note = LOW; note < LOW + NOTES; note++) {
        SDL_FRect r = key_rect(note);
        if (!black(note) && SDL_PointInRectFloat(&p, &r))
            return note;
    }
    return -1;
}

static void press(int note, bool on)
{
    if (note < LOW || note >= LOW + NOTES)
        return;
    int *count = &held[note - LOW];
    if (on && (*count)++ == 0)
        fluid_synth_noteon(synth, 0, note, 100);
    else if (!on && *count > 0 && --(*count) == 0)
        fluid_synth_noteoff(synth, 0, note);
}

static void draw_key(SDL_Renderer *renderer, int note)
{
    SDL_FRect r = key_rect(note);
    bool on = held[note - LOW] > 0;
    if (on)
        SDL_SetRenderDrawColor(renderer, 255, 200, 60, 255);
    else if (black(note))
        SDL_SetRenderDrawColor(renderer, 30, 30, 40, 255);
    else
        SDL_SetRenderDrawColor(renderer, 235, 235, 235, 255);
    SDL_RenderFillRect(renderer, &r);
    int row = 0;
    for (int i = 0; i < (int)SDL_arraysize(bindings); i++) {
        if (bindings[i].note != note)
            continue;
        cstr label = SDL_GetKeyName(SDL_GetKeyFromScancode(bindings[i].code, SDL_KMOD_NONE, false));
        if (black(note) && !on)
            SDL_SetRenderDrawColor(renderer, 200, 200, 210, 255);
        else
            SDL_SetRenderDrawColor(renderer, 40, 40, 60, 255);
        SDL_RenderDebugText(renderer, r.x + r.w / 2 - 4, r.y + r.h - 20 - row * 12, label);
        row++;
    }
}

int main(void)
{
    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) or return fail("SDL_Init");
    defer SDL_Quit();

    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_CreateWindowAndRenderer("Brim Piano", WIDTH, HEIGHT, SDL_WINDOW_RESIZABLE, &window, &renderer)
        or return fail("SDL_CreateWindowAndRenderer");
    defer SDL_DestroyWindow(window);
    defer SDL_DestroyRenderer(renderer);
    SDL_SetRenderLogicalPresentation(renderer, WIDTH, HEIGHT, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(renderer, 1);

    fluid_settings_t *settings = new_fluid_settings();
    defer delete_fluid_settings(settings);
    fluid_settings_setnum(settings, "synth.sample-rate", RATE);
    synth = new_fluid_synth(settings);
    defer delete_fluid_synth(synth);
    if (fluid_synth_sfload(synth, "/usr/share/soundfonts/default.sf2", 1) == FLUID_FAILED)
        SDL_Log("Could not load the soundfont, playing without sound");

    SDL_AudioSpec spec = { SDL_AUDIO_F32, 2, RATE };
    SDL_AudioStream *stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, feed, NULL);
    if (stream)
        SDL_ResumeAudioStreamDevice(stream);
    else
        SDL_Log("Could not open the audio device: %s", SDL_GetError());
    defer SDL_DestroyAudioStream(stream);

    int instrument = 0;
    int count = (int)SDL_arraysize(programs);
    int mouse_note = -1;

    for (bool running = true; running;) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            SDL_ConvertEventToRenderCoordinates(renderer, &event);
            if (event.type == SDL_EVENT_QUIT)
                running = false;
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
                mouse_note = note_at(event.button.x, event.button.y);
                press(mouse_note, true);
            }
            if (event.type == SDL_EVENT_MOUSE_MOTION && mouse_note >= 0) {
                int note = note_at(event.motion.x, event.motion.y);
                if (note != mouse_note) {
                    press(mouse_note, false);
                    mouse_note = note;
                    press(mouse_note, true);
                }
            }
            if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
                press(mouse_note, false);
                mouse_note = -1;
            }
            if (event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP)
                continue;
            bool pressed = event.type == SDL_EVENT_KEY_DOWN;
            if (pressed && event.key.key == SDLK_ESCAPE)
                running = false;
            if (pressed && !event.key.repeat && (event.key.key == SDLK_UP || event.key.key == SDLK_DOWN)) {
                instrument = (instrument + (event.key.key == SDLK_UP ? 1 : count - 1)) % count;
                fluid_synth_all_notes_off(synth, 0);
                SDL_memset(held, 0, sizeof held);
                fluid_synth_program_change(synth, 0, programs[instrument]);
            }
            if (event.key.repeat)
                continue;
            for (int i = 0; i < (int)SDL_arraysize(bindings); i++)
                if (event.key.scancode == bindings[i].code)
                    press(bindings[i].note, pressed);
        }

        SDL_SetRenderDrawColor(renderer, 16, 20, 40, 255);
        SDL_RenderClear(renderer);
        for (int note = LOW; note < LOW + NOTES; note++)
            if (!black(note))
                draw_key(renderer, note);
        for (int note = LOW; note < LOW + NOTES; note++)
            if (black(note))
                draw_key(renderer, note);

        SDL_SetRenderDrawColor(renderer, 200, 200, 200, 255);
        SDL_RenderDebugTextFormat(renderer, 20, 60, "Instrument: %s", names[instrument]);
        SDL_RenderDebugText(renderer, 20, HEIGHT - 80, "Play like in FastTracker 2: Z to M and Q to U are two octaves,");
        SDL_RenderDebugText(renderer, 20, HEIGHT - 66, "the rows above them are the black keys. The mouse plays too.");
        SDL_RenderDebugText(renderer, 20, HEIGHT - 44, "Up and Down change the instrument, Esc quits");
        SDL_RenderPresent(renderer);
    }
    return EXIT_SUCCESS;
}
