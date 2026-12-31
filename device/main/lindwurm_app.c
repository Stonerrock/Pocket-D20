#include "lindwurm_app.h"

#include "app_audio.h"
#include "app_lang.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "highscores.h"
#include "imu_qmi8658.h"
#include "nvs.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>

static const char *TAG = "lindwurm";
static const char *NVS_NS = "pocket_wyrm";

#define WYRM_CENTER_DY      10
#define WYRM_ARENA_R        148.0f
#define WYRM_MAX_SEGS       64
#define WYRM_INIT_LEN       5
#define WYRM_TRAIL_LEN      512
#define WYRM_STEP_PX        2.0f
#define WYRM_SEG_STRIDE     6
#define WYRM_MAX_PILLARS    3
#define WYRM_PI_F           3.14159265f
#define WYRM_TURN_RATE      5.2f
#define WYRM_GEM_LIFE_S     8.5f

typedef enum {
    WYRM_ST_PLAY = 0,
    WYRM_ST_OVER = 1,
    WYRM_ST_TOP5 = 2
} WyrmState;

typedef struct {
    int active;
    float x;
    float y;
} Pillar;

static int s_active = 0;
static WyrmState s_state = WYRM_ST_PLAY;
static int s_ctrl_tilt = 0; /* 0 = Touch, 1 = Neigung/Tilt */
static int s_imu_ok = 0;
static ImuTiltZero s_zero;

static uint32_t s_score = 0;
static uint32_t s_best = 0;
static int s_len = WYRM_INIT_LEN;
static int s_coins_eaten = 0;
static HsTable s_hs;
static int s_hs_submitted = 0;

static float s_hx = 0.0f;
static float s_hy = 0.0f;
static float s_ang = 0.0f;
static float s_target_ang = 0.0f;
static int s_has_target = 0;
static float s_speed = 72.0f;
static float s_grace_s = 0.6f;

static float s_trail_x[WYRM_TRAIL_LEN];
static float s_trail_y[WYRM_TRAIL_LEN];
static int s_trail_head = 0;
static float s_trail_accum = 0.0f;

static float s_coin_x = 70.0f;
static float s_coin_y = 0.0f;
static int s_gem_active = 0;
static float s_gem_x = -60.0f;
static float s_gem_y = -40.0f;
static float s_gem_timer = 0.0f;

static Pillar s_pillars[WYRM_MAX_PILLARS];
static uint32_t s_last_tick_ms = 0;
static uint32_t s_last_hud_score = UINT32_MAX;
static int s_last_hud_len = -1;
static uint32_t s_last_act_ms = 0;
static int s_rim_warn = -1;

/* UI */
static lv_obj_t *s_layer;
static lv_obj_t *s_arena;
static lv_obj_t *s_hud_lab;
static lv_obj_t *s_seg_obj[WYRM_MAX_SEGS];
static lv_obj_t *s_eye_l;
static lv_obj_t *s_eye_r;
static lv_obj_t *s_coin_obj;
static lv_obj_t *s_gem_obj;
static lv_obj_t *s_pillar_obj[WYRM_MAX_PILLARS];
static lv_obj_t *s_arena_hit;

static lv_obj_t *s_ctrl_btn;
static lv_obj_t *s_reset_btn;
static lv_obj_t *s_top5_btn;

static lv_obj_t *s_overlay_box;
static lv_obj_t *s_overlay_title;
static lv_obj_t *s_overlay_body;
static lv_obj_t *s_overlay_btn;
static lv_timer_t *s_tm;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static float wrap_angle(float a) {
    while (a > WYRM_PI_F) a -= 2.0f * WYRM_PI_F;
    while (a < -WYRM_PI_F) a += 2.0f * WYRM_PI_F;
    return a;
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

static void calibrate_zero(void) {
    if (s_imu_ok) {
        (void)imu_tilt_zero_capture(&s_zero);
    }
}

static float dist2d(float x1, float y1, float x2, float y2) {
    float dx = x1 - x2;
    float dy = y1 - y2;
    return sqrtf(dx * dx + dy * dy);
}

static void find_safe_spot(float max_r, float min_head_d, float min_other_d, float *ox, float *oy) {
    float best_x = 0.0f, best_y = -60.0f;
    float best_min_d = -1.0f;

    for (int tries = 0; tries < 40; tries++) {
        float ang = (float)(esp_random() % 3600u) * (2.0f * WYRM_PI_F / 3600.0f);
        float u = (float)(esp_random() % 1000u) / 1000.0f;
        float r = sqrtf(u) * max_r;
        float cx = r * cosf(ang);
        float cy = r * sinf(ang);

        float d_head = dist2d(cx, cy, s_hx, s_hy);
        if (d_head < min_head_d) continue;

        int ok = 1;
        float min_d = d_head;
        for (int i = 0; i < WYRM_MAX_PILLARS; i++) {
            if (!s_pillars[i].active) continue;
            float dp = dist2d(cx, cy, s_pillars[i].x, s_pillars[i].y);
            if (dp < min_other_d) { ok = 0; break; }
            if (dp < min_d) min_d = dp;
        }
        if (!ok) continue;

        if (min_d > best_min_d) {
            best_min_d = min_d;
            best_x = cx;
            best_y = cy;
        }
        if (d_head >= min_head_d + 16.0f && dist2d(cx, cy, s_coin_x, s_coin_y) >= 28.0f) {
            *ox = cx;
            *oy = cy;
            return;
        }
    }

    *ox = best_x;
    *oy = best_y;
}

static void place_coin(void) {
    find_safe_spot(WYRM_ARENA_R - 24.0f, 38.0f, 30.0f, &s_coin_x, &s_coin_y);
    lv_obj_align(s_coin_obj, LV_ALIGN_CENTER,
                 (int)lroundf(s_coin_x), (int)lroundf(s_coin_y) + WYRM_CENTER_DY);
    app_set_hidden(s_coin_obj, 0);
}

static void spawn_gem(void) {
    find_safe_spot(WYRM_ARENA_R - 26.0f, 52.0f, 32.0f, &s_gem_x, &s_gem_y);
    s_gem_active = 1;
    s_gem_timer = WYRM_GEM_LIFE_S;
    lv_obj_align(s_gem_obj, LV_ALIGN_CENTER,
                 (int)lroundf(s_gem_x), (int)lroundf(s_gem_y) + WYRM_CENTER_DY);
    app_set_hidden(s_gem_obj, 0);
}

static void maybe_spawn_pillar(int len) {
    int want = 0;
    if (len >= 10) want = 1;
    if (len >= 18) want = 2;
    if (len >= 26) want = 3;

    for (int i = 0; i < want && i < WYRM_MAX_PILLARS; i++) {
        if (s_pillars[i].active) continue;
        float px = 0.0f, py = 0.0f;
        find_safe_spot(WYRM_ARENA_R - 28.0f, 60.0f, 40.0f, &px, &py);
        /* Avoid spawning right on top of coin or gem */
        if (dist2d(px, py, s_coin_x, s_coin_y) < 34.0f) {
            px = -s_coin_x * 0.6f;
            py = -s_coin_y * 0.6f;
            if (dist2d(px, py, s_hx, s_hy) < 50.0f) continue;
        }
        s_pillars[i].x = px;
        s_pillars[i].y = py;
        s_pillars[i].active = 1;
        lv_obj_align(s_pillar_obj[i], LV_ALIGN_CENTER,
                     (int)lroundf(px), (int)lroundf(py) + WYRM_CENTER_DY);
        app_set_hidden(s_pillar_obj[i], 0);
    }
}

static void render_hud(int force) {
    if (force || s_score != s_last_hud_score || s_len != s_last_hud_len) {
        s_last_hud_score = s_score;
        s_last_hud_len = s_len;
        char buf[52];
        snprintf(buf, sizeof(buf),
                 app_tr("Pkt: %lu | L: %d | Best: %lu", "Pts: %lu | L: %d | Best: %lu"),
                 (unsigned long)s_score, s_len, (unsigned long)s_best);
        lv_label_set_text(s_hud_lab, buf);
    }
    app_set_btn_text(s_ctrl_btn, s_ctrl_tilt ? app_tr("Neig.", "Tilt") : "Touch");
    app_style_btn(s_ctrl_btn, s_ctrl_tilt ? 1 : 0);
    app_set_btn_text(s_reset_btn, app_tr("Neu", "Reset"));
    app_set_btn_text(s_top5_btn, "Top 5");
}

static void show_overlay(int show, const char *title, const char *body, const char *btn_txt, int accent) {
    app_set_hidden(s_overlay_box, !show);
    app_set_hidden(s_overlay_btn, !show);
    app_set_hidden(s_arena_hit, show);
    app_set_hidden(s_ctrl_btn, show);
    app_set_hidden(s_reset_btn, show);
    app_set_hidden(s_top5_btn, show);
    if (show) {
        lv_label_set_text(s_overlay_title, title);
        lv_label_set_text(s_overlay_body, body);
        app_set_btn_text(s_overlay_btn, btn_txt);
        app_style_btn(s_overlay_btn, accent);
    }
}

static void update_worm_visuals(void) {
    for (int k = 0; k < WYRM_MAX_SEGS; k++) {
        if (k >= s_len) {
            app_set_hidden(s_seg_obj[k], 1);
            continue;
        }
        int back = k * WYRM_SEG_STRIDE;
        if (back >= WYRM_TRAIL_LEN) back = WYRM_TRAIL_LEN - 1;
        int idx = (s_trail_head - back + WYRM_TRAIL_LEN) % WYRM_TRAIL_LEN;
        int sx = (int)lroundf(s_trail_x[idx]);
        int sy = (int)lroundf(s_trail_y[idx]) + WYRM_CENTER_DY;
        lv_obj_align(s_seg_obj[k], LV_ALIGN_CENTER, sx, sy);
        app_set_hidden(s_seg_obj[k], 0);
    }

    float ca = cosf(s_ang);
    float sa = sinf(s_ang);
    float px = -sa;
    float py = ca;
    int elx = (int)lroundf(s_hx + ca * 4.2f + px * 3.8f);
    int ely = (int)lroundf(s_hy + sa * 4.2f + py * 3.8f) + WYRM_CENTER_DY;
    int erx = (int)lroundf(s_hx + ca * 4.2f - px * 3.8f);
    int ery = (int)lroundf(s_hy + sa * 4.2f - py * 3.8f) + WYRM_CENTER_DY;
    lv_obj_align(s_eye_l, LV_ALIGN_CENTER, elx, ely);
    lv_obj_align(s_eye_r, LV_ALIGN_CENTER, erx, ery);
    app_set_hidden(s_eye_l, 0);
    app_set_hidden(s_eye_r, 0);

    int warn = (dist2d(s_hx, s_hy, 0.0f, 0.0f) >= WYRM_ARENA_R - 24.0f) ? 1 : 0;
    if (warn != s_rim_warn) {
        s_rim_warn = warn;
        lv_obj_set_style_border_color(s_arena,
                                      warn ? lv_color_make(244, 102, 74)
                                           : lv_color_make(166, 138, 76),
                                      0);
        lv_obj_set_style_border_width(s_arena, warn ? 4 : 3, 0);
    }
}

static void start_run(void) {
    s_state = WYRM_ST_PLAY;
    s_score = 0;
    s_len = WYRM_INIT_LEN;
    s_coins_eaten = 0;
    s_hs_submitted = 0;
    s_hx = 0.0f;
    s_hy = 0.0f;
    s_ang = 0.0f;
    s_target_ang = 0.0f;
    s_has_target = 0;
    s_speed = 72.0f;
    s_grace_s = 0.6f;
    s_trail_head = 0;
    s_trail_accum = 0.0f;
    s_rim_warn = -1;

    /* Trail sauber nach links (-X) vorinitialisieren */
    for (int i = 0; i < WYRM_TRAIL_LEN; i++) {
        int idx = (WYRM_TRAIL_LEN - i) % WYRM_TRAIL_LEN;
        s_trail_x[idx] = -(float)i * WYRM_STEP_PX;
        s_trail_y[idx] = 0.0f;
    }

    for (int i = 0; i < WYRM_MAX_PILLARS; i++) {
        s_pillars[i].active = 0;
        app_set_hidden(s_pillar_obj[i], 1);
    }
    s_gem_active = 0;
    app_set_hidden(s_gem_obj, 1);

    if (s_ctrl_tilt) {
        calibrate_zero();
    }

    place_coin();
    update_worm_visuals();
    show_overlay(0, "", "", "", 0);
    render_hud(1);
    s_last_tick_ms = now_ms();
    s_last_act_ms = s_last_tick_ms;
}

static void on_wyrm_hs_done(const char *name4, void *ud) {
    (void)ud;
    if (!s_active) return;
    hs_insert(&s_hs, name4, s_score, (uint16_t)s_len);
    hs_save(NVS_NS, &s_hs);
    char body[192];
    hs_format_lines(&s_hs, body, sizeof(body), " P");
    s_state = WYRM_ST_OVER;
    show_overlay(1, app_tr("TOP 5 LINDWURM", "TOP 5 OUROBOROS"), body,
                 app_tr("NOCHMAL", "AGAIN"), 1);
}

static void game_over(void) {
    if (s_score > s_best) {
        s_best = s_score;
        nvs_save();
    }
    app_audio_play(APP_SFX_TRAP);
    app_audio_play(APP_SFX_GAME_OVER);
    render_hud(1);

    if (s_score > 0u && !s_hs_submitted && hs_qualifies(&s_hs, s_score)) {
        s_hs_submitted = 1;
        char sub[52];
        snprintf(sub, sizeof(sub), app_tr("%lu P | Laenge %d", "%lu pts | Len %d"),
                 (unsigned long)s_score, s_len);
        app_set_hidden(s_overlay_box, 1);
        app_set_hidden(s_overlay_btn, 1);
        app_set_hidden(s_arena_hit, 1);
        app_set_hidden(s_ctrl_btn, 1);
        app_set_hidden(s_reset_btn, 1);
        app_set_hidden(s_top5_btn, 1);
        hs_picker_open(app_tr("NEUE TOP 5!", "NEW TOP 5!"), sub, on_wyrm_hs_done, NULL);
    } else {
        s_state = WYRM_ST_OVER;
        char body[136];
        snprintf(body, sizeof(body),
                 app_tr("Punkte: %lu\nLaenge: %d\nBestwert: %lu",
                        "Score: %lu\nLength: %d\nBest: %lu"),
                 (unsigned long)s_score, s_len, (unsigned long)s_best);
        show_overlay(1, app_tr("BESIEGT!", "DEFEATED!"), body,
                     app_tr("NOCHMAL", "AGAIN"), 2);
    }
}

static void on_arena_touch(lv_event_t *e) {
    if (!s_active || s_state != WYRM_ST_PLAY || app_host_is_paused()) return;
    lv_event_code_t code = lv_event_get_code(e);
    app_host_notify_activity();

    if (s_ctrl_tilt) {
        if (code == LV_EVENT_PRESSED) {
            calibrate_zero();
            app_audio_play(APP_SFX_CLICK);
        }
        return;
    }

    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);
    float rx = (float)pt.x - 233.0f;
    float ry = (float)pt.y - (233.0f + (float)WYRM_CENTER_DY);
    float dx = rx - s_hx;
    float dy = ry - s_hy;
    if (dx * dx + dy * dy > 14.0f * 14.0f) {
        s_target_ang = atan2f(dy, dx);
        s_has_target = 1;
    }
}

static void on_ctrl_btn(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != WYRM_ST_PLAY) return;
    app_audio_play(APP_SFX_CLICK);
    s_ctrl_tilt = !s_ctrl_tilt;
    s_has_target = 0;
    if (s_ctrl_tilt) {
        if (!s_imu_ok) s_imu_ok = imu_qmi8658_init() ? 1 : 0;
        calibrate_zero();
    }
    render_hud(0);
}

static void on_reset_btn(lv_event_t *e) {
    (void)e;
    if (!s_active) return;
    app_audio_play(APP_SFX_CLICK);
    start_run();
}

static void on_top5_btn(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != WYRM_ST_PLAY) return;
    app_audio_play(APP_SFX_CLICK);
    char body[192];
    hs_format_lines(&s_hs, body, sizeof(body), " P");
    s_state = WYRM_ST_TOP5;
    show_overlay(1, app_tr("TOP 5 LINDWURM", "TOP 5 OUROBOROS"), body,
                 app_tr("SCHLIESSEN", "CLOSE"), 0);
}

static void on_overlay_btn(lv_event_t *e) {
    (void)e;
    if (!s_active) return;
    app_audio_play(APP_SFX_CLICK);
    if (s_state == WYRM_ST_TOP5) {
        s_state = WYRM_ST_PLAY;
        show_overlay(0, "", "", "", 0);
        render_hud(0);
        s_last_tick_ms = now_ms();
    } else {
        start_run();
    }
}

static void on_timer(lv_timer_t *tm) {
    (void)tm;
    if (!s_active || app_host_is_paused()) {
        s_last_tick_ms = now_ms();
        return;
    }
    if (s_state != WYRM_ST_PLAY) {
        s_last_tick_ms = now_ms();
        return;
    }

    uint32_t now = now_ms();
    float dt = (float)(now - s_last_tick_ms) / 1000.0f;
    s_last_tick_ms = now;
    if (dt < 0.005f) dt = 0.005f;
    if (dt > 0.06f) dt = 0.06f;

    if (s_grace_s > 0.0f) {
        s_grace_s -= dt;
        if (s_grace_s < 0.0f) s_grace_s = 0.0f;
    }

    /* Richtung aktualisieren (Neigung oder Touch) */
    if (s_ctrl_tilt && s_imu_ok) {
        float tx = 0.0f, ty = 0.0f;
        if (imu_tilt_read(&s_zero, &tx, &ty)) {
            float mag = sqrtf(tx * tx + ty * ty);
            if (mag > 0.14f) {
                s_target_ang = atan2f(ty, tx);
                s_has_target = 1;
            }
        }
    }

    if (s_has_target) {
        float diff = wrap_angle(s_target_ang - s_ang);
        float max_turn = WYRM_TURN_RATE * dt;
        if (diff > max_turn) s_ang += max_turn;
        else if (diff < -max_turn) s_ang -= max_turn;
        else s_ang = s_target_ang;
        s_ang = wrap_angle(s_ang);
    }

    /* Kopf bewegen & hochaufloesende Spur aufzeichnen */
    float move = s_speed * dt;
    float old_x = s_hx;
    float old_y = s_hy;
    s_hx += cosf(s_ang) * move;
    s_hy += sinf(s_ang) * move;

    s_trail_accum += move;
    while (s_trail_accum >= WYRM_STEP_PX) {
        s_trail_accum -= WYRM_STEP_PX;
        float t = (move > 0.001f) ? (1.0f - (s_trail_accum / move)) : 1.0f;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        s_trail_head = (s_trail_head + 1) % WYRM_TRAIL_LEN;
        s_trail_x[s_trail_head] = old_x + (s_hx - old_x) * t;
        s_trail_y[s_trail_head] = old_y + (s_hy - old_y) * t;
    }

    /* Wand-Kollision */
    if (dist2d(s_hx, s_hy, 0.0f, 0.0f) >= WYRM_ARENA_R - 9.0f) {
        update_worm_visuals();
        game_over();
        return;
    }

    /* Saeulen-Kollision */
    for (int i = 0; i < WYRM_MAX_PILLARS; i++) {
        if (s_pillars[i].active && dist2d(s_hx, s_hy, s_pillars[i].x, s_pillars[i].y) < 18.0f) {
            update_worm_visuals();
            game_over();
            return;
        }
    }

    /* Eigenkollision */
    if (s_grace_s <= 0.0f) {
        for (int k = 5; k < s_len; k++) {
            int back = k * WYRM_SEG_STRIDE;
            if (back >= WYRM_TRAIL_LEN) break;
            int idx = (s_trail_head - back + WYRM_TRAIL_LEN) % WYRM_TRAIL_LEN;
            if (dist2d(s_hx, s_hy, s_trail_x[idx], s_trail_y[idx]) < 11.5f) {
                update_worm_visuals();
                game_over();
                return;
            }
        }
    }

    /* Muenze einsammeln */
    if (dist2d(s_hx, s_hy, s_coin_x, s_coin_y) < 17.5f) {
        s_score += 10u;
        s_coins_eaten++;
        if (s_len < WYRM_MAX_SEGS) s_len++;
        s_speed += 1.8f;
        if (s_speed > 142.0f) s_speed = 142.0f;
        if (s_score > s_best) s_best = s_score;
        app_audio_play(APP_SFX_WYRM_EAT);
        maybe_spawn_pillar(s_len);
        place_coin();
        if (!s_gem_active && (s_coins_eaten % 4) == 0) {
            spawn_gem();
        }
        render_hud(0);
    }

    /* Bonus-Rubin einsammeln / ablaufen */
    if (s_gem_active) {
        s_gem_timer -= dt;
        if (dist2d(s_hx, s_hy, s_gem_x, s_gem_y) < 19.0f) {
            s_score += 35u;
            s_len += 2;
            if (s_len > WYRM_MAX_SEGS) s_len = WYRM_MAX_SEGS;
            s_speed += 1.8f;
            if (s_speed > 142.0f) s_speed = 142.0f;
            if (s_score > s_best) s_best = s_score;
            s_gem_active = 0;
            app_set_hidden(s_gem_obj, 1);
            app_audio_play(APP_SFX_LEVEL_UP);
            maybe_spawn_pillar(s_len);
            render_hud(0);
        } else if (s_gem_timer <= 0.0f) {
            s_gem_active = 0;
            app_set_hidden(s_gem_obj, 1);
        } else if (s_gem_timer < 2.0f) {
            int blink_hide = (((int)(s_gem_timer * 8.0f)) & 1);
            app_set_hidden(s_gem_obj, blink_hide);
        }
    }

    update_worm_visuals();

    if ((now - s_last_act_ms) > 2000u) {
        s_last_act_ms = now;
        app_host_notify_activity();
    }
}

static void lindwurm_init(const AppHostCtx *ctx) {
    s_active = 0;
    nvs_load();

    s_layer = app_make_layer(ctx->disc);
    lv_obj_set_style_bg_color(s_layer, lv_color_make(10, 12, 12), 0);
    lv_obj_set_style_bg_opa(s_layer, LV_OPA_COVER, 0);

    int arena_d = (int)(WYRM_ARENA_R * 2.0f);
    s_arena = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_arena);
    lv_obj_set_size(s_arena, arena_d, arena_d);
    lv_obj_set_style_radius(s_arena, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_arena, lv_color_make(14, 18, 16), 0);
    lv_obj_set_style_bg_opa(s_arena, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_arena, lv_color_make(166, 138, 76), 0);
    lv_obj_set_style_border_width(s_arena, 3, 0);
    lv_obj_align(s_arena, LV_ALIGN_CENTER, 0, WYRM_CENTER_DY);
    lv_obj_set_clickable(s_arena, false);

    lv_obj_t *inner_ring = lv_obj_create(s_layer);
    lv_obj_remove_style_all(inner_ring);
    lv_obj_set_size(inner_ring, 152, 152);
    lv_obj_set_style_radius(inner_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(inner_ring, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(inner_ring, lv_color_make(36, 52, 42), 0);
    lv_obj_set_style_border_width(inner_ring, 2, 0);
    lv_obj_align(inner_ring, LV_ALIGN_CENTER, 0, WYRM_CENTER_DY);
    lv_obj_set_clickable(inner_ring, false);

    /* HUD-Chip oben */
    lv_obj_t *hc = app_make_chip(s_layer, 1);
    lv_obj_set_size(hc, 264, 24);
    lv_obj_set_style_pad_all(hc, 0, 0);
    lv_obj_align(hc, LV_ALIGN_TOP_MID, 0, 50);
    s_hud_lab = lv_label_create(hc);
    lv_obj_set_style_text_font(s_hud_lab, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_hud_lab, lv_color_make(255, 224, 132), 0);
    lv_obj_center(s_hud_lab);

    /* Stein-Saeulen */
    for (int i = 0; i < WYRM_MAX_PILLARS; i++) {
        lv_obj_t *p = lv_obj_create(s_layer);
        lv_obj_remove_style_all(p);
        lv_obj_set_size(p, 22, 22);
        lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(p, lv_color_make(68, 56, 48), 0);
        lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(p, lv_color_make(174, 138, 86), 0);
        lv_obj_set_style_border_width(p, 2, 0);
        lv_obj_set_clickable(p, false);
        app_set_hidden(p, 1);
        s_pillar_obj[i] = p;
    }

    /* Goldmuenze & Bonus-Rubin */
    s_coin_obj = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_coin_obj);
    lv_obj_set_size(s_coin_obj, 16, 16);
    lv_obj_set_style_radius(s_coin_obj, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_coin_obj, lv_color_make(248, 200, 62), 0);
    lv_obj_set_style_bg_opa(s_coin_obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_coin_obj, lv_color_make(255, 246, 192), 0);
    lv_obj_set_style_border_width(s_coin_obj, 2, 0);
    lv_obj_set_clickable(s_coin_obj, false);

    s_gem_obj = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_gem_obj);
    lv_obj_set_size(s_gem_obj, 18, 18);
    lv_obj_set_style_radius(s_gem_obj, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_gem_obj, lv_color_make(238, 54, 92), 0);
    lv_obj_set_style_bg_opa(s_gem_obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_gem_obj, lv_color_make(255, 196, 214), 0);
    lv_obj_set_style_border_width(s_gem_obj, 2, 0);
    lv_obj_set_clickable(s_gem_obj, false);
    app_set_hidden(s_gem_obj, 1);

    /* Lindwurm-Segmente (rueckwaerts anlegen, damit Kopf oben liegt) */
    for (int k = WYRM_MAX_SEGS - 1; k >= 0; k--) {
        lv_obj_t *s = lv_obj_create(s_layer);
        lv_obj_remove_style_all(s);
        int sz;
        lv_color_t bg, bd;
        if (k == 0) {
            sz = 18;
            bg = lv_color_make(74, 212, 128);
            bd = lv_color_make(255, 224, 122);
        } else {
            sz = 15 - (k * 5) / WYRM_MAX_SEGS;
            if (sz < 10) sz = 10;
            int g = 184 - (k * 90) / WYRM_MAX_SEGS;
            int r = 28 + (k * 8) / WYRM_MAX_SEGS;
            int b = 78 + (k * 36) / WYRM_MAX_SEGS;
            bg = lv_color_make(r, g, b);
            bd = (k % 2 == 0) ? lv_color_make(122, 196, 128) : lv_color_make(22, 68, 46);
        }
        lv_obj_set_size(s, sz, sz);
        lv_obj_set_style_radius(s, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(s, bg, 0);
        lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(s, bd, 0);
        lv_obj_set_style_border_width(s, (k == 0) ? 2 : 1, 0);
        lv_obj_set_clickable(s, false);
        app_set_hidden(s, 1);
        s_seg_obj[k] = s;
    }

    /* Augen auf dem Kopf */
    s_eye_l = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_eye_l);
    lv_obj_set_size(s_eye_l, 4, 4);
    lv_obj_set_style_radius(s_eye_l, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_eye_l, lv_color_make(255, 232, 92), 0);
    lv_obj_set_style_bg_opa(s_eye_l, LV_OPA_COVER, 0);
    lv_obj_set_clickable(s_eye_l, false);

    s_eye_r = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_eye_r);
    lv_obj_set_size(s_eye_r, 4, 4);
    lv_obj_set_style_radius(s_eye_r, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_eye_r, lv_color_make(255, 232, 92), 0);
    lv_obj_set_style_bg_opa(s_eye_r, LV_OPA_COVER, 0);
    lv_obj_set_clickable(s_eye_r, false);

    /* Unsichtbarer Touch-Bereich ueber der runden Arena */
    s_arena_hit = lv_obj_create(ctx->scr);
    lv_obj_remove_style_all(s_arena_hit);
    lv_obj_set_size(s_arena_hit, 300, 300);
    lv_obj_set_style_radius(s_arena_hit, LV_RADIUS_CIRCLE, 0);
    lv_obj_align(s_arena_hit, LV_ALIGN_CENTER, 0, WYRM_CENTER_DY);
    lv_obj_set_clickable(s_arena_hit, true);
    lv_obj_set_scrollable(s_arena_hit, false);
    lv_obj_add_event_cb(s_arena_hit, on_arena_touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_arena_hit, on_arena_touch, LV_EVENT_PRESSING, NULL);
    app_set_hidden(s_arena_hit, 1);

    /* Untere Buttons */
    s_ctrl_btn = app_make_btn(ctx->scr, "Touch", on_ctrl_btn, NULL);
    lv_obj_set_size(s_ctrl_btn, 76, 32);
    lv_obj_align(s_ctrl_btn, LV_ALIGN_TOP_MID, -86, 404);
    lv_obj_set_ext_click_area(s_ctrl_btn, 6);
    app_set_hidden(s_ctrl_btn, 1);

    s_reset_btn = app_make_btn(ctx->scr, "Neu", on_reset_btn, NULL);
    lv_obj_set_size(s_reset_btn, 76, 32);
    lv_obj_align(s_reset_btn, LV_ALIGN_TOP_MID, 0, 404);
    lv_obj_set_ext_click_area(s_reset_btn, 6);
    app_set_hidden(s_reset_btn, 1);

    s_top5_btn = app_make_btn(ctx->scr, "Top 5", on_top5_btn, NULL);
    lv_obj_set_size(s_top5_btn, 76, 32);
    lv_obj_align(s_top5_btn, LV_ALIGN_TOP_MID, 86, 404);
    lv_obj_set_ext_click_area(s_top5_btn, 6);
    app_set_hidden(s_top5_btn, 1);

    /* Overlay (Game Over / Top 5) */
    s_overlay_box = lv_obj_create(s_layer);
    lv_obj_set_size(s_overlay_box, 294, 168);
    lv_obj_align(s_overlay_box, LV_ALIGN_TOP_MID, 0, 152);
    lv_obj_set_style_bg_color(s_overlay_box, lv_color_make(12, 16, 14), 0);
    lv_obj_set_style_bg_opa(s_overlay_box, LV_OPA_90, 0);
    lv_obj_set_style_radius(s_overlay_box, 16, 0);
    lv_obj_set_style_border_color(s_overlay_box, lv_color_make(188, 162, 88), 0);
    lv_obj_set_style_border_width(s_overlay_box, 2, 0);
    lv_obj_set_scrollable(s_overlay_box, false);
    lv_obj_set_clickable(s_overlay_box, false);
    app_set_hidden(s_overlay_box, 1);

    s_overlay_title = lv_label_create(s_overlay_box);
    lv_obj_set_style_text_color(s_overlay_title, lv_color_make(255, 224, 130), 0);
    lv_obj_set_style_text_font(s_overlay_title, &lv_font_montserrat_20, 0);
    lv_obj_align(s_overlay_title, LV_ALIGN_TOP_MID, 0, 6);

    s_overlay_body = lv_label_create(s_overlay_box);
    lv_obj_set_width(s_overlay_body, 266);
    lv_label_set_long_mode(s_overlay_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_overlay_body, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(s_overlay_body, lv_color_make(240, 232, 212), 0);
    lv_obj_set_style_text_font(s_overlay_body, &lv_font_montserrat_14, 0);
    lv_obj_align(s_overlay_body, LV_ALIGN_TOP_MID, 0, 42);

    s_overlay_btn = app_make_btn(ctx->scr, "NOCHMAL", on_overlay_btn, NULL);
    lv_obj_set_size(s_overlay_btn, 196, 44);
    lv_obj_align(s_overlay_btn, LV_ALIGN_TOP_MID, 0, 300);
    lv_obj_set_ext_click_area(s_overlay_btn, 12);
    app_set_hidden(s_overlay_btn, 1);
}

static void lindwurm_enter(void) {
    s_active = 1;
    nvs_load();
    s_imu_ok = imu_qmi8658_init() ? 1 : 0;
    app_set_hidden(s_layer, 0);
    start_run();
    if (!s_tm) s_tm = lv_timer_create(on_timer, 30, NULL);
    else lv_timer_resume(s_tm);
    ESP_LOGI(TAG, "Lindwurm aktiv (Best=%lu)", (unsigned long)s_best);
}

static void lindwurm_leave(void) {
    s_active = 0;
    hs_picker_close();
    if (s_tm) lv_timer_pause(s_tm);
    app_set_hidden(s_layer, 1);
    app_set_hidden(s_arena_hit, 1);
    app_set_hidden(s_ctrl_btn, 1);
    app_set_hidden(s_reset_btn, 1);
    app_set_hidden(s_top5_btn, 1);
    app_set_hidden(s_overlay_btn, 1);
}

static void lindwurm_side_key(int dir) {
    if (!s_active) return;
    if (dir < 0 && s_state == WYRM_ST_PLAY && s_ctrl_tilt) {
        calibrate_zero();
        app_audio_play(APP_SFX_CLICK);
    } else if (dir > 0) {
        if (s_state != WYRM_ST_PLAY) {
            on_overlay_btn(NULL);
        } else if (s_ctrl_tilt) {
            calibrate_zero();
            app_audio_play(APP_SFX_CLICK);
        }
    }
}

const AppDesc k_lindwurm_app = {
    .id = "lindwurm",
    .title_de = "Lindwurm",
    .title_en = "Ouroboros",
    .subtitle_de = "Runde RPG-Schlange",
    .subtitle_en = "Round RPG Snake",
    .accent = 0,
    .init = lindwurm_init,
    .enter = lindwurm_enter,
    .leave = lindwurm_leave,
    .on_side_key = lindwurm_side_key,
    .tick = NULL,
};
