#include <SDL3/SDL.h>
#include <fluidsynth.h>
#include <stdlib.h>

const WIDTH = 640;
const HEIGHT = 480;
const KEYS = 8;
const RATE = 44100;
const CHUNK = 512;

static const SDL_Scancode scancodes[KEYS] = {
    SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F,
    SDL_SCANCODE_G, SDL_SCANCODE_H, SDL_SCANCODE_J, SDL_SCANCODE_K,
};
static const cstr labels[KEYS] = { "A", "S", "D", "F", "G", "H", "J", "K" };
static const int notes[KEYS] = { 60, 62, 64, 65, 67, 69, 71, 72 };

static const int programs[] = { 0, 80, 19, 25, 56 };
static const cstr names[] = { "Piano", "Square lead", "Church organ", "Guitar", "Trumpet" };

static fluid_synth_t *synth;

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
    bool down[KEYS] = {};

    for (bool running = true; running;) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT)
                running = false;
            if (event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP)
                continue;
            bool pressed = event.type == SDL_EVENT_KEY_DOWN;
            if (pressed && (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_Q))
                running = false;
            if (pressed && !event.key.repeat && (event.key.key == SDLK_UP || event.key.key == SDLK_DOWN)) {
                instrument = (instrument + (event.key.key == SDLK_UP ? 1 : count - 1)) % count;
                fluid_synth_all_notes_off(synth, 0);
                fluid_synth_program_change(synth, 0, programs[instrument]);
            }
            for (int i = 0; i < KEYS; i++) {
                if (event.key.scancode != scancodes[i] || event.key.repeat)
                    continue;
                down[i] = pressed;
                if (pressed)
                    fluid_synth_noteon(synth, 0, notes[i], 100);
                else
                    fluid_synth_noteoff(synth, 0, notes[i]);
            }
        }

        SDL_SetRenderDrawColor(renderer, 16, 20, 40, 255);
        SDL_RenderClear(renderer);

        float w = (WIDTH - 80) / (float)KEYS;
        for (int i = 0; i < KEYS; i++) {
            SDL_FRect key = { 40 + i * w, 120, w - 6, 240 };
            if (down[i])
                SDL_SetRenderDrawColor(renderer, 255, 200, 60, 255);
            else
                SDL_SetRenderDrawColor(renderer, 235, 235, 235, 255);
            SDL_RenderFillRect(renderer, &key);
            SDL_SetRenderDrawColor(renderer, 40, 40, 60, 255);
            SDL_RenderDebugText(renderer, key.x + key.w / 2 - 4, key.y + key.h - 24, labels[i]);
        }

        SDL_SetRenderDrawColor(renderer, 200, 200, 200, 255);
        SDL_RenderDebugTextFormat(renderer, 40, 60, "Instrument: %s", names[instrument]);
        SDL_RenderDebugText(renderer, 40, HEIGHT - 60, "A S D F G H J K play, Up and Down change the instrument");
        SDL_RenderDebugText(renderer, 40, HEIGHT - 40, "Esc or Q quits");
        SDL_RenderPresent(renderer);
    }
    return EXIT_SUCCESS;
}
