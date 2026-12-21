// Press Ctrl+Space in this editor to build, or press it twice in rapid succession to build and run it.
#include <SDL3/SDL.h>
#include <math.h>
#include <stdlib.h>

const WIDTH = 640;
const HEIGHT = 480;
const STEPS_PER_FRAME = 4;
const MAX_LINES = 4096;

struct Line { float x1, y1, x2, y2; Uint8 r, g, b; }

struct Turtle {
    float x, y, heading;
    bool pen;
    Uint8 r, g, b;
    struct Line lines[MAX_LINES];
    size_t count;
}

static void forward(struct Turtle *t, float distance)
{
    float rad = t->heading * SDL_PI_F / 180;
    float nx = t->x + cosf(rad) * distance, ny = t->y + sinf(rad) * distance;
    if (t->pen && t->count < t->lines.len)
        t->lines[t->count++] = (struct Line){ t->x, t->y, nx, ny, t->r, t->g, t->b };
    t->x = nx;
    t->y = ny;
}

static void left(struct Turtle *t, float degrees)
{
    t->heading -= degrees;
}

static void color(struct Turtle *t, float hue)
{
    t->r = (Uint8)(128 + 127 * sinf(hue));
    t->g = (Uint8)(128 + 127 * sinf(hue + 2.1f));
    t->b = (Uint8)(128 + 127 * sinf(hue + 4.2f));
}

static void draw(struct Turtle *t, int step)
{
    color(t, step * 0.02f);
    forward(t, step * 0.6f);
    left(t, 89.5f);
}

static void restart(struct Turtle *t)
{
    *t = (struct Turtle){ .x = WIDTH / 2, .y = HEIGHT / 2, .pen = true };
}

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
    SDL_CreateWindowAndRenderer("Turtle", WIDTH, HEIGHT, SDL_WINDOW_RESIZABLE, &window, &renderer)
        or return fail("SDL_CreateWindowAndRenderer");
    defer SDL_DestroyWindow(window);
    defer SDL_DestroyRenderer(renderer);
    SDL_SetRenderLogicalPresentation(renderer, WIDTH, HEIGHT, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(renderer, 1);

    struct Turtle *turtle = malloc(sizeof *turtle) or return fail("malloc");
    defer free(turtle);
    restart(turtle);
    int step = 0;

    for (bool running = true; running;) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            switch (event.type) {
            case SDL_EVENT_QUIT:
                running = false;
            case SDL_EVENT_KEY_DOWN:
                if (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_Q)
                    running = false;
                else if (event.key.key == SDLK_SPACE) {
                    restart(turtle);
                    step = 0;
                }
            }
        }

        for (int i = 0; i < STEPS_PER_FRAME && step < 400; i++)
            draw(turtle, ++step);

        SDL_SetRenderDrawColor(renderer, 10, 10, 20, 255);
        SDL_RenderClear(renderer);
        for (struct Line *l : turtle->lines[:turtle->count]) {
            SDL_SetRenderDrawColor(renderer, l->r, l->g, l->b, 255);
            SDL_RenderLine(renderer, l->x1, l->y1, l->x2, l->y2);
        }
        float rad = turtle->heading * SDL_PI_F / 180;
        SDL_FPoint shell[4] = {
            { turtle->x + cosf(rad) * 9, turtle->y + sinf(rad) * 9 },
            { turtle->x + cosf(rad + 2.5f) * 6, turtle->y + sinf(rad + 2.5f) * 6 },
            { turtle->x + cosf(rad - 2.5f) * 6, turtle->y + sinf(rad - 2.5f) * 6 },
        };
        shell[3] = shell[0];
        SDL_SetRenderDrawColor(renderer, 120, 220, 120, 255);
        SDL_RenderLines(renderer, shell, shell.len);
        SDL_SetRenderDrawColor(renderer, 200, 200, 200, 255);
        SDL_RenderDebugText(renderer, 8, HEIGHT - 16, "Space draws again, Esc or Q quits");
        SDL_RenderPresent(renderer);
    }
    return EXIT_SUCCESS;
}
