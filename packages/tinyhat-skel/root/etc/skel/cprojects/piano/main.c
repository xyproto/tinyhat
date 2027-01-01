// Press Ctrl+Space in this editor to build, or press it twice in rapid succession to build and run it.
#include <SDL3/SDL.h>
#include <fluidsynth.h>

enum : int { WIDTH = 320, HEIGHT = 200, LEFT = 8, TOP = 32, WHITE_H = 110, BLACK_H = 66 };
enum : int { LOW = 48, NOTES = 29, RATE = 44100, CHUNK = 512 };

typedef struct {
    SDL_Scancode code;
    int note;
} Binding;

typedef struct {
    const char *name;
    int program;
} Instrument;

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

static const Instrument instruments[] = {
    { "Piano", 0 }, { "Square lead", 80 }, { "Church organ", 19 }, { "Guitar", 25 }, { "Trumpet", 56 },
};

static fluid_synth_t *synth;
static int held[NOTES] = {};

static void SDLCALL feed(void *userdata, SDL_AudioStream *stream, int additional, int total)
{
    float buf[CHUNK * 2];
    int frames = additional / (int)(2 * sizeof(float));
    while (frames > 0) {
        int n = SDL_min(frames, CHUNK);
        fluid_synth_write_float(synth, n, buf, 0, 2, buf, 1, 2);
        SDL_PutAudioStreamData(stream, buf, n * 2 * (int)sizeof(float));
        frames -= n;
    }
}

static bool black(int note)
{
    return 0b010101001010 >> note % 12 & 1;
}

static int whites_before(int note)
{
    int count = 0;
    for (int n = LOW; n < note; n++)
        count += !black(n);
    return count;
}

static SDL_FRect key_rect(int note)
{
    float w = (WIDTH - 2 * LEFT) / (float)whites_before(LOW + NOTES);
    float x = LEFT + whites_before(note) * w;
    if (black(note))
        return (SDL_FRect){ x - w * 0.3f, TOP, w * 0.6f, BLACK_H };
    return (SDL_FRect){ x, TOP, w - 1, WHITE_H };
}

static int note_at(float x, float y)
{
    SDL_FPoint p = { x, y };
    int found = -1;
    for (int note = LOW; note < LOW + NOTES; note++) {
        SDL_FRect r = key_rect(note);
        if (SDL_PointInRectFloat(&p, &r) && (found < 0 || black(note)))
            found = note;
    }
    return found;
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

    if (black(note) && !on)
        SDL_SetRenderDrawColor(renderer, 200, 200, 210, 255);
    else
        SDL_SetRenderDrawColor(renderer, 40, 40, 60, 255);
    float y = r.y + r.h - 12;
    for (size_t i = 0; i < SDL_arraysize(bindings); i++) {
        if (bindings[i].note == note) {
            const char *label = SDL_GetKeyName(SDL_GetKeyFromScancode(bindings[i].code, SDL_KMOD_NONE, false));
            SDL_RenderDebugText(renderer, r.x + r.w / 2 - 4, y, label);
            y -= 11;
        }
    }
}

static void render(SDL_Renderer *renderer, const char *instrument)
{
    SDL_SetRenderDrawColor(renderer, 16, 20, 40, 255);
    SDL_RenderClear(renderer);
    for (int pass = 0; pass < 2; pass++)
        for (int note = LOW; note < LOW + NOTES; note++)
            if (black(note) == (pass == 1))
                draw_key(renderer, note);
    SDL_SetRenderDrawColor(renderer, 200, 200, 200, 255);
    SDL_RenderDebugTextFormat(renderer, LEFT, 14, "Instrument: %s", instrument);
    SDL_RenderDebugText(renderer, LEFT, 152, "Z to M and Q to U are two octaves.");
    SDL_RenderDebugText(renderer, LEFT, 164, "The mouse plays too.");
    SDL_RenderDebugText(renderer, LEFT, 182, "Up/Down: instrument  Esc: quit");
    SDL_RenderPresent(renderer);
}

int main(int argc, char *argv[])
{
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    SDL_Window *window;
    SDL_Renderer *renderer;
    if (!SDL_CreateWindowAndRenderer("Tiny Hat Piano", WIDTH * 2, HEIGHT * 2, SDL_WINDOW_RESIZABLE, &window, &renderer)) {
        SDL_Log("Could not create a window: %s", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderLogicalPresentation(renderer, WIDTH, HEIGHT, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(renderer, 1);

    fluid_settings_t *settings = new_fluid_settings();
    fluid_settings_setnum(settings, "synth.sample-rate", RATE);
    fluid_settings_setnum(settings, "synth.gain", 0.6);
    fluid_settings_setint(settings, "synth.dynamic-sample-loading", 1);
    fluid_settings_setint(settings, "synth.reverb.active", 0);
    fluid_settings_setint(settings, "synth.chorus.active", 0);
    synth = new_fluid_synth(settings);
    if (fluid_synth_sfload(synth, "/usr/share/soundfonts/default.sf2", 1) == FLUID_FAILED)
        SDL_Log("Could not load the soundfont, playing without sound");

    SDL_AudioSpec spec = { SDL_AUDIO_F32, 2, RATE };
    SDL_AudioStream *stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, feed, NULL);
    if (stream)
        SDL_ResumeAudioStreamDevice(stream);
    else
        SDL_Log("Could not open the audio device: %s", SDL_GetError());

    const int count = SDL_arraysize(instruments);
    int instrument = 0;
    int mouse_note = -1;
    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            SDL_ConvertEventToRenderCoordinates(renderer, &event);
            int note = mouse_note;
            switch (event.type) {
            case SDL_EVENT_QUIT:
                running = false;
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                note = note_at(event.button.x, event.button.y);
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if (mouse_note >= 0)
                    note = note_at(event.motion.x, event.motion.y);
                break;
            case SDL_EVENT_MOUSE_BUTTON_UP:
                note = -1;
                break;
            case SDL_EVENT_KEY_DOWN:
            case SDL_EVENT_KEY_UP:
                if (event.key.repeat)
                    break;
                for (size_t i = 0; i < SDL_arraysize(bindings); i++)
                    if (event.key.scancode == bindings[i].code)
                        press(bindings[i].note, event.key.down);
                if (!event.key.down)
                    break;
                if (event.key.key == SDLK_ESCAPE)
                    running = false;
                if (event.key.key == SDLK_UP || event.key.key == SDLK_DOWN) {
                    instrument = (instrument + (event.key.key == SDLK_UP ? 1 : count - 1)) % count;
                    fluid_synth_program_change(synth, 0, instruments[instrument].program);
                }
                break;
            }
            if (note != mouse_note) {
                press(mouse_note, false);
                press(note, true);
                mouse_note = note;
            }
        }
        render(renderer, instruments[instrument].name);
        SDL_WaitEvent(NULL);
    }

    SDL_DestroyAudioStream(stream);
    delete_fluid_synth(synth);
    delete_fluid_settings(settings);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
