/* Press Ctrl+Space in this editor to build, or press it twice in rapid succession to build and run it in an NES emulator. */
#include <conio.h>
#include <joystick.h>
#include <nes.h>

static const unsigned scale[] = {427, 380, 338, 319, 284, 253, 225, 213};
static const unsigned char rainbow[] = {
    COLOR_RED, COLOR_ORANGE, COLOR_BROWN, COLOR_GREEN,
    COLOR_BLUE, COLOR_PURPLE, COLOR_GRAY1,
};

static const char hat[][9] = {
    "        ",
    "  ####  ",
    "  ####  ",
    " ###### ",
    "        ",
};

static void wait_frames(unsigned char frames)
{
    while (frames--) {
        waitvsync();
    }
}

static void note(unsigned char i)
{
    APU.pulse[0].control = 0x84;
    APU.pulse[0].ramp = 0x08;
    APU.pulse[0].period_low = scale[i] & 0xFF;
    APU.pulse[0].len_period_high = 0x18 | scale[i] >> 8;
}

static void draw_hat(unsigned char x, unsigned char y)
{
    unsigned char row, col;
    for (row = 0; row < sizeof hat / sizeof hat[0]; ++row) {
        gotoxy(x, y + row);
        for (col = 0; hat[row][col]; ++col) {
            revers(hat[row][col] == '#');
            cputc(' ');
        }
    }
    revers(0);
}

int main(void)
{
    unsigned char x = 12, y = 12, i, pad, old = 0, step = 0, frame = 0;

    joy_install(joy_static_stddrv);
    clrscr();
    waitvsync();
    cputsxy(12, 4, "TINY HAT");
    cputsxy(6, 24, "D-PAD MOVES THE HAT");
    cputsxy(6, 26, "A PLAYS A NOTE");
    draw_hat(x, y);

    APU.status = 0x01;
    for (i = 0; i < sizeof scale / sizeof scale[0]; ++i) {
        note(i);
        bgcolor(rainbow[i % sizeof rainbow]);
        wait_frames(10);
    }

    while (1) {
        waitvsync();
        if ((++frame & 15) == 0) {
            bgcolor(rainbow[(frame >> 4) % sizeof rainbow]);
        }
        pad = joy_read(JOY_1);
        if (JOY_BTN_A(pad) && !JOY_BTN_A(old)) {
            note(step++ & 7);
        }
        old = pad;
        if ((frame & 3) || !(pad & (JOY_UP_MASK | JOY_DOWN_MASK | JOY_LEFT_MASK | JOY_RIGHT_MASK))) {
            continue;
        }
        if (JOY_LEFT(pad) && x > 1) {
            --x;
        }
        if (JOY_RIGHT(pad) && x < 23) {
            ++x;
        }
        if (JOY_UP(pad) && y > 5) {
            --y;
        }
        if (JOY_DOWN(pad) && y < 19) {
            ++y;
        }
        draw_hat(x, y);
    }
}
