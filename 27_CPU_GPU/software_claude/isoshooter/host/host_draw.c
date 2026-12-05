/* ===========================================================================
 *  host_draw.c -- draw.h in software, for the PC test (not part of the image)
 *  Same clipping and the same pixel-centre triangle rule as the GPU, plus a
 *  count of the GPU command words a frame would need.
 * ==========================================================================*/
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "../draw.h"

uint16_t host_fb[240][320];
long     host_words;          /* GPU FIFO words this frame */
long     host_cmds;

void draw_clear(uint16_t color)
{
    int x, y;

    for (y = 0; y < 240; y++)
        for (x = 0; x < 320; x++)
            host_fb[y][x] = color;
    host_words += 1;
    host_cmds++;
}

void draw_rect(int x0, int y0, int x1, int y1, uint16_t color)
{
    int x, y;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > 320) x1 = 320;
    if (y1 > 240) y1 = 240;
    if (x1 <= x0 || y1 <= y0)
        return;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++)
            host_fb[y][x] = color;
    host_words += 3;
    host_cmds++;
}

static long edge(long ax, long ay, long bx, long by, long px, long py)
{
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

void draw_tri(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t color)
{
    long area = edge(x0, y0, x1, y1, x2, y2);
    int x, y;

    host_words += 4;
    host_cmds++;
    if (area == 0)
        return;
    for (y = 0; y < 240; y++)
        for (x = 0; x < 320; x++) {
            long px = 2 * x + 1, py = 2 * y + 1;      /* pixel centre, doubled */
            long e0 = edge(2 * x0, 2 * y0, 2 * x1, 2 * y1, px, py);
            long e1 = edge(2 * x1, 2 * y1, 2 * x2, 2 * y2, px, py);
            long e2 = edge(2 * x2, 2 * y2, 2 * x0, 2 * y0, px, py);

            if (area > 0 ? (e0 >= 0 && e1 >= 0 && e2 >= 0)
                         : (e0 <= 0 && e1 <= 0 && e2 <= 0))
                host_fb[y][x] = color;
        }
}

/* ---- minimal PNG writer (stored deflate blocks, no zlib needed) ---------- */
static uint32_t crc_table[256];

static void crc_init(void)
{
    uint32_t c;
    int n, k;

    for (n = 0; n < 256; n++) {
        c = (uint32_t)n;
        for (k = 0; k < 8; k++)
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
}

static uint32_t crc(uint32_t c, const uint8_t *p, size_t n)
{
    while (n--)
        c = crc_table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c;
}

static void be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}

static void chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len)
{
    uint8_t hdr[8];
    uint32_t c;

    be32(hdr, len);
    memcpy(hdr + 4, type, 4);
    fwrite(hdr, 1, 8, f);
    if (len)
        fwrite(data, 1, len, f);
    c = crc(0xFFFFFFFFu, hdr + 4, 4);
    c = crc(c, data, len) ^ 0xFFFFFFFFu;
    be32(hdr, c);
    fwrite(hdr, 1, 4, f);
}

int host_save_png(const char *path)
{
    static uint8_t raw[240 * (1 + 320 * 3)];
    static uint8_t z[sizeof raw + 2 + 4 + 5 * (sizeof raw / 65535 + 1)];
    uint8_t ihdr[13];
    size_t n = 0, zn = 0, off;
    uint32_t a = 1, b = 0;
    FILE *f;
    int x, y;

    if (!crc_table[1])
        crc_init();

    for (y = 0; y < 240; y++) {
        raw[n++] = 0;                              /* filter: none */
        for (x = 0; x < 320; x++) {
            uint16_t c = host_fb[y][x];
            uint8_t r = (uint8_t)((c >> 11) << 3), g = (uint8_t)(((c >> 5) & 63) << 2),
                    bl = (uint8_t)((c & 31) << 3);
            raw[n++] = (uint8_t)(r | r >> 5);
            raw[n++] = (uint8_t)(g | g >> 6);
            raw[n++] = (uint8_t)(bl | bl >> 5);
        }
    }

    z[zn++] = 0x78; z[zn++] = 0x01;
    for (off = 0; off < n; ) {
        size_t len = n - off > 65535 ? 65535 : n - off;

        z[zn++] = (off + len == n) ? 1 : 0;
        z[zn++] = (uint8_t)len;  z[zn++] = (uint8_t)(len >> 8);
        z[zn++] = (uint8_t)~len; z[zn++] = (uint8_t)(~len >> 8);
        memcpy(z + zn, raw + off, len);
        zn += len;
        off += len;
    }
    for (off = 0; off < n; off++) {
        a = (a + raw[off]) % 65521u;
        b = (b + a) % 65521u;
    }
    be32(z + zn, (b << 16) | a);
    zn += 4;

    f = fopen(path, "wb");
    if (!f)
        return -1;
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    be32(ihdr, 320); be32(ihdr + 4, 240);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "IDAT", z, (uint32_t)zn);
    chunk(f, "IEND", NULL, 0);
    fclose(f);
    return 0;
}
