#include "rune_orbs_app.h"

#include "app_audio.h"
#include "app_lang.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "highscores.h"
#include "imu_qmi8658.h"
#include "nvs.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>

static const char *TAG = "rune_orbs";
static const char *NVS_NS = "pocket_orbs";

#define MAX_ORBS       7
#define MAX_POSTS      3
#define ORBS_MAX_LEVEL 15
#define BOWL_CENTER_DY 10
#define BOWL_R         152.0f
#define ORB_R          10.0f
#define HOLE_R         14.0f
#define POST_R         11.0f
#define SUB_STEPS      4
#define VEL_DAMPING    1.9f
#define DEG_TO_RAD     0.01745329252f

typedef enum {
    ORBS_ST_PLAY = 0,
    ORBS_ST_CLEAR,
    ORBS_ST_VICTORY,
    ORBS_ST_GAMEOVER,
    ORBS_ST_TOP5
} OrbsState;

typedef struct {
    uint8_t n_orbs;
    uint8_t time_s;
    uint16_t accel;
    uint16_t max_spd;
    uint8_t n_posts;
    uint8_t rim_mode; /* 0=normal, 1=-3s Zeitstrafe, 2=sofort KO */
} OrbLevelCfg;

static const OrbLevelCfg k_orb_levels[ORBS_MAX_LEVEL] = {
    {1, 18, 1350, 320, 0, 0}, /* L1 */
    {2, 24, 1400, 330, 0, 0}, /* L2 */
    {3, 30, 1450, 340, 0, 0}, /* L3 */
    {4, 36, 1520, 355, 0, 0}, /* L4 */
    {5, 44, 1580, 368, 0, 0}, /* L5 */
    {6, 52, 1640, 380, 0, 0}, /* L6 */
    {7, 60, 1700, 390, 0, 0}, /* L7 */
    {5, 46, 1750, 400, 1, 1}, /* L8: Gluehender Rand (-3s) */
    {6, 52, 1800, 408, 1, 1}, /* L9 */
    {6, 54, 1850, 416, 2, 1}, /* L10 */
    {7, 58, 1900, 425, 2, 1}, /* L11 */
    {6, 48, 1950, 432, 2, 2}, /* L12: Lava-Rand (KO!) */
    {6, 48, 2000, 442, 3, 2}, /* L13 */
    {7, 54, 2050, 452, 3, 2}, /* L14 */
    {7, 50, 2100, 460, 3, 2}, /* L15 */
};

typedef struct {
    float x, y;
} Vec2;

static int s_active = 0;
static int s_imu_ok = 0;
static OrbsState s_state = ORBS_ST_PLAY;
static int s_lvl = 1;
static int s_n_orbs = 1;
static int s_n_posts = 0;
static int s_rim_mode = 0;
static float s_accel_gain = 1350.0f;
static float s_max_spd = 320.0f;
static float s_rim_grace_s = 0.0f;
static float s_rim_flash_s = 0.0f;
static uint32_t s_last_rim_ms = 0;
static int s_rim_ko = 0;
static uint32_t s_score = 0;
static uint32_t s_best = 0;
static uint32_t s_best_lvl = 0;
static uint32_t s_rem_ms = 18000u;
static uint32_t s_last_hud_sec = UINT32_MAX;
static uint32_t s_last_tick_ms = 0;
static uint32_t s_last_bump_ms = 0;
static uint32_t s_last_act_ms = 0;
static float s_hold_win_s = 0.0f;
static HsTable s_hs;
static int s_hs_submitted = 0;

static ImuTiltZero s_zero;
static float s_fx = 0.0f, s_fy = 0.0f, s_fz = 1.0f;

static Vec2 s_holes[MAX_ORBS];
static int8_t s_hole_owner[MAX_ORBS];
static Vec2 s_posts[MAX_POSTS];

static float s_ox[MAX_ORBS], s_oy[MAX_ORBS];
static float s_vx[MAX_ORBS], s_vy[MAX_ORBS];
static int8_t s_in_hole[MAX_ORBS];
static int s_last_px[MAX_ORBS], s_last_py[MAX_ORBS];

/* UI */
static lv_obj_t *s_layer;
static lv_obj_t *s_bowl;
static lv_obj_t *s_rim_chip;
static lv_obj_t *s_rim_lab;
static lv_obj_t *s_hud_lvl;
static lv_obj_t *s_hud_cnt;
static lv_obj_t *s_hud_score;
static lv_obj_t *s_hud_time;
static lv_obj_t *s_hole_obj[MAX_ORBS];
static lv_obj_t *s_post_obj[MAX_POSTS];
static lv_obj_t *s_orb_wrap[MAX_ORBS];
static lv_obj_t *s_orb_body[MAX_ORBS];
static lv_obj_t *s_orb_glow[MAX_ORBS];

static lv_obj_t *s_ov_box;
static lv_obj_t *s_ov_title;
static lv_obj_t *s_ov_body;
static lv_obj_t *s_ov_btn;

static lv_obj_t *s_zero_btn;
static lv_obj_t *s_reset_btn;
static lv_obj_t *s_top5_btn;
static lv_timer_t *s_tm;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static void format_sec(uint32_t sec, char *buf, size_t len) {
    snprintf(buf, len, "%lu:%02lu", (unsigned long)(sec / 60u), (unsigned long)(sec % 60u));
}

static void nvs_load(void) {
    s_best = 0;
    s_best_lvl = 0;
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        uint32_t v = 0;
        if (nvs_get_u32(h, "best", &v) == ESP_OK) s_best = v;
        if (nvs_get_u32(h, "best_lvl", &v) == ESP_OK) s_best_lvl = v;
        nvs_close(h);
    }
    hs_load(NVS_NS, &s_hs);
}

static void nvs_save(void) {
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        (void)nvs_set_u32(h, "best", s_best);
        (void)nvs_set_u32(h, "best_lvl", s_best_lvl);
        (void)nvs_commit(h);
        nvs_close(h);
    }
}

static int seated_count(void) {
    int c = 0;
    for (int i = 0; i < s_n_orbs; i++) {
        if (s_in_hole[i] >= 0) c++;
    }
    return c;
}

static void render_hud(void) {
    char buf[24];
    snprintf(buf, sizeof(buf), "L%d/%d", s_lvl, ORBS_MAX_LEVEL);
    lv_label_set_text(s_hud_lvl, buf);

    snprintf(buf, sizeof(buf), "%d/%d", seated_count(), s_n_orbs);
    lv_label_set_text(s_hud_cnt, buf);

    snprintf(buf, sizeof(buf), "%luP", (unsigned long)s_score);
    lv_label_set_text(s_hud_score, buf);

    uint32_t sec = (s_rem_ms + 999u) / 1000u;
    format_sec(sec, buf, sizeof(buf));
    lv_label_set_text(s_hud_time, buf);
    lv_obj_set_style_text_color(s_hud_time,
                                (sec <= 10u) ? lv_color_make(255, 92, 84)
                                             : lv_color_make(216, 208, 192),
                                0);
    s_last_hud_sec = sec;

    if (s_rim_mode == 1) {
        lv_label_set_text(s_rim_lab, app_tr("RAND: -3s!", "RIM: -3s!"));
        app_set_hidden(s_rim_chip, 0);
    } else if (s_rim_mode == 2) {
        lv_label_set_text(s_rim_lab, app_tr("RAND = KO!", "RIM = KO!"));
        app_set_hidden(s_rim_chip, 0);
    } else {
        app_set_hidden(s_rim_chip, 1);
    }

    app_set_btn_text(s_zero_btn, app_tr("Null", "Zero"));
    app_set_btn_text(s_reset_btn, app_tr("Neu", "Reset"));
    app_set_btn_text(s_top5_btn, "Top 5");
}

static void set_overlay(int show, const char *title, const char *body, const char *btn_txt, int accent) {
    app_set_hidden(s_ov_box, !show);
    app_set_hidden(s_ov_btn, !show);
    app_set_hidden(s_zero_btn, show);
    app_set_hidden(s_reset_btn, show);
    app_set_hidden(s_top5_btn, show);
    if (show) {
        lv_label_set_text(s_ov_title, title);
        lv_label_set_text(s_ov_body, body);
        app_set_btn_text(s_ov_btn, btn_txt);
        app_style_btn(s_ov_btn, accent);
    }
}

static void place_entity(lv_obj_t *o, float x, float y) {
    lv_obj_align(o, LV_ALIGN_CENTER, (int)lroundf(x), (int)lroundf(y) + BOWL_CENTER_DY);
}

static void setup_level_layout(int lvl) {
    const OrbLevelCfg *cfg = &k_orb_levels[(lvl >= 1 && lvl <= ORBS_MAX_LEVEL) ? (lvl - 1) : 0];
    s_n_orbs = cfg->n_orbs;
    s_n_posts = cfg->n_posts;
    s_rim_mode = cfg->rim_mode;
    s_accel_gain = (float)cfg->accel;
    s_max_spd = (float)cfg->max_spd;
    s_rim_grace_s = 0.70f;
    s_rim_flash_s = 0.0f;
    s_rim_ko = 0;

    if (s_bowl) {
        if (s_rim_mode == 2) {
            lv_obj_set_style_border_color(s_bowl, lv_color_make(255, 72, 48), 0);
            lv_obj_set_style_border_width(s_bowl, 7, 0);
        } else if (s_rim_mode == 1) {
            lv_obj_set_style_border_color(s_bowl, lv_color_make(236, 98, 54), 0);
            lv_obj_set_style_border_width(s_bowl, 7, 0);
        } else {
            lv_obj_set_style_border_color(s_bowl, lv_color_make(174, 138, 78), 0);
            lv_obj_set_style_border_width(s_bowl, 6, 0);
        }
    }

    s_posts[0] = (Vec2){-42.0f, -42.0f};
    s_posts[1] = (Vec2){ 42.0f,  42.0f};
    s_posts[2] = (Vec2){ 42.0f, -42.0f};

    /* Symmetrische, gut getrennte Loch-Layouts */
    if (s_n_orbs == 1) {
        s_holes[0] = (Vec2){0.0f, 0.0f};
    } else if (s_n_orbs == 2) {
        s_holes[0] = (Vec2){-52.0f, 0.0f};
        s_holes[1] = (Vec2){ 52.0f, 0.0f};
    } else if (s_n_orbs == 3) {
        for (int i = 0; i < 3; i++) {
            float a = (-90.0f + i * 120.0f) * DEG_TO_RAD;
            s_holes[i] = (Vec2){64.0f * cosf(a), 64.0f * sinf(a)};
        }
    } else if (s_n_orbs == 4) {
        for (int i = 0; i < 4; i++) {
            float a = (45.0f + i * 90.0f) * DEG_TO_RAD;
            s_holes[i] = (Vec2){72.0f * cosf(a), 72.0f * sinf(a)};
        }
    } else if (s_n_orbs == 5) {
        s_holes[0] = (Vec2){0.0f, 0.0f};
        for (int i = 1; i < 5; i++) {
            float a = ((i - 1) * 90.0f) * DEG_TO_RAD;
            s_holes[i] = (Vec2){86.0f * cosf(a), 86.0f * sinf(a)};
        }
    } else if (s_n_orbs == 6) {
        for (int i = 0; i < 6; i++) {
            float a = (-90.0f + i * 60.0f) * DEG_TO_RAD;
            s_holes[i] = (Vec2){88.0f * cosf(a), 88.0f * sinf(a)};
        }
    } else {
        s_holes[0] = (Vec2){0.0f, 0.0f};
        for (int i = 1; i < 7; i++) {
            float a = (-90.0f + (i - 1) * 60.0f) * DEG_TO_RAD;
            s_holes[i] = (Vec2){92.0f * cosf(a), 92.0f * sinf(a)};
        }
    }

    for (int i = 0; i < MAX_ORBS; i++) {
        s_hole_owner[i] = -1;
        s_in_hole[i] = -1;
        s_vx[i] = 0.0f;
        s_vy[i] = 0.0f;
        s_last_px[i] = -9999;
        s_last_py[i] = -9999;
        app_set_hidden(s_hole_obj[i], i >= s_n_orbs);
        app_set_hidden(s_orb_wrap[i], i >= s_n_orbs);
        if (i < s_n_orbs) {
            place_entity(s_hole_obj[i], s_holes[i].x, s_holes[i].y);
            lv_obj_set_style_border_color(s_hole_obj[i], lv_color_make(166, 134, 78), 0);
            /* Startpunkt sicher im Inneren der Schale (Abstand zum Rand) */
            float sa = (float)i * (360.0f / (float)s_n_orbs) + 28.0f;
            float sr = (s_n_orbs == 1) ? 96.0f : 114.0f;
            if (s_rim_mode >= 1 && sr > 110.0f) sr = 110.0f;
            s_ox[i] = sr * cosf(sa * DEG_TO_RAD);
            s_oy[i] = sr * sinf(sa * DEG_TO_RAD);
            place_entity(s_orb_wrap[i], s_ox[i], s_oy[i]);
            lv_obj_set_style_bg_color(s_orb_body[i], lv_color_make(146, 232, 255), 0);
            lv_obj_set_style_bg_color(s_orb_glow[i], lv_color_make(68, 192, 255), 0);
        }
    }

    for (int i = 0; i < MAX_POSTS; i++) {
        app_set_hidden(s_post_obj[i], i >= s_n_posts);
        if (i < s_n_posts) {
            place_entity(s_post_obj[i], s_posts[i].x, s_posts[i].y);
        }
    }
}

static void start_level(int lvl) {
    if (lvl < 1) lvl = 1;
    if (lvl > ORBS_MAX_LEVEL) lvl = ORBS_MAX_LEVEL;
    s_lvl = lvl;
    s_rem_ms = (uint32_t)k_orb_levels[lvl - 1].time_s * 1000u;
    s_hold_win_s = 0.0f;
    s_last_tick_ms = now_ms();
    s_state = ORBS_ST_PLAY;
    setup_level_layout(lvl);
    set_overlay(0, "", "", "", 0);
    render_hud();
}

static void start_run(void) {
    s_score = 0;
    s_hs_submitted = 0;
    start_level(1);
}

static void on_orbs_hs_done(const char *name4, void *ud) {
    (void)ud;
    if (!s_active) return;
    hs_insert(&s_hs, name4, s_score, (uint16_t)s_lvl);
    hs_save(NVS_NS, &s_hs);
    char body[192];
    hs_format_lines(&s_hs, body, sizeof(body), " P");
    s_state = ORBS_ST_GAMEOVER;
    set_overlay(1, app_tr("TOP 5 KUGELN", "TOP 5 SILVER"), body,
                app_tr("NOCHMAL", "AGAIN"), 1);
}

static void bump_sound(float impact, uint32_t now) {
    if (impact > 48.0f && (now - s_last_bump_ms) >= 120u) {
        s_last_bump_ms = now;
        app_audio_play(APP_SFX_WALL_BUMP);
    }
}

static void step_physics(float dt, float gx, float gy, float gmag, uint32_t now) {
    float damp = expf(-VEL_DAMPING * dt);
    float max_r = BOWL_R - ORB_R;

    for (int i = 0; i < s_n_orbs; i++) {
        float ax = gx * s_accel_gain;
        float ay = gy * s_accel_gain;

        /* Loch-Anziehung / sanftes Einrasten */
        int prev_h = s_in_hole[i];
        int near_h = -1;
        float best_d = 1e9f;
        for (int h = 0; h < s_n_orbs; h++) {
            if (s_hole_owner[h] >= 0 && s_hole_owner[h] != i) continue;
            float dx = s_holes[h].x - s_ox[i];
            float dy = s_holes[h].y - s_oy[i];
            float d = sqrtf(dx * dx + dy * dy);
            if (d < best_d) {
                best_d = d;
                near_h = h;
            }
        }

        if (near_h >= 0 && best_d < 16.0f) {
            float dx = s_holes[near_h].x - s_ox[i];
            float dy = s_holes[near_h].y - s_oy[i];
            float spd = sqrtf(s_vx[i] * s_vx[i] + s_vy[i] * s_vy[i]);
            if (gmag < 0.28f) {
                ax += dx * 62.0f;
                ay += dy * 62.0f;
                if (best_d < 6.5f && spd < 120.0f) {
                    s_vx[i] *= 0.82f;
                    s_vy[i] *= 0.82f;
                    if (prev_h != near_h) {
                        if (prev_h >= 0) s_hole_owner[prev_h] = -1;
                        s_hole_owner[near_h] = (int8_t)i;
                        s_in_hole[i] = (int8_t)near_h;
                        app_audio_play(APP_SFX_LOCK_PIN);
                    }
                }
            } else if (prev_h >= 0) {
                /* Zu stark gekippt: Kugel rollt realistisch wieder heraus */
                s_hole_owner[prev_h] = -1;
                s_in_hole[i] = -1;
            }
        } else if (prev_h >= 0) {
            s_hole_owner[prev_h] = -1;
            s_in_hole[i] = -1;
        }

        s_vx[i] = (s_vx[i] + ax * dt) * damp;
        s_vy[i] = (s_vy[i] + ay * dt) * damp;

        float spd = sqrtf(s_vx[i] * s_vx[i] + s_vy[i] * s_vy[i]);
        if (spd > s_max_spd) {
            float k = s_max_spd / spd;
            s_vx[i] *= k;
            s_vy[i] *= k;
        }

        s_ox[i] += s_vx[i] * dt;
        s_oy[i] += s_vy[i] * dt;

        /* Runder Schalenrand (+ Gefahren-Rand ab Level 8+) */
        float r = sqrtf(s_ox[i] * s_ox[i] + s_oy[i] * s_oy[i]);
        if (r > max_r && r > 1e-4f) {
            float nx = -s_ox[i] / r;
            float ny = -s_oy[i] / r;
            s_ox[i] = s_ox[i] * (max_r / r);
            s_oy[i] = s_oy[i] * (max_r / r);
            float vn = s_vx[i] * nx + s_vy[i] * ny;
            if (vn < 0.0f) {
                s_vx[i] -= 1.45f * vn * nx;
                s_vy[i] -= 1.45f * vn * ny;
                if (s_rim_mode >= 1 && s_rim_grace_s <= 0.0f && -vn > 35.0f) {
                    if (s_rim_mode == 2) {
                        s_rim_ko = 1;
                    } else if ((now - s_last_rim_ms) >= 650u) {
                        s_last_rim_ms = now;
                        s_rim_flash_s = 0.25f;
                        app_audio_play(APP_SFX_TRAP);
                        if (s_rem_ms > 3000u) s_rem_ms -= 3000u;
                        else s_rem_ms = 0;
                    }
                } else {
                    bump_sound(-vn, now);
                }
            }
        }

        /* Stein-Pfosten (ab Level 8+) */
        for (int p = 0; p < s_n_posts; p++) {
            float dx = s_ox[i] - s_posts[p].x;
            float dy = s_oy[i] - s_posts[p].y;
            float d = sqrtf(dx * dx + dy * dy);
            float min_d = ORB_R + POST_R;
            if (d < min_d && d > 1e-4f) {
                float nx = dx / d, ny = dy / d;
                s_ox[i] = s_posts[p].x + nx * min_d;
                s_oy[i] = s_posts[p].y + ny * min_d;
                float vn = s_vx[i] * nx + s_vy[i] * ny;
                if (vn < 0.0f) {
                    s_vx[i] -= 1.45f * vn * nx;
                    s_vy[i] -= 1.45f * vn * ny;
                    bump_sound(-vn, now);
                }
            }
        }
    }

    /* Kugel-Kugel-Kollision */
    const float min_oo = ORB_R * 2.0f;
    for (int i = 0; i < s_n_orbs; i++) {
        for (int j = i + 1; j < s_n_orbs; j++) {
            float dx = s_ox[j] - s_ox[i];
            float dy = s_oy[j] - s_oy[i];
            float d = sqrtf(dx * dx + dy * dy);
            if (d < min_oo && d > 1e-4f) {
                float nx = dx / d, ny = dy / d;
                float overlap = (min_oo - d) * 0.5f;
                s_ox[i] -= nx * overlap;
                s_oy[i] -= ny * overlap;
                s_ox[j] += nx * overlap;
                s_oy[j] += ny * overlap;

                float rvx = s_vx[j] - s_vx[i];
                float rvy = s_vy[j] - s_vy[i];
                float vn = rvx * nx + rvy * ny;
                if (vn < 0.0f) {
                    float imp = -(1.0f + 0.65f) * vn * 0.5f;
                    s_vx[i] -= imp * nx;
                    s_vy[i] -= imp * ny;
                    s_vx[j] += imp * nx;
                    s_vy[j] += imp * ny;
                    bump_sound(-vn, now);
                }
            }
        }
    }
}

static void on_timer(lv_timer_t *tm) {
    (void)tm;
    if (!s_active || app_host_is_paused()) {
        s_last_tick_ms = now_ms();
        return;
    }
    uint32_t now = now_ms();
    uint32_t dt_ms = now - s_last_tick_ms;
    s_last_tick_ms = now;
    if (dt_ms > 60u) dt_ms = 60u;
    float dt = (float)dt_ms / 1000.0f;

    if (s_state != ORBS_ST_PLAY) return;

    if (s_rim_grace_s > 0.0f) {
        s_rim_grace_s -= dt;
        if (s_rim_grace_s < 0.0f) s_rim_grace_s = 0.0f;
    }
    if (s_rim_flash_s > 0.0f) {
        s_rim_flash_s -= dt;
        if (s_rim_flash_s <= 0.0f) {
            s_rim_flash_s = 0.0f;
            lv_obj_set_style_bg_color(s_layer, lv_color_make(12, 10, 14), 0);
        } else {
            lv_obj_set_style_bg_color(s_layer, lv_color_make(84, 18, 18), 0);
        }
    }

    if (dt_ms >= s_rem_ms) {
        s_rem_ms = 0;
        render_hud();
        if (s_score > s_best) s_best = s_score;
        if ((uint32_t)s_lvl > s_best_lvl) s_best_lvl = (uint32_t)s_lvl;
        nvs_save();
        app_audio_play(APP_SFX_GAME_OVER);
        s_state = ORBS_ST_GAMEOVER;
        if (s_score > 0 && !s_hs_submitted && hs_qualifies(&s_hs, s_score)) {
            s_hs_submitted = 1;
            char sub[48];
            snprintf(sub, sizeof(sub), app_tr("Punkte: %lu", "Score: %lu"), (unsigned long)s_score);
            set_overlay(0, "", "", "", 0);
            app_set_hidden(s_zero_btn, 1);
            app_set_hidden(s_reset_btn, 1);
            app_set_hidden(s_top5_btn, 1);
            hs_picker_open(app_tr("NEUE TOP 5!", "NEW TOP 5!"), sub, on_orbs_hs_done, NULL);
        } else {
            char body[128];
            snprintf(body, sizeof(body),
                     app_tr("Level %d  |  Score: %lu P\nBest: %lu P (L%lu)",
                            "Level %d  |  Score: %lu pts\nBest: %lu pts (L%lu)"),
                     s_lvl, (unsigned long)s_score,
                     (unsigned long)s_best, (unsigned long)s_best_lvl);
            set_overlay(1, app_tr("ZEIT ABGELAUFEN!", "TIME'S UP!"), body,
                        app_tr("NOCHMAL", "AGAIN"), 2);
        }
        return;
    }
    s_rem_ms -= dt_ms;

    float ax = 0.0f, ay = 0.0f, az = 1.0f;
    if (s_imu_ok && imu_qmi8658_read_accel(&ax, &ay, &az)) {
        float a = dt / (0.025f + dt);
        s_fx += (ax - s_fx) * a;
        s_fy += (ay - s_fy) * a;
        s_fz += (az - s_fz) * a;
    }
    float gx = 0.0f, gy = 0.0f;
    imu_tilt_apply(&s_zero, s_fx, s_fy, s_fz, &gx, &gy);
    float gmag = sqrtf(gx * gx + gy * gy);
    if (gmag < 0.02f) {
        gx = 0.0f;
        gy = 0.0f;
        gmag = 0.0f;
    } else if (gmag > 0.65f) {
        float k = 0.65f / gmag;
        gx *= k;
        gy *= k;
        gmag = 0.65f;
    }

    float sdt = dt / (float)SUB_STEPS;
    for (int s = 0; s < SUB_STEPS; s++) {
        step_physics(sdt, gx, gy, gmag, now);
        if (s_rim_ko) break;
    }

    if (s_rim_ko) {
        s_rim_ko = 0;
        lv_obj_set_style_bg_color(s_layer, lv_color_make(96, 16, 18), 0);
        if (s_score > s_best) s_best = s_score;
        if ((uint32_t)s_lvl > s_best_lvl) s_best_lvl = (uint32_t)s_lvl;
        nvs_save();
        app_audio_play(APP_SFX_TRAP);
        app_audio_play(APP_SFX_GAME_OVER);
        s_state = ORBS_ST_GAMEOVER;
        if (s_score > 0 && !s_hs_submitted && hs_qualifies(&s_hs, s_score)) {
            s_hs_submitted = 1;
            char sub[48];
            snprintf(sub, sizeof(sub), app_tr("Punkte: %lu", "Score: %lu"), (unsigned long)s_score);
            set_overlay(0, "", "", "", 0);
            app_set_hidden(s_zero_btn, 1);
            app_set_hidden(s_reset_btn, 1);
            app_set_hidden(s_top5_btn, 1);
            hs_picker_open(app_tr("NEUE TOP 5!", "NEW TOP 5!"), sub, on_orbs_hs_done, NULL);
        } else {
            char body[128];
            snprintf(body, sizeof(body),
                     app_tr("Level %d/%d  |  Score: %lu P\nBest: %lu P (L%lu)",
                            "Level %d/%d  |  Score: %lu pts\nBest: %lu pts (L%lu)"),
                     s_lvl, ORBS_MAX_LEVEL, (unsigned long)s_score,
                     (unsigned long)s_best, (unsigned long)s_best_lvl);
            set_overlay(1, app_tr("RAND BERUEHRT!", "RIM TOUCHED!"), body,
                        app_tr("NOCHMAL", "AGAIN"), 2);
        }
        return;
    }

    int seated = 0;
    for (int i = 0; i < s_n_orbs; i++) {
        int px = (int)lroundf(s_ox[i]);
        int py = (int)lroundf(s_oy[i]);
        if (px != s_last_px[i] || py != s_last_py[i]) {
            s_last_px[i] = px;
            s_last_py[i] = py;
            lv_obj_align(s_orb_wrap[i], LV_ALIGN_CENTER, px, py + BOWL_CENTER_DY);
        }
        int ok = (s_in_hole[i] >= 0);
        if (ok) seated++;
        lv_obj_set_style_bg_color(s_orb_body[i],
                                  ok ? lv_color_make(122, 248, 162)
                                     : lv_color_make(146, 232, 255),
                                  0);
        lv_obj_set_style_bg_color(s_orb_glow[i],
                                  ok ? lv_color_make(68, 224, 122)
                                     : lv_color_make(68, 192, 255),
                                  0);
    }
    for (int h = 0; h < s_n_orbs; h++) {
        lv_obj_set_style_border_color(s_hole_obj[h],
                                      (s_hole_owner[h] >= 0) ? lv_color_make(84, 232, 134)
                                                             : lv_color_make(166, 134, 78),
                                      0);
    }

    if (seated == s_n_orbs) {
        s_hold_win_s += dt;
        if (s_hold_win_s >= 0.35f) {
            uint32_t rem_sec = (s_rem_ms + 999u) / 1000u;
            uint32_t lvl_bonus = (uint32_t)s_lvl * 100u;
            uint32_t time_bonus = rem_sec * 15u;
            int all_done = (s_lvl >= ORBS_MAX_LEVEL) ? 1 : 0;
            if (all_done) lvl_bonus += 500u;
            s_score += lvl_bonus + time_bonus;
            if (s_score > s_best) s_best = s_score;
            if ((uint32_t)s_lvl > s_best_lvl) s_best_lvl = (uint32_t)s_lvl;
            nvs_save();
            app_audio_play(all_done ? APP_SFX_LEVEL_UP : APP_SFX_PORTAL);
            render_hud();
            if (all_done) {
                s_state = ORBS_ST_VICTORY;
                if (s_score > 0 && !s_hs_submitted && hs_qualifies(&s_hs, s_score)) {
                    s_hs_submitted = 1;
                    char sub[48];
                    snprintf(sub, sizeof(sub), app_tr("Punkte: %lu", "Score: %lu"), (unsigned long)s_score);
                    set_overlay(0, "", "", "", 0);
                    app_set_hidden(s_zero_btn, 1);
                    app_set_hidden(s_reset_btn, 1);
                    app_set_hidden(s_top5_btn, 1);
                    hs_picker_open(app_tr("MEISTER-RUN!", "MASTER RUN!"), sub, on_orbs_hs_done, NULL);
                } else {
                    char body[144];
                    snprintf(body, sizeof(body),
                             app_tr("Alle 15 Level geschafft!\nBonus +500 | Gesamt: %lu P",
                                    "All 15 levels cleared!\nBonus +500 | Total: %lu pts"),
                             (unsigned long)s_score);
                    set_overlay(1, app_tr("MEISTER-RUN!", "MASTER RUN!"), body,
                                app_tr("NOCHMAL", "AGAIN"), 1);
                }
            } else {
                s_state = ORBS_ST_CLEAR;
                char body[144];
                snprintf(body, sizeof(body),
                         app_tr("Level +%lu | Zeit +%lu (%lus)\nGesamt: %lu P (Best: %lu P)",
                                "Level +%lu | Time +%lu (%lus)\nTotal: %lu pts (Best: %lu)"),
                         (unsigned long)lvl_bonus, (unsigned long)time_bonus,
                         (unsigned long)rem_sec,
                         (unsigned long)s_score, (unsigned long)s_best);
                set_overlay(1, app_tr("ALLE IM LOCH!", "ALL SEATED!"),
                            body, app_tr("WEITER", "NEXT"), 1);
            }
            return;
        }
    } else {
        s_hold_win_s = 0.0f;
    }

    if (gmag > 0.10f && (now - s_last_act_ms) >= 2000u) {
        s_last_act_ms = now;
        app_host_notify_activity();
    }

    uint32_t sec = (s_rem_ms + 999u) / 1000u;
    if (sec != s_last_hud_sec) {
        render_hud();
    }
}

static void on_zero(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != ORBS_ST_PLAY) return;
    if (s_imu_ok) {
        (void)imu_qmi8658_read_accel(&s_fx, &s_fy, &s_fz);
        (void)imu_tilt_zero_capture(&s_zero);
    }
    app_audio_play(APP_SFX_CLICK);
}

static void on_reset(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != ORBS_ST_PLAY) return;
    app_audio_play(APP_SFX_CLICK);
    start_level(s_lvl);
}

static void on_top5(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != ORBS_ST_PLAY) return;
    app_audio_play(APP_SFX_CLICK);
    char body[192];
    hs_format_lines(&s_hs, body, sizeof(body), " P");
    s_state = ORBS_ST_TOP5;
    set_overlay(1, app_tr("TOP 5 KUGELN", "TOP 5 SILVER"), body,
                app_tr("SCHLIESSEN", "CLOSE"), 0);
}

static void on_ov_btn(lv_event_t *e) {
    (void)e;
    if (!s_active) return;
    app_audio_play(APP_SFX_CLICK);
    if (s_state == ORBS_ST_CLEAR) {
        start_level(s_lvl + 1);
    } else if (s_state == ORBS_ST_TOP5) {
        s_state = ORBS_ST_PLAY;
        s_last_tick_ms = now_ms();
        set_overlay(0, "", "", "", 0);
    } else {
        start_run();
    }
}

static lv_obj_t *make_circle(lv_obj_t *p, int sz, lv_color_t bg, lv_color_t bd, int bw) {
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, sz, sz);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, bg, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(o, bd, 0);
    lv_obj_set_style_border_width(o, bw, 0);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

static void rune_orbs_init(const AppHostCtx *ctx) {
    s_active = 0;
    nvs_load();

    s_layer = app_make_layer(ctx->disc);
    lv_obj_set_style_bg_color(s_layer, lv_color_make(12, 10, 14), 0);
    lv_obj_set_style_bg_opa(s_layer, LV_OPA_COVER, 0);

    /* Runde RPG-Holz-/Steinschale */
    s_bowl = make_circle(s_layer, 322, lv_color_make(36, 28, 24),
                         lv_color_make(174, 138, 78), 6);
    lv_obj_align(s_bowl, LV_ALIGN_CENTER, 0, BOWL_CENTER_DY);

    lv_obj_t *inner_ring = make_circle(s_bowl, 246, lv_color_make(30, 24, 22),
                                       lv_color_make(84, 68, 48), 2);
    lv_obj_center(inner_ring);

    /* Warn-Chip fuer Gefahren-Rand (ab Level 8+) */
    s_rim_chip = app_make_chip(s_layer, 1);
    lv_obj_set_size(s_rim_chip, 126, 20);
    lv_obj_set_style_pad_all(s_rim_chip, 0, 0);
    lv_obj_set_style_bg_color(s_rim_chip, lv_color_make(96, 18, 20), 0);
    lv_obj_set_style_border_color(s_rim_chip, lv_color_make(255, 102, 78), 0);
    lv_obj_align(s_rim_chip, LV_ALIGN_TOP_MID, 0, 74);
    s_rim_lab = lv_label_create(s_rim_chip);
    lv_obj_set_style_text_font(s_rim_lab, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_rim_lab, lv_color_make(255, 214, 198), 0);
    lv_obj_center(s_rim_lab);
    app_set_hidden(s_rim_chip, 1);

    /* HUD */
    lv_obj_t *hc = app_make_chip(s_layer, 1);
    lv_obj_set_size(hc, 268, 24);
    lv_obj_set_style_pad_all(hc, 0, 0);
    lv_obj_align(hc, LV_ALIGN_TOP_MID, 0, 48);

    s_hud_lvl = lv_label_create(hc);
    lv_obj_set_style_text_font(s_hud_lvl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_hud_lvl, lv_color_make(255, 224, 132), 0);
    lv_obj_align(s_hud_lvl, LV_ALIGN_LEFT_MID, 12, 0);

    s_hud_cnt = lv_label_create(hc);
    lv_obj_set_style_text_font(s_hud_cnt, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_hud_cnt, lv_color_make(136, 240, 170), 0);
    lv_obj_align(s_hud_cnt, LV_ALIGN_LEFT_MID, 54, 0);

    s_hud_score = lv_label_create(hc);
    lv_obj_set_style_text_font(s_hud_score, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_hud_score, lv_color_make(255, 212, 86), 0);
    lv_obj_align(s_hud_score, LV_ALIGN_LEFT_MID, 108, 0);

    s_hud_time = lv_label_create(hc);
    lv_obj_set_style_text_font(s_hud_time, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_hud_time, lv_color_make(216, 208, 192), 0);
    lv_obj_align(s_hud_time, LV_ALIGN_RIGHT_MID, -12, 0);

    /* Loecher */
    for (int i = 0; i < MAX_ORBS; i++) {
        s_hole_obj[i] = make_circle(s_layer, (int)(HOLE_R * 2.0f),
                                    lv_color_make(8, 6, 10),
                                    lv_color_make(166, 134, 78), 2);
        app_set_hidden(s_hole_obj[i], 1);
    }

    /* Stein-Pfosten */
    for (int i = 0; i < MAX_POSTS; i++) {
        s_post_obj[i] = make_circle(s_layer, (int)(POST_R * 2.0f),
                                    lv_color_make(92, 86, 104),
                                    lv_color_make(198, 178, 128), 2);
        app_set_hidden(s_post_obj[i], 1);
    }

    /* Kugeln */
    for (int i = 0; i < MAX_ORBS; i++) {
        lv_obj_t *w = lv_obj_create(s_layer);
        lv_obj_remove_style_all(w);
        lv_obj_set_size(w, 26, 26);
        lv_obj_set_clickable(w, false);
        lv_obj_set_scrollable(w, false);

        lv_obj_t *sh = make_circle(w, 18, lv_color_make(6, 4, 8), lv_color_make(6, 4, 8), 0);
        lv_obj_set_style_bg_opa(sh, LV_OPA_60, 0);
        lv_obj_align(sh, LV_ALIGN_CENTER, 2, 3);

        lv_obj_t *gl = make_circle(w, 24, lv_color_make(68, 192, 255), lv_color_make(68, 192, 255), 0);
        lv_obj_set_style_bg_opa(gl, LV_OPA_40, 0);
        lv_obj_center(gl);

        lv_obj_t *bd = make_circle(w, (int)(ORB_R * 2.0f),
                                   lv_color_make(146, 232, 255),
                                   lv_color_make(235, 250, 255), 1);
        lv_obj_center(bd);

        lv_obj_t *sp = make_circle(w, 6, lv_color_white(), lv_color_white(), 0);
        lv_obj_set_style_bg_opa(sp, LV_OPA_80, 0);
        lv_obj_align(sp, LV_ALIGN_CENTER, -3, -3);

        app_set_hidden(w, 1);
        s_orb_wrap[i] = w;
        s_orb_glow[i] = gl;
        s_orb_body[i] = bd;
    }

    /* Overlay */
    s_ov_box = lv_obj_create(s_layer);
    lv_obj_set_size(s_ov_box, 294, 168);
    lv_obj_align(s_ov_box, LV_ALIGN_TOP_MID, 0, 152);
    lv_obj_set_style_bg_color(s_ov_box, lv_color_make(14, 12, 18), 0);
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
    lv_obj_set_style_text_color(s_ov_body, lv_color_make(238, 228, 208), 0);
    lv_obj_align(s_ov_body, LV_ALIGN_TOP_MID, 0, 40);

    s_ov_btn = app_make_btn(ctx->scr, "WEITER", on_ov_btn, NULL);
    lv_obj_set_size(s_ov_btn, 200, 46);
    lv_obj_align(s_ov_btn, LV_ALIGN_TOP_MID, 0, 302);
    lv_obj_set_ext_click_area(s_ov_btn, 12);
    app_set_hidden(s_ov_btn, 1);

    /* Untere Buttons */
    s_zero_btn = app_make_btn(ctx->scr, "Null", on_zero, NULL);
    lv_obj_set_size(s_zero_btn, 78, 34);
    lv_obj_align(s_zero_btn, LV_ALIGN_TOP_MID, -86, 404);
    lv_obj_set_ext_click_area(s_zero_btn, 10);
    app_set_hidden(s_zero_btn, 1);

    s_reset_btn = app_make_btn(ctx->scr, "Neu", on_reset, NULL);
    lv_obj_set_size(s_reset_btn, 78, 34);
    lv_obj_align(s_reset_btn, LV_ALIGN_TOP_MID, 0, 404);
    lv_obj_set_ext_click_area(s_reset_btn, 10);
    app_set_hidden(s_reset_btn, 1);

    s_top5_btn = app_make_btn(ctx->scr, "Top 5", on_top5, NULL);
    lv_obj_set_size(s_top5_btn, 78, 34);
    lv_obj_align(s_top5_btn, LV_ALIGN_TOP_MID, 86, 404);
    lv_obj_set_ext_click_area(s_top5_btn, 10);
    app_set_hidden(s_top5_btn, 1);
}

static void rune_orbs_enter(void) {
    s_active = 1;
    nvs_load();
    s_imu_ok = imu_qmi8658_init() ? 1 : 0;
    s_fx = 0.0f;
    s_fy = 0.0f;
    s_fz = 1.0f;
    imu_tilt_zero_reset(&s_zero);
    if (s_imu_ok) {
        (void)imu_qmi8658_read_accel(&s_fx, &s_fy, &s_fz);
        (void)imu_tilt_zero_capture(&s_zero);
    }
    s_rim_flash_s = 0.0f;
    lv_obj_set_style_bg_color(s_layer, lv_color_make(12, 10, 14), 0);
    s_last_act_ms = now_ms();
    app_set_hidden(s_layer, 0);
    start_run();
    if (!s_tm) s_tm = lv_timer_create(on_timer, 20, NULL);
    else lv_timer_resume(s_tm);
    ESP_LOGI(TAG, "Silberkugeln aktiv (IMU=%s, Best=%lu)", s_imu_ok ? "OK" : "FEHLER", (unsigned long)s_best);
}

static void rune_orbs_leave(void) {
    s_active = 0;
    hs_picker_close();
    if (s_tm) lv_timer_pause(s_tm);
    app_set_hidden(s_layer, 1);
    set_overlay(0, "", "", "", 0);
    app_set_hidden(s_zero_btn, 1);
    app_set_hidden(s_reset_btn, 1);
    app_set_hidden(s_top5_btn, 1);
}

static void rune_orbs_side_key(int dir) {
    if (!s_active) return;
    if (dir > 0) {
        if (s_state == ORBS_ST_PLAY) on_zero(NULL);
        else on_ov_btn(NULL);
    } else if (dir < 0 && s_state == ORBS_ST_PLAY) {
        start_level(s_lvl);
    }
}

const AppDesc k_rune_orbs_app = {
    .id = "rune_orbs",
    .title_de = "Silberkugeln",
    .title_en = "Silver Orbs",
    .subtitle_de = "15 Level & Gefahren-Rand",
    .subtitle_en = "15 Levels & Hazard Rim",
    .accent = 0,
    .init = rune_orbs_init,
    .enter = rune_orbs_enter,
    .leave = rune_orbs_leave,
    .on_side_key = rune_orbs_side_key,
    .tick = NULL,
};
