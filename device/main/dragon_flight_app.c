#include "dragon_flight_app.h"

#include "app_audio.h"
#include "app_lang.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "highscores.h"
#include "nvs.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>

static const char *TAG = "dragon_flight";
static const char *NVS_NS = "pocket_dragon";

#define CAVE_TOP_Y     64
#define CAVE_BOT_Y     396
#define DRAGON_X       151 /* Screen-X (center 233 - 82) */
#define DRAGON_HALF_W  16
#define DRAGON_HALF_H  12
#define PILLAR_COUNT   3
#define PILLAR_W       42
#define PILLAR_SPACE   186
#define EMBER_COUNT    6
#define RISE_ACCEL     280.0f
#define FALL_GRAVITY   320.0f
#define MAX_VY_UP      130.0f
#define MAX_VY_DOWN    155.0f

typedef enum {
    DRAG_ST_READY = 0,
    DRAG_ST_FLY,
    DRAG_ST_GAMEOVER,
    DRAG_ST_TOP5
} DragState;

typedef struct {
    float x;
    int gap_y;
    int gap_h;
    uint8_t passed;
    uint8_t coin_taken;
    int coin_y;
} Pillar;

static int s_active = 0;
static DragState s_state = DRAG_ST_READY;
static int s_holding = 0;
static float s_dy = 225.0f;
static float s_vy = 0.0f;
static float s_speed = 115.0f;
static float s_wing_t = 0.0f;
static uint32_t s_score = 0;
static uint32_t s_best = 0;
static uint32_t s_pillars_passed = 0;
static uint32_t s_coins = 0;
static uint32_t s_last_tick_ms = 0;
static uint32_t s_last_flap_ms = 0;
static uint32_t s_last_act_ms = 0;
static HsTable s_hs;
static int s_hs_submitted = 0;

static Pillar s_pillars[PILLAR_COUNT];
static float s_ex[EMBER_COUNT], s_ey[EMBER_COUNT];
static float s_espd[EMBER_COUNT];

/* UI */
static lv_obj_t *s_layer;
static lv_obj_t *s_hud_lab;
static lv_obj_t *s_ready_chip;
static lv_obj_t *s_ready_lab;
static lv_obj_t *s_ember[EMBER_COUNT];
static lv_obj_t *s_top_pil[PILLAR_COUNT];
static lv_obj_t *s_bot_pil[PILLAR_COUNT];
static lv_obj_t *s_coin[PILLAR_COUNT];
static lv_obj_t *s_dragon_wrap;
static lv_obj_t *s_dragon_wing;
static lv_obj_t *s_dragon_flame;

static lv_obj_t *s_ov_box;
static lv_obj_t *s_ov_title;
static lv_obj_t *s_ov_body;
static lv_obj_t *s_ov_btn;

static lv_obj_t *s_fly_hit;
static lv_obj_t *s_reset_btn;
static lv_obj_t *s_top5_btn;
static lv_timer_t *s_tm;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static void nvs_load(void) {
    s_best = 0;
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        uint32_t v = 0;
        if (nvs_get_u32(h, "best", &v) == ESP_OK) s_best = v;
        nvs_close(h);
    }
    hs_load(NVS_NS, &s_hs);
}

static void nvs_save(void) {
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        (void)nvs_set_u32(h, "best", s_best);
        (void)nvs_commit(h);
        nvs_close(h);
    }
}

static void render_hud(void) {
    char buf[48];
    snprintf(buf, sizeof(buf), "%luP  |  Best: %luP",
             (unsigned long)s_score, (unsigned long)s_best);
    lv_label_set_text(s_hud_lab, buf);
    lv_label_set_text(s_ready_lab, app_tr("Halten zum Fliegen!", "Hold to fly!"));
    app_set_btn_text(s_reset_btn, app_tr("Neu", "Reset"));
    app_set_btn_text(s_top5_btn, "Top 5");
}

static void set_overlay(int show, const char *title, const char *body, const char *btn_txt, int accent) {
    app_set_hidden(s_ov_box, !show);
    app_set_hidden(s_ov_btn, !show);
    app_set_hidden(s_fly_hit, show);
    if (show) {
        app_set_hidden(s_reset_btn, 1);
        app_set_hidden(s_top5_btn, 1);
        app_set_hidden(s_ready_chip, 1);
        lv_label_set_text(s_ov_title, title);
        lv_label_set_text(s_ov_body, body);
        app_set_btn_text(s_ov_btn, btn_txt);
        app_style_btn(s_ov_btn, accent);
    }
}

static void randomize_pillar(Pillar *p, float x) {
    int gap_h = 140 - (int)(s_pillars_passed * 2u);
    if (gap_h < 108) gap_h = 108;
    int min_gy = CAVE_TOP_Y + 34 + gap_h / 2;
    int max_gy = CAVE_BOT_Y - 34 - gap_h / 2;
    int span = max_gy - min_gy + 1;
    if (span < 1) span = 1;
    p->x = x;
    p->gap_h = gap_h;
    p->gap_y = min_gy + (int)(esp_random() % (uint32_t)span);
    p->passed = 0;
    p->coin_taken = 0;
    p->coin_y = p->gap_y + ((int)(esp_random() % 31u) - 15);
}

static void sync_pillar_ui(int i) {
    const Pillar *p = &s_pillars[i];
    int ix = (int)lroundf(p->x);
    int top_h = (p->gap_y - p->gap_h / 2) - CAVE_TOP_Y;
    if (top_h < 6) top_h = 6;
    lv_obj_set_pos(s_top_pil[i], ix, CAVE_TOP_Y);
    lv_obj_set_size(s_top_pil[i], PILLAR_W, top_h);

    int bot_y = p->gap_y + p->gap_h / 2;
    int bot_h = CAVE_BOT_Y - bot_y;
    if (bot_h < 6) bot_h = 6;
    lv_obj_set_pos(s_bot_pil[i], ix, bot_y);
    lv_obj_set_size(s_bot_pil[i], PILLAR_W, bot_h);

    if (!p->coin_taken) {
        lv_obj_set_pos(s_coin[i], ix + PILLAR_W / 2 - 8, p->coin_y - 8);
        app_set_hidden(s_coin[i], 0);
    } else {
        app_set_hidden(s_coin[i], 1);
    }
}

static void sync_dragon_ui(void) {
    lv_obj_set_pos(s_dragon_wrap, DRAGON_X - 26, (int)lroundf(s_dy) - 18);
    int wy = s_holding ? ((int)(sinf(s_wing_t * 22.0f) * 5.0f) - 2)
                       : ((int)(sinf(s_wing_t * 5.0f) * 2.0f) + 2);
    lv_obj_set_pos(s_dragon_wing, 14, 10 + wy);
    app_set_hidden(s_dragon_flame, !s_holding);
}

static void reset_to_ready(void) {
    s_state = DRAG_ST_READY;
    s_holding = 0;
    s_dy = 228.0f;
    s_vy = 0.0f;
    s_speed = 105.0f;
    s_score = 0;
    s_pillars_passed = 0;
    s_coins = 0;
    s_hs_submitted = 0;
    s_last_tick_ms = now_ms();

    for (int i = 0; i < PILLAR_COUNT; i++) {
        randomize_pillar(&s_pillars[i], 470.0f + (float)(i * PILLAR_SPACE));
        sync_pillar_ui(i);
    }
    for (int i = 0; i < EMBER_COUNT; i++) {
        s_ex[i] = (float)(esp_random() % 460u);
        s_ey[i] = (float)(CAVE_TOP_Y + 18 + (esp_random() % (uint32_t)(CAVE_BOT_Y - CAVE_TOP_Y - 36)));
        s_espd[i] = 28.0f + (float)(esp_random() % 32u);
        lv_obj_set_pos(s_ember[i], (int)s_ex[i], (int)s_ey[i]);
    }
    sync_dragon_ui();
    set_overlay(0, "", "", "", 0);
    app_set_hidden(s_ready_chip, 0);
    app_set_hidden(s_reset_btn, 0);
    app_set_hidden(s_top5_btn, 0);
    app_set_hidden(s_fly_hit, 0);
    render_hud();
}

static void on_drag_hs_done(const char *name4, void *ud) {
    (void)ud;
    if (!s_active) return;
    hs_insert(&s_hs, name4, s_score, (uint16_t)s_pillars_passed);
    hs_save(NVS_NS, &s_hs);
    char body[192];
    hs_format_lines(&s_hs, body, sizeof(body), " P");
    s_state = DRAG_ST_GAMEOVER;
    set_overlay(1, app_tr("TOP 5 DRACHEN", "TOP 5 DRAGONS"), body,
                app_tr("NOCHMAL", "AGAIN"), 1);
}

static void trigger_crash(void) {
    s_holding = 0;
    app_set_hidden(s_dragon_flame, 1);
    app_audio_play(APP_SFX_HIT);
    app_audio_play(APP_SFX_GAME_OVER);
    if (s_score > s_best) {
        s_best = s_score;
        nvs_save();
    }
    render_hud();
    s_state = DRAG_ST_GAMEOVER;
    app_set_hidden(s_fly_hit, 1);
    app_set_hidden(s_reset_btn, 1);
    app_set_hidden(s_top5_btn, 1);

    if (s_score > 0u && !s_hs_submitted && hs_qualifies(&s_hs, s_score)) {
        s_hs_submitted = 1;
        char sub[48];
        snprintf(sub, sizeof(sub), app_tr("Score: %lu P", "Score: %lu pts"), (unsigned long)s_score);
        set_overlay(0, "", "", "", 0);
        hs_picker_open(app_tr("NEUE TOP 5!", "NEW TOP 5!"), sub, on_drag_hs_done, NULL);
    } else {
        char body[128];
        snprintf(body, sizeof(body),
                 app_tr("Saeulen: %lu  |  Muenzen: %lu\nScore: %lu P (Best: %lu P)",
                        "Pillars: %lu  |  Coins: %lu\nScore: %lu pts (Best: %lu)"),
                 (unsigned long)s_pillars_passed, (unsigned long)s_coins,
                 (unsigned long)s_score, (unsigned long)s_best);
        set_overlay(1, app_tr("ABGESTUERZT!", "CRASHED!"), body,
                    app_tr("NOCHMAL", "AGAIN"), 2);
    }
}

static void on_timer(lv_timer_t *tm) {
    (void)tm;
    if (!s_active || app_host_is_paused()) {
        s_holding = 0;
        s_last_tick_ms = now_ms();
        return;
    }
    uint32_t now = now_ms();
    uint32_t dt_ms = now - s_last_tick_ms;
    s_last_tick_ms = now;
    if (dt_ms > 50u) dt_ms = 50u;
    float dt = (float)dt_ms / 1000.0f;
    s_wing_t += dt;

    /* Glut-Funken sanft im Hintergrund scrollen */
    for (int i = 0; i < EMBER_COUNT; i++) {
        float mul = (s_state == DRAG_ST_FLY) ? 1.0f : 0.35f;
        s_ex[i] -= s_espd[i] * mul * dt;
        if (s_ex[i] < -10.0f) {
            s_ex[i] = 472.0f;
            s_ey[i] = (float)(CAVE_TOP_Y + 18 + (esp_random() % (uint32_t)(CAVE_BOT_Y - CAVE_TOP_Y - 36)));
        }
        lv_obj_set_pos(s_ember[i], (int)s_ex[i], (int)s_ey[i]);
    }

    if (s_state == DRAG_ST_READY) {
        s_dy = 228.0f + sinf(s_wing_t * 3.0f) * 10.0f;
        sync_dragon_ui();
        return;
    }
    if (s_state != DRAG_ST_FLY) return;

    /* Hold-to-Rise Physik */
    float acc = s_holding ? -RISE_ACCEL : FALL_GRAVITY;
    s_vy += acc * dt;
    if (s_vy > MAX_VY_DOWN) s_vy = MAX_VY_DOWN;
    if (s_vy < -MAX_VY_UP) s_vy = -MAX_VY_UP;
    s_dy += s_vy * dt;

    if (s_holding && (now - s_last_flap_ms) >= 240u) {
        s_last_flap_ms = now;
        app_audio_play(APP_SFX_WING_FLAP);
    }

    if ((now - s_last_act_ms) >= 2000u) {
        s_last_act_ms = now;
        app_host_notify_activity();
    }

    /* Decke / Boden */
    if (s_dy - DRAGON_HALF_H <= CAVE_TOP_Y || s_dy + DRAGON_HALF_H >= CAVE_BOT_Y) {
        trigger_crash();
        return;
    }

    /* Tempo sanft steigern */
    s_speed = 105.0f + (float)s_pillars_passed * 2.5f;
    if (s_speed > 175.0f) s_speed = 175.0f;

    float max_x = 0.0f;
    for (int i = 0; i < PILLAR_COUNT; i++) {
        if (s_pillars[i].x > max_x) max_x = s_pillars[i].x;
    }

    for (int i = 0; i < PILLAR_COUNT; i++) {
        Pillar *p = &s_pillars[i];
        p->x -= s_speed * dt;

        /* Muenze sammeln */
        if (!p->coin_taken) {
            float dx = (p->x + PILLAR_W * 0.5f) - DRAGON_X;
            float dy = (float)p->coin_y - s_dy;
            if (dx * dx + dy * dy <= 24.0f * 24.0f) {
                p->coin_taken = 1;
                s_coins++;
                s_score += 15u;
                app_audio_play(APP_SFX_COINS);
                render_hud();
            }
        }

        /* Ueberwundene Saeule */
        if (!p->passed && p->x + PILLAR_W < DRAGON_X - DRAGON_HALF_W) {
            p->passed = 1;
            s_pillars_passed++;
            s_score += 10u;
            render_hud();
        }

        /* Kollisionspruefung */
        if (DRAGON_X + DRAGON_HALF_W > p->x && DRAGON_X - DRAGON_HALF_W < p->x + PILLAR_W) {
            int gap_top = p->gap_y - p->gap_h / 2;
            int gap_bot = p->gap_y + p->gap_h / 2;
            if (s_dy - DRAGON_HALF_H < gap_top || s_dy + DRAGON_HALF_H > gap_bot) {
                trigger_crash();
                return;
            }
        }

        if (p->x < -PILLAR_W - 12.0f) {
            float nx = max_x + PILLAR_SPACE;
            if (nx < 476.0f) nx = 476.0f;
            max_x = nx;
            randomize_pillar(p, nx);
        }
        sync_pillar_ui(i);
    }

    sync_dragon_ui();
}

static void on_fly_touch(lv_event_t *e) {
    if (!s_active) return;
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        app_host_notify_activity();
        s_holding = 1;
        if (s_state == DRAG_ST_READY) {
            s_state = DRAG_ST_FLY;
            s_vy = -42.0f;
            s_last_tick_ms = now_ms();
            s_last_flap_ms = s_last_tick_ms;
            app_set_hidden(s_ready_chip, 1);
            app_set_hidden(s_reset_btn, 1);
            app_set_hidden(s_top5_btn, 1);
            app_audio_play(APP_SFX_WING_FLAP);
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_holding = 0;
    }
}

static void on_reset(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != DRAG_ST_READY) return;
    app_audio_play(APP_SFX_CLICK);
    reset_to_ready();
}

static void on_top5(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != DRAG_ST_READY) return;
    app_audio_play(APP_SFX_CLICK);
    char body[192];
    hs_format_lines(&s_hs, body, sizeof(body), " P");
    s_state = DRAG_ST_TOP5;
    set_overlay(1, app_tr("TOP 5 DRACHEN", "TOP 5 DRAGONS"), body,
                app_tr("SCHLIESSEN", "CLOSE"), 0);
}

static void on_ov_btn(lv_event_t *e) {
    (void)e;
    if (!s_active) return;
    app_audio_play(APP_SFX_CLICK);
    reset_to_ready();
}

static void dragon_flight_init(const AppHostCtx *ctx) {
    s_active = 0;
    nvs_load();

    s_layer = app_make_layer(ctx->disc);
    lv_obj_set_style_bg_color(s_layer, lv_color_make(14, 11, 22), 0);
    lv_obj_set_style_bg_opa(s_layer, LV_OPA_COVER, 0);

    /* Glut-Funken im Hintergrund */
    for (int i = 0; i < EMBER_COUNT; i++) {
        lv_obj_t *em = lv_obj_create(s_layer);
        lv_obj_remove_style_all(em);
        lv_obj_set_size(em, 5, 5);
        lv_obj_set_style_radius(em, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(em, lv_color_make(244, 136, 52), 0);
        lv_obj_set_style_bg_opa(em, LV_OPA_60, 0);
        lv_obj_set_clickable(em, false);
        s_ember[i] = em;
    }

    /* Felssaeulen & Muenzen */
    for (int i = 0; i < PILLAR_COUNT; i++) {
        lv_obj_t *tp = lv_obj_create(s_layer);
        lv_obj_remove_style_all(tp);
        lv_obj_set_style_bg_color(tp, lv_color_make(62, 54, 72), 0);
        lv_obj_set_style_bg_opa(tp, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(tp, lv_color_make(122, 108, 134), 0);
        lv_obj_set_style_border_width(tp, 2, 0);
        lv_obj_set_style_radius(tp, 6, 0);
        lv_obj_set_clickable(tp, false);
        s_top_pil[i] = tp;

        lv_obj_t *bp = lv_obj_create(s_layer);
        lv_obj_remove_style_all(bp);
        lv_obj_set_style_bg_color(bp, lv_color_make(62, 54, 72), 0);
        lv_obj_set_style_bg_opa(bp, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(bp, lv_color_make(122, 108, 134), 0);
        lv_obj_set_style_border_width(bp, 2, 0);
        lv_obj_set_style_radius(bp, 6, 0);
        lv_obj_set_clickable(bp, false);
        s_bot_pil[i] = bp;

        lv_obj_t *cn = lv_obj_create(s_layer);
        lv_obj_remove_style_all(cn);
        lv_obj_set_size(cn, 16, 16);
        lv_obj_set_style_radius(cn, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(cn, lv_color_make(250, 204, 58), 0);
        lv_obj_set_style_bg_opa(cn, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(cn, lv_color_make(255, 244, 182), 0);
        lv_obj_set_style_border_width(cn, 2, 0);
        lv_obj_set_clickable(cn, false);
        s_coin[i] = cn;
    }

    /* Hoehlendecke & -boden */
    lv_obj_t *ceil_bar = lv_obj_create(s_layer);
    lv_obj_remove_style_all(ceil_bar);
    lv_obj_set_pos(ceil_bar, 0, 0);
    lv_obj_set_size(ceil_bar, 466, CAVE_TOP_Y);
    lv_obj_set_style_bg_color(ceil_bar, lv_color_make(32, 26, 40), 0);
    lv_obj_set_style_bg_opa(ceil_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ceil_bar, lv_color_make(144, 114, 72), 0);
    lv_obj_set_style_border_width(ceil_bar, 2, 0);
    lv_obj_set_clickable(ceil_bar, false);

    lv_obj_t *floor_bar = lv_obj_create(s_layer);
    lv_obj_remove_style_all(floor_bar);
    lv_obj_set_pos(floor_bar, 0, CAVE_BOT_Y);
    lv_obj_set_size(floor_bar, 466, 466 - CAVE_BOT_Y);
    lv_obj_set_style_bg_color(floor_bar, lv_color_make(32, 26, 40), 0);
    lv_obj_set_style_bg_opa(floor_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(floor_bar, lv_color_make(144, 114, 72), 0);
    lv_obj_set_style_border_width(floor_bar, 2, 0);
    lv_obj_set_clickable(floor_bar, false);

    /* Animierter Drache */
    s_dragon_wrap = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_dragon_wrap);
    lv_obj_set_size(s_dragon_wrap, 52, 36);
    lv_obj_set_clickable(s_dragon_wrap, false);

    s_dragon_flame = lv_obj_create(s_dragon_wrap);
    lv_obj_remove_style_all(s_dragon_flame);
    lv_obj_set_size(s_dragon_flame, 14, 10);
    lv_obj_set_pos(s_dragon_flame, 0, 14);
    lv_obj_set_style_radius(s_dragon_flame, 5, 0);
    lv_obj_set_style_bg_color(s_dragon_flame, lv_color_make(255, 138, 38), 0);
    lv_obj_set_style_bg_opa(s_dragon_flame, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_dragon_flame, lv_color_make(255, 228, 96), 0);
    lv_obj_set_style_border_width(s_dragon_flame, 2, 0);
    app_set_hidden(s_dragon_flame, 1);

    lv_obj_t *body = lv_obj_create(s_dragon_wrap);
    lv_obj_remove_style_all(body);
    lv_obj_set_size(body, 28, 20);
    lv_obj_set_pos(body, 11, 10);
    lv_obj_set_style_radius(body, 10, 0);
    lv_obj_set_style_bg_color(body, lv_color_make(58, 198, 118), 0);
    lv_obj_set_style_bg_opa(body, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(body, lv_color_make(174, 246, 186), 0);
    lv_obj_set_style_border_width(body, 2, 0);

    lv_obj_t *head = lv_obj_create(s_dragon_wrap);
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, 16, 14);
    lv_obj_set_pos(head, 33, 9);
    lv_obj_set_style_radius(head, 7, 0);
    lv_obj_set_style_bg_color(head, lv_color_make(76, 214, 134), 0);
    lv_obj_set_style_bg_opa(head, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(head, lv_color_make(255, 224, 118), 0);
    lv_obj_set_style_border_width(head, 1, 0);

    lv_obj_t *eye = lv_obj_create(head);
    lv_obj_remove_style_all(eye);
    lv_obj_set_size(eye, 5, 5);
    lv_obj_set_pos(eye, 8, 3);
    lv_obj_set_style_radius(eye, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(eye, lv_color_make(255, 228, 72), 0);
    lv_obj_set_style_bg_opa(eye, LV_OPA_COVER, 0);

    s_dragon_wing = lv_obj_create(s_dragon_wrap);
    lv_obj_remove_style_all(s_dragon_wing);
    lv_obj_set_size(s_dragon_wing, 18, 12);
    lv_obj_set_pos(s_dragon_wing, 14, 10);
    lv_obj_set_style_radius(s_dragon_wing, 6, 0);
    lv_obj_set_style_bg_color(s_dragon_wing, lv_color_make(226, 98, 58), 0);
    lv_obj_set_style_bg_opa(s_dragon_wing, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_dragon_wing, lv_color_make(255, 206, 118), 0);
    lv_obj_set_style_border_width(s_dragon_wing, 1, 0);

    /* HUD */
    lv_obj_t *hc = app_make_chip(s_layer, 1);
    lv_obj_set_size(hc, 212, 24);
    lv_obj_set_style_pad_all(hc, 0, 0);
    lv_obj_align(hc, LV_ALIGN_TOP_MID, 0, 48);
    s_hud_lab = lv_label_create(hc);
    lv_obj_set_style_text_font(s_hud_lab, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_hud_lab, lv_color_make(255, 224, 132), 0);
    lv_obj_center(s_hud_lab);

    s_ready_chip = app_make_chip(s_layer, 1);
    lv_obj_align(s_ready_chip, LV_ALIGN_TOP_MID, 0, 290);
    s_ready_lab = lv_label_create(s_ready_chip);
    lv_obj_set_style_text_font(s_ready_lab, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_ready_lab, lv_color_make(255, 232, 162), 0);
    lv_obj_center(s_ready_lab);

    /* Overlay */
    s_ov_box = lv_obj_create(s_layer);
    lv_obj_set_size(s_ov_box, 294, 168);
    lv_obj_align(s_ov_box, LV_ALIGN_TOP_MID, 0, 148);
    lv_obj_set_style_bg_color(s_ov_box, lv_color_make(16, 12, 24), 0);
    lv_obj_set_style_bg_opa(s_ov_box, LV_OPA_90, 0);
    lv_obj_set_style_radius(s_ov_box, 16, 0);
    lv_obj_set_style_border_color(s_ov_box, lv_color_make(224, 186, 102), 0);
    lv_obj_set_style_border_width(s_ov_box, 2, 0);
    lv_obj_set_scrollable(s_ov_box, false);
    lv_obj_set_clickable(s_ov_box, false);
    app_set_hidden(s_ov_box, 1);

    s_ov_title = lv_label_create(s_ov_box);
    lv_obj_set_style_text_font(s_ov_title, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_ov_title, lv_color_make(255, 224, 130), 0);
    lv_obj_align(s_ov_title, LV_ALIGN_TOP_MID, 0, 6);

    s_ov_body = lv_label_create(s_ov_box);
    lv_obj_set_width(s_ov_body, 266);
    lv_label_set_long_mode(s_ov_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_ov_body, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_ov_body, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_ov_body, lv_color_make(240, 232, 214), 0);
    lv_obj_align(s_ov_body, LV_ALIGN_TOP_MID, 0, 42);

    /* Hold-to-Rise Touch-Flaeche */
    s_fly_hit = lv_button_create(ctx->scr);
    lv_obj_remove_style_all(s_fly_hit);
    lv_obj_set_size(s_fly_hit, 466, 344);
    lv_obj_align(s_fly_hit, LV_ALIGN_TOP_MID, 0, 54);
    lv_obj_add_event_cb(s_fly_hit, on_fly_touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_fly_hit, on_fly_touch, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_fly_hit, on_fly_touch, LV_EVENT_PRESS_LOST, NULL);
    app_set_hidden(s_fly_hit, 1);

    s_ov_btn = app_make_btn(ctx->scr, "NOCHMAL", on_ov_btn, NULL);
    lv_obj_set_size(s_ov_btn, 200, 46);
    lv_obj_align(s_ov_btn, LV_ALIGN_TOP_MID, 0, 298);
    lv_obj_set_ext_click_area(s_ov_btn, 12);
    app_set_hidden(s_ov_btn, 1);

    s_reset_btn = app_make_btn(ctx->scr, "Neu", on_reset, NULL);
    lv_obj_set_size(s_reset_btn, 96, 34);
    lv_obj_align(s_reset_btn, LV_ALIGN_TOP_MID, -56, 404);
    lv_obj_set_ext_click_area(s_reset_btn, 10);
    app_set_hidden(s_reset_btn, 1);

    s_top5_btn = app_make_btn(ctx->scr, "Top 5", on_top5, NULL);
    lv_obj_set_size(s_top5_btn, 96, 34);
    lv_obj_align(s_top5_btn, LV_ALIGN_TOP_MID, 56, 404);
    lv_obj_set_ext_click_area(s_top5_btn, 10);
    app_set_hidden(s_top5_btn, 1);
}

static void dragon_flight_enter(void) {
    s_active = 1;
    nvs_load();
    s_last_act_ms = now_ms();
    app_set_hidden(s_layer, 0);
    reset_to_ready();
    if (!s_tm) s_tm = lv_timer_create(on_timer, 20, NULL);
    else lv_timer_resume(s_tm);
    ESP_LOGI(TAG, "Drachenflug aktiv (Best=%lu)", (unsigned long)s_best);
}

static void dragon_flight_leave(void) {
    s_active = 0;
    s_holding = 0;
    hs_picker_close();
    if (s_tm) lv_timer_pause(s_tm);
    app_set_hidden(s_layer, 1);
    set_overlay(0, "", "", "", 0);
    app_set_hidden(s_fly_hit, 1);
    app_set_hidden(s_reset_btn, 1);
    app_set_hidden(s_top5_btn, 1);
}

static void dragon_flight_side_key(int dir) {
    if (!s_active) return;
    if (dir > 0 && (s_state == DRAG_ST_GAMEOVER || s_state == DRAG_ST_TOP5)) {
        reset_to_ready();
    }
}

const AppDesc k_dragon_flight_app = {
    .id = "dragon_flight",
    .title_de = "Drachenflug",
    .title_en = "Dragon Flight",
    .subtitle_de = "Hoehlen-Flug",
    .subtitle_en = "Cavern Flight",
    .accent = 0,
    .init = dragon_flight_init,
    .enter = dragon_flight_enter,
    .leave = dragon_flight_leave,
    .on_side_key = dragon_flight_side_key,
    .tick = NULL,
};
