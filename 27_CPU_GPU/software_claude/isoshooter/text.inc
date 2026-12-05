/* ==========================================================================
 *  3x5 pixel font (digits, capitals, a little punctuation)
 *  Each row is 3 bits: 4 = left pixel, 2 = middle, 1 = right.
 * ========================================================================*/
#define G(a, b, c, d, e) ((uint16_t)(((a) << 12) | ((b) << 9) | ((c) << 6) | ((d) << 3) | (e)))

static const uint16_t font[59] = {          /* ' ' (32) .. 'Z' (90) */
    [' ' - 32] = 0,
    ['!' - 32] = G(2, 2, 2, 0, 2),
    ['-' - 32] = G(0, 0, 7, 0, 0),
    ['/' - 32] = G(1, 1, 2, 4, 4),
    ['0' - 32] = G(7, 5, 5, 5, 7), ['1' - 32] = G(2, 6, 2, 2, 7),
    ['2' - 32] = G(7, 1, 7, 4, 7), ['3' - 32] = G(7, 1, 3, 1, 7),
    ['4' - 32] = G(5, 5, 7, 1, 1), ['5' - 32] = G(7, 4, 7, 1, 7),
    ['6' - 32] = G(7, 4, 7, 5, 7), ['7' - 32] = G(7, 1, 1, 2, 2),
    ['8' - 32] = G(7, 5, 7, 5, 7), ['9' - 32] = G(7, 5, 7, 1, 7),
    [':' - 32] = G(0, 2, 0, 2, 0),
    ['A' - 32] = G(2, 5, 7, 5, 5), ['B' - 32] = G(6, 5, 6, 5, 6),
    ['C' - 32] = G(3, 4, 4, 4, 3), ['D' - 32] = G(6, 5, 5, 5, 6),
    ['E' - 32] = G(7, 4, 6, 4, 7), ['F' - 32] = G(7, 4, 6, 4, 4),
    ['G' - 32] = G(3, 4, 5, 5, 3), ['H' - 32] = G(5, 5, 7, 5, 5),
    ['I' - 32] = G(7, 2, 2, 2, 7), ['J' - 32] = G(1, 1, 1, 5, 2),
    ['K' - 32] = G(5, 5, 6, 5, 5), ['L' - 32] = G(4, 4, 4, 4, 7),
    ['M' - 32] = G(5, 7, 7, 5, 5), ['N' - 32] = G(6, 5, 5, 5, 5),
    ['O' - 32] = G(2, 5, 5, 5, 2), ['P' - 32] = G(6, 5, 6, 4, 4),
    ['Q' - 32] = G(2, 5, 5, 7, 3), ['R' - 32] = G(6, 5, 6, 5, 5),
    ['S' - 32] = G(3, 4, 2, 1, 6), ['T' - 32] = G(7, 2, 2, 2, 2),
    ['U' - 32] = G(5, 5, 5, 5, 7), ['V' - 32] = G(5, 5, 5, 5, 2),
    ['W' - 32] = G(5, 5, 7, 7, 5), ['X' - 32] = G(5, 5, 2, 5, 5),
    ['Y' - 32] = G(5, 5, 2, 2, 2), ['Z' - 32] = G(7, 1, 2, 4, 7),
};

static int text_len(const char *s)
{
    int n = 0;

    while (s[n])
        n++;
    return n;
}

/* Width in pixels of a string at `scale` (4 columns per character, the last
 * one being the gap, which the final character does not need). */
static int text_width(const char *s, int scale)
{
    int n = text_len(s);

    return n ? ((n) * (scale << 2)) - scale : 0;
}

/* One glyph row at a time, set pixels merged into runs: one rectangle per
 * run instead of one per pixel. */
static void draw_text(int x, int y, int scale, const char *s, uint16_t color)
{
    for (; *s; s++, x += scale << 2) {
        int c = *s, row;
        uint16_t bits;

        if (c >= 'a' && c <= 'z')
            c -= 'a' - 'A';
        if (c < 32 || c > 'Z')
            continue;
        bits = font[c - 32];
        for (row = 0; row < 5; row++) {
            int r   = (bits >> (12 - (row << 1) - row)) & 7;
            int ry  = y + ((row) * (scale));
            int col = 0;

            while (col < 3) {
                int start;

                if (!(r & (4 >> col))) {
                    col++;
                    continue;
                }
                start = col;
                while (col < 3 && (r & (4 >> col)))
                    col++;
                draw_rect(x + ((start) * (scale)), ry,
                          x + ((col) * (scale)), ry + scale, color);
            }
        }
    }
}

/* Text centred on the screen with a dark box behind it. */
static void draw_banner(int y, int scale, const char *s, uint16_t color)
{
    int w = text_width(s, scale);
    int x = CX - (w >> 1);

    draw_rect(x - scale - 2, y - scale - 2, x + w + scale + 2,
              y + ((5) * (scale)) + scale + 2, RGB(16, 16, 20));
    draw_text(x, y, scale, s, color);
}

/* Unsigned decimal without division: repeated subtraction of powers of 10. */
static void fmt_uint(char *buf, uint32_t v, int min_digits)
{
    static const uint32_t pow10[6] = { 100000, 10000, 1000, 100, 10, 1 };
    int i, started = 0, n = 0;

    for (i = 0; i < 6; i++) {
        char d = '0';

        while (v >= pow10[i]) {
            v -= pow10[i];
            d++;
        }
        if (d != '0' || started || 6 - i <= min_digits) {
            buf[n++] = d;
            started = 1;
        }
    }
    buf[n] = 0;
}

