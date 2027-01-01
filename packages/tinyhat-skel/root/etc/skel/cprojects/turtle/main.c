// Press Ctrl+Space in this editor to build, or press it twice in rapid succession to build and run it.
#include <SDL3/SDL.h>

enum : int { WIDTH = 320, HEIGHT = 200, STEPS = 400, STEPS_PER_FRAME = 4 };

typedef struct {
    float x1, y1, x2, y2;
    SDL_Color color;
} Line;

typedef struct {
    float x, y, heading;
    bool pen;
    SDL_Color color;
    Line lines[STEPS];
    int count;
} Turtle;

static void forward(Turtle *t, float distance)
{
    float rad = t->heading * SDL_PI_F / 180;
    float x = t->x + SDL_cosf(rad) * distance;
    float y = t->y + SDL_sinf(rad) * distance;
    if (t->pen && t->count < STEPS)
        t->lines[t->count++] = (Line){ t->x, t->y, x, y, t->color };
    t->x = x;
    t->y = y;
}

static void left(Turtle *t, float degrees)
{
    t->heading -= degrees;
}

static void color(Turtle *t, float hue)
{
    t->color.r = (Uint8)(128 + 127 * SDL_sinf(hue));
    t->color.g = (Uint8)(128 + 127 * SDL_sinf(hue + 2.1f));
    t->color.b = (Uint8)(128 + 127 * SDL_sinf(hue + 4.2f));
}

static void draw(Turtle *t, int step)
{
    color(t, step * 0.02f);
    forward(t, step * 0.33f);
    left(t, 89.5f);
}

static void restart(Turtle *t)
{
    *t = (Turtle){ .x = WIDTH / 2, .y = HEIGHT / 2, .pen = true };
}

static void render(SDL_Renderer *renderer, const Turtle *t)
{
    SDL_SetRenderDrawColor(renderer, 10, 10, 20, 255);
    SDL_RenderClear(renderer);
    for (int i = 0; i < t->count; i++) {
        const typeof(t->lines[0]) *l = &t->lines[i];
        SDL_SetRenderDrawColor(renderer, l->color.r, l->color.g, l->color.b, 255);
        SDL_RenderLine(renderer, l->x1, l->y1, l->x2, l->y2);
    }

    float rad = t->heading * SDL_PI_F / 180;
    SDL_FPoint shell[] = {
        { t->x + SDL_cosf(rad) * 7, t->y + SDL_sinf(rad) * 7 },
        { t->x + SDL_cosf(rad + 2.5f) * 5, t->y + SDL_sinf(rad + 2.5f) * 5 },
        { t->x + SDL_cosf(rad - 2.5f) * 5, t->y + SDL_sinf(rad - 2.5f) * 5 },
        { t->x + SDL_cosf(rad) * 7, t->y + SDL_sinf(rad) * 7 },
    };
    SDL_SetRenderDrawColor(renderer, 120, 220, 120, 255);
    SDL_RenderLines(renderer, shell, SDL_arraysize(shell));
    SDL_SetRenderDrawColor(renderer, 200, 200, 200, 255);
    SDL_RenderDebugText(renderer, 4, HEIGHT - 11, "Space: draw again  Esc: quit");
    SDL_RenderPresent(renderer);
}

int main(int argc, char *argv[])
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    SDL_Window *window;
    SDL_Renderer *renderer;
    if (!SDL_CreateWindowAndRenderer("Tiny Hat Turtle", WIDTH * 2, HEIGHT * 2, SDL_WINDOW_RESIZABLE, &window, &renderer)) {
        SDL_Log("Could not create a window: %s", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderLogicalPresentation(renderer, WIDTH, HEIGHT, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(renderer, 1);

    static Turtle turtle = {};
    restart(&turtle);
    int step = 0;
    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT)
                running = false;
            if (event.type != SDL_EVENT_KEY_DOWN)
                continue;
            if (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_Q)
                running = false;
            if (event.key.key == SDLK_SPACE) {
                restart(&turtle);
                step = 0;
            }
        }
        for (int i = 0; i < STEPS_PER_FRAME && step < STEPS; i++)
            draw(&turtle, ++step);
        render(renderer, &turtle);
        SDL_WaitEventTimeout(NULL, step < STEPS ? 16 : -1);
    }

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
