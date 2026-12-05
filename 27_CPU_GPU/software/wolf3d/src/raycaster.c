#include <stdint.h>
#include "assets.h"

#define SCREEN_W 320
#define SCREEN_H 240
#define FB_STRIDE 512 /* GPU scanout allocates 256 32-bit words per row. */
#define FIX_ONE 65536
#define MOVE_STEP 5243
#define ENEMY_STEP 1311
#define TURN_SIN 1716
#define TURN_COS 65513
#define HUD_SCALE 6

typedef int32_t fx;

static fx player_x, player_y, dir_x, dir_y, plane_x, plane_y;
static fx guard_x, guard_y;
static fx z_buffer[SCREEN_W];
static uint8_t guard_health, player_health;
static uint8_t guard_move_wait, guard_attack_wait, shot_flash;

static uint32_t abs_u32(int32_t value)
{
    uint32_t bits = (uint32_t)value;
    return value < 0 ? 0u - bits : bits;
}

static uint32_t mul_u16(uint16_t a, uint16_t b)
{
    uint32_t result = 0;
    uint32_t addend = a;
    for (int i = 0; i < 16; ++i) {
        if (b & 1u)
            result += addend;
        addend <<= 1;
        b >>= 1;
    }
    return result;
}

/* Q16.16 multiply using shifts and adds (RV32I has no M extension). */
static fx fx_mul(fx a, fx b)
{
    uint32_t ua = abs_u32(a), ub = abs_u32(b);
    uint16_t ah = (uint16_t)(ua >> 16), al = (uint16_t)ua;
    uint16_t bh = (uint16_t)(ub >> 16), bl = (uint16_t)ub;
    uint32_t product = (mul_u16(ah, bh) << 16)
                     + mul_u16(ah, bl)
                     + mul_u16(al, bh)
                     + (mul_u16(al, bl) >> 16);
    if ((a < 0) != (b < 0))
        product = 0u - product;
    return (fx)product;
}

static uint32_t udiv_rem(uint32_t numerator, uint32_t denominator,
                         uint32_t *remainder)
{
    uint32_t quotient = 0, rem = 0;
    if (denominator == 0) {
        *remainder = 0;
        return 0;
    }
    for (int bit = 31; bit >= 0; --bit) {
        rem = (rem << 1) | ((numerator >> bit) & 1u);
        quotient <<= 1;
        if (rem >= denominator) {
            rem -= denominator;
            quotient |= 1u;
        }
    }
    *remainder = rem;
    return quotient;
}

static uint32_t udiv(uint32_t numerator, uint32_t denominator)
{
    uint32_t remainder;
    return udiv_rem(numerator, denominator, &remainder);
}

static fx fx_div(fx numerator, fx denominator)
{
    uint32_t den = abs_u32(denominator), rem;
    if (den == 0)
        return 0;
    uint32_t whole = udiv_rem(abs_u32(numerator), den, &rem);
    uint32_t fraction = 0;
    for (int bit = 0; bit < 16; ++bit) {
        rem <<= 1;
        fraction <<= 1;
        if (rem >= den) {
            rem -= den;
            fraction |= 1u;
        }
    }
    uint32_t result = (whole << 16) | fraction;
    if ((numerator < 0) != (denominator < 0))
        result = 0u - result;
    return (fx)result;
}

static int map_tile(int x, int y)
{
    if (x < 0 || x >= 16 || y < 0 || y >= 16)
        return 1;
    return world_map[y][x];
}

static fx integer_fx(int value)
{
    return (fx)((uint32_t)value << 16);
}

static uint16_t shade_half(uint16_t color)
{
    return (uint16_t)((color & 0xF7DEu) >> 1);
}

static void rotate_player(int direction)
{
    fx sine = direction > 0 ? TURN_SIN : -TURN_SIN;
    fx old_x = dir_x, old_y = dir_y;
    dir_x = fx_mul(old_x, TURN_COS) - fx_mul(old_y, sine);
    dir_y = fx_mul(old_x, sine) + fx_mul(old_y, TURN_COS);
    old_x = plane_x;
    old_y = plane_y;
    plane_x = fx_mul(old_x, TURN_COS) - fx_mul(old_y, sine);
    plane_y = fx_mul(old_x, sine) + fx_mul(old_y, TURN_COS);
}

static void move_player(int direction)
{
    fx dx = fx_mul(dir_x, MOVE_STEP);
    fx dy = fx_mul(dir_y, MOVE_STEP);
    if (direction < 0) {
        dx = -dx;
        dy = -dy;
    }
    fx next_x = player_x + dx;
    fx next_y = player_y + dy;
    if (map_tile((int)(next_x >> 16), (int)(player_y >> 16)) == 0)
        player_x = next_x;
    if (map_tile((int)(player_x >> 16), (int)(next_y >> 16)) == 0)
        player_y = next_y;
}

static void shoot(void)
{
    shot_flash = 6;
    if (guard_health == 0)
        return;
    fx dx = guard_x - player_x;
    fx dy = guard_y - player_y;
    fx forward = fx_mul(dx, dir_x) + fx_mul(dy, dir_y);
    fx lateral = fx_mul(dx, -dir_y) + fx_mul(dy, dir_x);
    if (forward > 0 && abs_u32(lateral) < (uint32_t)(forward >> 3)
        && forward < z_buffer[SCREEN_W / 2])
        --guard_health;
}

void raycaster_init(void)
{
    player_x = 3 * FIX_ONE + FIX_ONE / 2;
    player_y = 3 * FIX_ONE + FIX_ONE / 2;
    dir_x = FIX_ONE;
    dir_y = 0;
    plane_x = 0;
    plane_y = 43100;
    guard_x = 6 * FIX_ONE + FIX_ONE / 2;
    guard_y = 3 * FIX_ONE + FIX_ONE / 2;
    guard_health = 3;
    player_health = 100;
    guard_move_wait = guard_attack_wait = shot_flash = 0;
    for (int x = 0; x < SCREEN_W; ++x)
        z_buffer[x] = 0x3FFFFFFF;
}

/* UART controls: W/S move, A/D turn, Space fires. */
void raycaster_input(uint8_t key)
{
    if (key >= 'A' && key <= 'Z')
        key = (uint8_t)(key + ('a' - 'A'));
    if (key == 'w')
        move_player(1);
    else if (key == 's')
        move_player(-1);
    else if (key == 'a')
        rotate_player(-1);
    else if (key == 'd')
        rotate_player(1);
    else if (key == ' ')
        shoot();
}

/* Consume every byte currently waiting in the UART receive queue. */
uint32_t raycaster_poll_input(int (*ready)(void), uint8_t (*read_byte)(void))
{
    uint32_t consumed = 0;
    while (ready()) {
        raycaster_input(read_byte());
        ++consumed;
    }
    return consumed;
}

void raycaster_tick(void)
{
    if (shot_flash)
        --shot_flash;
    if (guard_health == 0)
        return;

    fx dx = player_x - guard_x;
    fx dy = player_y - guard_y;
    uint32_t ax = abs_u32(dx), ay = abs_u32(dy);
    if (ax < 39322u && ay < 39322u) {
        if (guard_attack_wait)
            --guard_attack_wait;
        else {
            if (player_health > 10)
                player_health -= 10;
            else
                player_health = 0;
            guard_attack_wait = 60;
        }
        return;
    }

    if (guard_move_wait)
        --guard_move_wait;
    else {
        fx next_x = guard_x, next_y = guard_y;
        if (ax >= ay) {
            next_x += dx < 0 ? -ENEMY_STEP : ENEMY_STEP;
            if (map_tile((int)(next_x >> 16), (int)(next_y >> 16)) != 0) {
                next_x = guard_x;
                next_y += dy < 0 ? -ENEMY_STEP : ENEMY_STEP;
            }
        } else {
            next_y += dy < 0 ? -ENEMY_STEP : ENEMY_STEP;
            if (map_tile((int)(next_x >> 16), (int)(next_y >> 16)) != 0) {
                next_y = guard_y;
                next_x += dx < 0 ? -ENEMY_STEP : ENEMY_STEP;
            }
        }
        if (map_tile((int)(next_x >> 16), (int)(next_y >> 16)) == 0) {
            guard_x = next_x;
            guard_y = next_y;
        }
        guard_move_wait = 18;
    }
}

static void draw_guard(volatile uint16_t *framebuffer)
{
    if (guard_health == 0)
        return;
    fx sprite_x = guard_x - player_x;
    fx sprite_y = guard_y - player_y;
    fx determinant = fx_mul(plane_x, dir_y) - fx_mul(dir_x, plane_y);
    fx inverse = fx_div(FIX_ONE, determinant);
    fx transform_x = fx_mul(inverse,
        fx_mul(dir_y, sprite_x) - fx_mul(dir_x, sprite_y));
    fx transform_y = fx_mul(inverse,
        -fx_mul(plane_y, sprite_x) + fx_mul(plane_x, sprite_y));
    if (transform_y <= 0)
        return;

    fx screen_position = integer_fx(SCREEN_W / 2)
                       + fx_mul(integer_fx(SCREEN_W / 2), fx_div(transform_x, transform_y));
    int screen_x = (int)(screen_position >> 16);
    uint32_t size = udiv((uint32_t)SCREEN_H << 16, (uint32_t)transform_y);
    if (size > 2048)
        size = 2048;
    if (size == 0)
        return;
    int start_x = screen_x - (int)(size / 2);
    int start_y = SCREEN_H / 2 - (int)(size / 2);
    int end_x = start_x + (int)size - 1;
    int end_y = start_y + (int)size - 1;
    int first_x = start_x < 0 ? 0 : start_x;
    int last_x = end_x >= SCREEN_W ? SCREEN_W - 1 : end_x;
    int first_y = start_y < 0 ? 0 : start_y;
    int last_y = end_y >= SCREEN_H ? SCREEN_H - 1 : end_y;
    fx texture_step = (fx)udiv(16u << 16, size);

    for (int x = first_x; x <= last_x; ++x) {
        if (transform_y >= z_buffer[x])
            continue;
        int texture_x = (int)udiv((uint32_t)(x - start_x) << 4, size);
        if (texture_x > 15)
            continue;
        fx texture_position = fx_mul(integer_fx(first_y - start_y), texture_step);
        volatile uint16_t *pixel = framebuffer + first_y * FB_STRIDE + x;
        for (int y = first_y; y <= last_y; ++y) {
            int texture_y = (int)(((uint32_t)texture_position >> 16) & 15u);
            uint8_t color_index = guard_sprite[texture_y][texture_x];
            if (color_index)
                *pixel = palette_rgb565[color_index];
            pixel += FB_STRIDE;
            texture_position += texture_step;
        }
    }
}

static void draw_hud(volatile uint16_t *framebuffer)
{
    /* 100-pixel health bar, with a dark empty track. */
    for (int y = 221; y < 229; ++y) {
        volatile uint16_t *pixel = framebuffer + y * FB_STRIDE + 10;
        for (int x = 0; x < 100; ++x) {
            uint16_t color = x < player_health ? 0x07E0u : 0x4208u;
            pixel[x] = color;
        }
    }

    int origin_x = (SCREEN_W - 16 * HUD_SCALE) / 2;
    int origin_y = SCREEN_H - 16 * HUD_SCALE;
    for (int sy = 0; sy < 16; ++sy) {
        for (int sx = 0; sx < 16; ++sx) {
            uint8_t color_index = pistol_sprite[sy][sx];
            if (color_index == 0)
                continue;
            uint16_t color = palette_rgb565[color_index];
            for (int dy = 0; dy < HUD_SCALE; ++dy) {
                volatile uint16_t *pixel = framebuffer
                    + (origin_y + sy * HUD_SCALE + dy) * FB_STRIDE
                    + origin_x + sx * HUD_SCALE;
                for (int dx = 0; dx < HUD_SCALE; ++dx)
                    pixel[dx] = color;
            }
        }
    }

    if (shot_flash) {
        for (int y = origin_y; y < origin_y + 24; ++y) {
            volatile uint16_t *pixel = framebuffer + y * FB_STRIDE + SCREEN_W / 2 - 6;
            for (int x = 0; x < 12; ++x)
                pixel[x] = (x == 0 || x == 11 || y == origin_y || y == origin_y + 23)
                         ? 0xFEA0u : 0xFFFFu;
        }
    }

    /* Simple center crosshair and remaining enemy-health marks. */
    framebuffer[(SCREEN_H / 2) * FB_STRIDE + SCREEN_W / 2] = 0xFFFFu;
    framebuffer[(SCREEN_H / 2) * FB_STRIDE + SCREEN_W / 2 - 2] = 0xFFFFu;
    framebuffer[(SCREEN_H / 2) * FB_STRIDE + SCREEN_W / 2 + 2] = 0xFFFFu;
    framebuffer[(SCREEN_H / 2 - 2) * FB_STRIDE + SCREEN_W / 2] = 0xFFFFu;
    framebuffer[(SCREEN_H / 2 + 2) * FB_STRIDE + SCREEN_W / 2] = 0xFFFFu;
    for (int i = 0; i < guard_health; ++i)
        framebuffer[8 * FB_STRIDE + SCREEN_W / 2 - 4 + i * 4] = 0xF800u;
}

void raycaster_render(volatile uint16_t *framebuffer)
{
    volatile uint16_t *row = framebuffer;
    for (int y = 0; y < SCREEN_H; ++y) {
        uint16_t color = y < SCREEN_H / 2 ? 0x2945u : 0x5245u;
        for (int x = 0; x < SCREEN_W; ++x)
            row[x] = color;
        row += FB_STRIDE;
    }

    int32_t camera_x = -FIX_ONE;
    int camera_error = 0;
    for (int x = 0; x < SCREEN_W; ++x) {
        fx ray_x = dir_x + fx_mul(plane_x, camera_x);
        fx ray_y = dir_y + fx_mul(plane_y, camera_x);
        int map_x = (int)(player_x >> 16);
        int map_y = (int)(player_y >> 16);
        fx delta_x = ray_x == 0 ? 0x3FFFFFFF : fx_div(FIX_ONE, (fx)abs_u32(ray_x));
        fx delta_y = ray_y == 0 ? 0x3FFFFFFF : fx_div(FIX_ONE, (fx)abs_u32(ray_y));
        fx side_x, side_y;
        int step_x, step_y;

        if (ray_x < 0) {
            step_x = -1;
            side_x = fx_mul(player_x - integer_fx(map_x), delta_x);
        } else {
            step_x = 1;
            side_x = fx_mul(integer_fx(map_x + 1) - player_x, delta_x);
        }
        if (ray_y < 0) {
            step_y = -1;
            side_y = fx_mul(player_y - integer_fx(map_y), delta_y);
        } else {
            step_y = 1;
            side_y = fx_mul(integer_fx(map_y + 1) - player_y, delta_y);
        }

        int side = 0, tile = 0;
        for (int steps = 0; steps < 64 && tile == 0; ++steps) {
            if (side_x < side_y) {
                side_x += delta_x;
                map_x += step_x;
                side = 0;
            } else {
                side_y += delta_y;
                map_y += step_y;
                side = 1;
            }
            tile = map_tile(map_x, map_y);
        }

        fx distance = side == 0 ? side_x - delta_x : side_y - delta_y;
        if (distance < 1)
            distance = 1;
        z_buffer[x] = distance;
        uint32_t line_height = udiv((uint32_t)SCREEN_H << 16, (uint32_t)distance);
        if (line_height > 2048)
            line_height = 2048;
        int draw_top = SCREEN_H / 2 - (int)(line_height / 2);
        int draw_bottom = SCREEN_H / 2 + (int)(line_height / 2);
        int clipped_top = draw_top < 0 ? 0 : draw_top;
        int clipped_bottom = draw_bottom >= SCREEN_H ? SCREEN_H - 1 : draw_bottom;

        fx wall_coordinate = side == 0
            ? player_y + fx_mul(distance, ray_y)
            : player_x + fx_mul(distance, ray_x);
        int texture_x = (int)(((uint32_t)wall_coordinate >> 10) & 63u);
        if ((side == 0 && ray_x > 0) || (side == 1 && ray_y < 0))
            texture_x = 63 - texture_x;
        int texture_id = tile > 0 && tile <= 3 ? tile - 1 : 0;
        fx texture_step = (fx)udiv(64u << 16, line_height ? line_height : 1);
        int row_offset = clipped_top - draw_top;
        fx texture_position = fx_mul(integer_fx(row_offset), texture_step);
        volatile uint16_t *column = framebuffer + x + clipped_top * FB_STRIDE;
        for (int y = clipped_top; y <= clipped_bottom; ++y) {
            int texture_y = (int)(((uint32_t)texture_position >> 16) & 63u);
            uint8_t palette_index = wall_texture[texture_id][texture_y][texture_x];
            uint16_t color = palette_rgb565[palette_index & 15u];
            if (side)
                color = shade_half(color);
            *column = color;
            column += FB_STRIDE;
            texture_position += texture_step;
        }

        camera_x += 409;
        camera_error += 192;
        if (camera_error >= 320) {
            ++camera_x;
            camera_error -= 320;
        }
    }
    draw_guard(framebuffer);
    draw_hud(framebuffer);
}
