// Press Ctrl+Space in this editor to build, or press it twice in rapid succession to build and run it.
#include <SDL3/SDL.h>
#include <math.h>
#include <stdlib.h>

const WIDTH = 640;
const HEIGHT = 480;
const SCALE = 4.0;

static int fail(cstr what)
{
    SDL_Log("%s failed: %s", what, SDL_GetError());
    return EXIT_FAILURE;
}

int main(void)
{
    SDL_Init(SDL_INIT_VIDEO) or return fail("SDL_Init");
    defer SDL_Quit();

    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_CreateWindowAndRenderer("Hello, Brim!", WIDTH, HEIGHT, SDL_WINDOW_RESIZABLE, &window, &renderer)
        or return fail("SDL_CreateWindowAndRenderer");
    defer SDL_DestroyWindow(window);
    defer SDL_DestroyRenderer(renderer);
    SDL_SetRenderLogicalPresentation(renderer, WIDTH, HEIGHT, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(renderer, 1);

    cstr text = "Hello, Brim!";
    float tw = SDL_strlen(text) * SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE * SCALE;
    float th = SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE * SCALE;
    float x = 40, y = 60, dx = 2.5, dy = 1.75;

    for (bool running = true; running;) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            switch (event.type) {
            case SDL_EVENT_QUIT:
                running = false;
            case SDL_EVENT_KEY_DOWN:
                if (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_Q)
                    running = false;
            }
        }

        x += dx;
        y += dy;
        if (x < 0 || x + tw > WIDTH)
            dx = -dx;
        if (y < 0 || y + th > HEIGHT)
            dy = -dy;

        double t = SDL_GetTicks() / 1000.0;
        SDL_SetRenderDrawColor(renderer, 16, 20, 40, 255);
        SDL_RenderClear(renderer);
        SDL_SetRenderScale(renderer, SCALE, SCALE);
        SDL_SetRenderDrawColor(renderer, (Uint8)(128 + 127 * sin(t)), (Uint8)(128 + 127 * sin(t + 2.1)),
            (Uint8)(128 + 127 * sin(t + 4.2)), 255);
        SDL_RenderDebugText(renderer, x / SCALE, y / SCALE, text);
        SDL_SetRenderScale(renderer, 1, 1);
        SDL_SetRenderDrawColor(renderer, 200, 200, 200, 255);
        SDL_RenderDebugText(renderer, 8, HEIGHT - 16, "Esc or Q quits");
        SDL_RenderPresent(renderer);
    }
    return EXIT_SUCCESS;
}
