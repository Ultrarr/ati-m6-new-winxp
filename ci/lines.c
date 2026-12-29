/* Compare both drivers' clipped runs with a pixel-at-a-time rasterizer.
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 17, H = 13 };
static struct { int left, top, right, bottom; } clip;
static unsigned char actual[H][W], expected[H][W];
static int runs;

static void Box(int l, int t, int r, int b)
{
    runs++;
    for (int y = t < clip.top ? clip.top : t; y < b && y < clip.bottom; y++)
        for (int x = l < clip.left ? clip.left : l; x < r && x < clip.right; x++)
            actual[y][x]++;
}

#define Line line98
#include "../driver/line.h"
#undef Line
#define TIES_LEFT
#define Line lineXP
#include "../driver/line.h"

static void check(int xp, int x0, int y0, int x1, int y1)
{
    int dx = abs(x1 - x0), dy = abs(y1 - y0);
    int sx = x1 > x0 ? 1 : -1, sy = y1 > y0 ? 1 : -1;
    int major = dx >= dy ? dx : dy, minor = dx >= dy ? dy : dx;
    int tie = xp && dy > dx ? sx < 0 : sy < 0;
    int x = x0, y = y0, error = 0;

    memset(actual, 0, sizeof actual);
    memset(expected, 0, sizeof expected);
    runs = 0;
    (xp ? lineXP : line98)(x0, y0, x1, y1);
    for (int i = 0; i < major; i++) {
        if (x >= clip.left && x < clip.right && y >= clip.top && y < clip.bottom)
            expected[y][x]++;
        error += minor;
        int step = 2 * error > major || (2 * error == major && tie);
        if (step)
            error -= major;
        if (dx >= dy || step)
            x += sx;
        if (dy > dx || step)
            y += sy;
    }
    if (memcmp(actual, expected, sizeof actual) ||
        runs > (dx >= dy ? clip.right - clip.left : clip.bottom - clip.top)) {
        fprintf(stderr, "%s (%d,%d)->(%d,%d) clip %d,%d..%d,%d, %d runs\n",
                xp ? "XP" : "98", x0, y0, x1, y1, clip.left, clip.top, clip.right, clip.bottom, runs);
        exit(1);
    }
}

int main(void)
{
    for (int xp = 0; xp <= 1; xp++) {
        for (int margin = 0; margin <= 6; margin += 3) {
            clip.left = clip.top = margin;
            clip.right = W - margin;
            clip.bottom = H - margin;
            for (int y = -3; y <= H + 3; y++)
                for (int x = -3; x <= W + 3; x++)
                    for (int v = -3; v <= H + 3; v++)
                        for (int u = -3; u <= W + 3; u++)
                            check(xp, x, y, u, v);
            int m = xp ? 0xfffff : 4095;
            check(xp, -m, -m, m, m);
            check(xp, m, m, -m, -m);
            check(xp, m, -m / 2, -m, m / 2 + 12);
            check(xp, -m / 2, m, m / 2 + 12, -m);
            check(xp, m, 7, -m, 6);
            check(xp, 6, -m, 7, m);
        }
    }
    puts("Clipped lines: Windows 98 and XP passed");
    return 0;
}
