// Plays "Première Arabesque" (Claude Debussy) from music.mid with FluidSynth and the General MIDI soundfont, the same way ScummVM and DOSBox-X make music.
#include <SDL3/SDL.h>
#include <fluidsynth.h>
#include "music.h"

#define RATE 44100
#define CHUNK 512

static fluid_settings_t *settings;
static fluid_synth_t *synth;
static SDL_AudioStream *stream;
static fluid_player_t *player;

// SDL calls this from its audio thread whenever it needs more sound.
static void SDLCALL feed(void *userdata, SDL_AudioStream *s, int additional, int total)
{
    float buf[CHUNK * 2];
    int frames = additional / (int)(2 * sizeof(float));

    while (frames > 0) {
        int n = SDL_min(frames, CHUNK);
        fluid_synth_write_float(synth, n, buf, 0, 2, buf, 1, 2);
        SDL_PutAudioStreamData(s, buf, n * 2 * (int)sizeof(float));
        frames -= n;
    }
}

bool music_start(void)
{
    SDL_AudioSpec spec = { SDL_AUDIO_F32, 2, RATE };

    settings = new_fluid_settings();
    fluid_settings_setnum(settings, "synth.sample-rate", RATE);
    fluid_settings_setnum(settings, "synth.gain", 0.5);
    fluid_settings_setint(settings, "synth.dynamic-sample-loading", 1);
    fluid_settings_setint(settings, "synth.polyphony", 64);
    fluid_settings_setint(settings, "synth.reverb.active", 0);
    fluid_settings_setint(settings, "synth.chorus.active", 0);
    synth = new_fluid_synth(settings);
    if (fluid_synth_sfload(synth, "/usr/share/soundfonts/default.sf2", 1) == FLUID_FAILED) {
        SDL_Log("Could not load the soundfont, playing without music");
        music_stop();
        return false;
    }
    player = new_fluid_player(synth);
    fluid_player_add(player, "music.mid");
    fluid_player_set_loop(player, -1);
    fluid_player_play(player);

    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, feed, NULL);
    if (!stream) {
        SDL_Log("Could not open the audio device: %s", SDL_GetError());
        music_stop();
        return false;
    }
    SDL_ResumeAudioStreamDevice(stream);
    return true;
}

void music_bounce(void)
{
    if (stream) {
        fluid_synth_noteon(synth, 9, 76, 110);
    }
}

void music_stop(void)
{
    SDL_DestroyAudioStream(stream);
    stream = NULL;
    if (player) {
        delete_fluid_player(player);
        player = NULL;
    }
    if (synth) {
        delete_fluid_synth(synth);
        synth = NULL;
    }
    if (settings) {
        delete_fluid_settings(settings);
        settings = NULL;
    }
}
