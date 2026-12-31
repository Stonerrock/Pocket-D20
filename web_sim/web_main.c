#include "bsp/display.h"
#include "driver/gpio.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "ui.h"

#include <emscripten.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define SIM_W 466
#define SIM_H 466

static uint16_t s_draw_buf[SIM_W * SIM_H];
static uint8_t s_rgba[SIM_W * SIM_H * 4];
static int s_frame_dirty = 0;

static int s_ptr_x = SIM_W / 2;
static int s_ptr_y = SIM_H / 2;
static int s_ptr_pressed = 0;
static int s_boot_held = 0;
static uint32_t s_rng = 0x9E3779B9u;

EM_JS(void, js_blit_canvas, (const uint8_t *rgba_ptr, int w, int h), {
    if (!Module._pd20Ctx) {
        const c = document.getElementById('simCanvas');
        if (!c) return;
        Module._pd20Ctx = c.getContext('2d');
        Module._pd20Img = Module._pd20Ctx.createImageData(w, h);
    }
    const len = w * h * 4;
    Module._pd20Img.data.set(HEAPU8.subarray(rgba_ptr, rgba_ptr + len));
    Module._pd20Ctx.putImageData(Module._pd20Img, 0, 0);
});

EM_JS(void, js_set_brightness, (int pct), {
    const c = document.getElementById('simCanvas');
    if (c) {
        const v = Math.max(0.05, Math.min(1.0, pct / 100.0));
        c.style.filter = 'brightness(' + v.toFixed(2) + ')';
    }
});

int64_t esp_timer_get_time(void) {
    return (int64_t)(emscripten_get_now() * 1000.0);
}

uint32_t esp_random(void) {
    uint32_t x = s_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_rng = x ? x : 0xA5A5A5A5u;
    return s_rng;
}

int gpio_get_level(gpio_num_t gpio_num) {
    if (gpio_num == GPIO_NUM_0) {
        return s_boot_held ? 0 : 1; /* Active-low BOOT button */
    }
    return 1;
}

esp_err_t bsp_display_brightness_set(int brightness_percent) {
    js_set_brightness(brightness_percent);
    return ESP_OK;
}

static uint32_t lv_tick_now(void) {
    return (uint32_t)emscripten_get_now();
}

static void disp_flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    const uint16_t *src = (const uint16_t *)px_map;
    for (int32_t y = area->y1; y <= area->y2; y++) {
        uint8_t *dst = s_rgba + ((size_t)y * SIM_W + (size_t)area->x1) * 4u;
        for (int32_t x = area->x1; x <= area->x2; x++) {
            uint16_t p = *src++;
            uint8_t r = (uint8_t)((p >> 11) & 0x1Fu);
            uint8_t g = (uint8_t)((p >> 5) & 0x3Fu);
            uint8_t b = (uint8_t)(p & 0x1Fu);
            dst[0] = (uint8_t)((r << 3) | (r >> 2));
            dst[1] = (uint8_t)((g << 2) | (g >> 4));
            dst[2] = (uint8_t)((b << 3) | (b >> 2));
            dst[3] = 255u;
            dst += 4;
        }
    }
    s_frame_dirty = 1;
    lv_display_flush_ready(disp);
}

static void indev_read_cb(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    data->point.x = s_ptr_x;
    data->point.y = s_ptr_y;
    data->state = s_ptr_pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

EMSCRIPTEN_KEEPALIVE void pocket_web_pointer(int x, int y, int pressed) {
    if (x < 0) x = 0;
    if (x >= SIM_W) x = SIM_W - 1;
    if (y < 0) y = 0;
    if (y >= SIM_H) y = SIM_H - 1;
    s_ptr_x = x;
    s_ptr_y = y;
    s_ptr_pressed = pressed ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE void pocket_web_side_key(int dir) {
    tami_ui_side_key(dir);
}

EMSCRIPTEN_KEEPALIVE void pocket_web_set_boot_held(int held) {
    s_boot_held = held ? 1 : 0;
}

static void sim_loop(void) {
    lv_timer_handler();
    if (s_frame_dirty) {
        s_frame_dirty = 0;
        js_blit_canvas(s_rgba, SIM_W, SIM_H);
    }
}

int main(void) {
    s_rng ^= (uint32_t)(emscripten_get_now() * 1000.0);
    if (s_rng == 0) s_rng = 0x13579BDFu;

    lv_init();
    lv_tick_set_cb(lv_tick_now);

    lv_display_t *disp = lv_display_create(SIM_W, SIM_H);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(disp, s_draw_buf, NULL, sizeof(s_draw_buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(disp, disp_flush_cb);

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, indev_read_cb);

    tami_ui_init(NULL, NULL, NULL);
    lv_timer_handler();
    js_blit_canvas(s_rgba, SIM_W, SIM_H);

    emscripten_set_main_loop(sim_loop, 60, 1);
    return 0;
}
