#include "unstable_orb_app.h"

#include "app_audio.h"
#include "app_lang.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "imu_qmi8658.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static const char *TAG = "unstable_orb";

#define ORB_MAX_PLAYERS  6
#define ORB_MAX_HEARTS   2
#define ORB_RUNE_COUNT   4
#define ORB_CENTER_DY    24

typedef enum {
    ORB_ST_MENU = 0,
    ORB_ST_PLAY,
    ORB_ST_PASS,
    ORB_ST_BOOM,
    ORB_ST_VICTORY
} OrbState;

typedef enum {
    TASK_TAP3 = 0,
    TASK_SHAKE,
    TASK_TILT,
    TASK_RUNE,
    TASK_COUNT
} OrbTask;

static const int16_t k_rune_pos[ORB_RUNE_COUNT][2] = {
    {-118, -56},
    { 118, -56},
    {-118, 104},
    { 118, 104},
};
static const char *const k_rune_glyph[ORB_RUNE_COUNT] = {"I", "II", "III", "IV"};

static int s_active = 0;
static int s_imu_ok = 0;
static OrbState s_state = ORB_ST_MENU;
static int s_num_players = 3;
static uint8_t s_hearts[ORB_MAX_PLAYERS];
static int s_cur_p = 0;

static uint32_t s_fuse_ms = 20000u;
static uint32_t s_fuse_elapsed_ms = 0;
static uint32_t s_next_tick_ms = 0;
static uint32_t s_pass_until_ms = 0;
static uint32_t s_last_tick_ms = 0;
static uint32_t s_pause_at_ms = 0;
static float s_pulse_ph = 0.0f;
static uint32_t s_last_glow_ms = 0;
static int s_last_glow_r = -1, s_last_glow_g = -1, s_last_glow_b = -1;
static int s_last_core_r = -1, s_last_core_g = -1, s_last_core_b = -1;

static OrbTask s_task = TASK_TAP3;
static int s_prev_task = -1;
static int s_tap_cnt = 0;
static int s_target_rune = 0;
static int s_tilt_dir = 0; /* 0=L, 1=R, 2=UP/VORNE, 3=DOWN/ZURUECK */
static ImuTiltZero s_task_zero;
static float s_tilt_hold_s = 0.0f;

static float s_prev_ax = 0.0f, s_prev_ay = 0.0f, s_prev_az = 1.0f;
static int s_shake_hits = 0;
static uint32_t s_last_shake_ms = 0;

/* UI */
static lv_obj_t *s_layer;
static lv_obj_t *s_hud_chip;
static lv_obj_t *s_hud_lab;
static lv_obj_t *s_heart_obj[ORB_MAX_HEARTS];
static lv_obj_t *s_task_chip;
static lv_obj_t *s_task_lab;
static lv_obj_t *s_orb_glow;
static lv_obj_t *s_orb_core;
static lv_obj_t *s_orb_lab;
static lv_obj_t *s_orb_tap;
static lv_obj_t *s_rune_btn[ORB_RUNE_COUNT];

static lv_obj_t *s_menu_box;
static lv_obj_t *s_menu_title;
static lv_obj_t *s_players_lab;
static lv_obj_t *s_p_dec_btn;
static lv_obj_t *s_p_inc_btn;
static lv_obj_t *s_start_btn;

static lv_obj_t *s_ov_box;
static lv_obj_t *s_ov_title;
static lv_obj_t *s_ov_body;
static lv_obj_t *s_ov_btn;

static lv_obj_t *s_mode_btn;
static lv_timer_t *s_tm;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static int alive_count(void) {
    int c = 0;
    for (int i = 0; i < s_num_players; i++) {
        if (s_hearts[i] > 0) c++;
    }
    return c;
}

static int first_alive(void) {
    for (int i = 0; i < s_num_players; i++) {
        if (s_hearts[i] > 0) return i;
    }
    return 0;
}

static int next_alive_after(int cur) {
    for (int step = 1; step <= s_num_players; step++) {
        int cand = (cur + step) % s_num_players;
        if (s_hearts[cand] > 0) return cand;
    }
    return cur;
}

static void style_rune(int i, int lit) {
    if (i < 0 || i >= ORB_RUNE_COUNT) return;
    lv_obj_set_style_bg_color(s_rune_btn[i],
                              lit ? lv_color_make(250, 206, 68)
                                  : lv_color_make(28, 22, 38),
                              0);
    lv_obj_set_style_border_color(s_rune_btn[i],
                                  lit ? lv_color_white()
                                      : lv_color_make(108, 92, 72),
                                  0);
    lv_obj_set_style_border_width(s_rune_btn[i], lit ? 4 : 2, 0);
    lv_obj_t *lab = lv_obj_get_child(s_rune_btn[i], 0);
    if (lab) {
        lv_obj_set_style_text_color(lab,
                                    lit ? lv_color_make(18, 12, 8)
                                        : lv_color_make(190, 178, 158),
                                    0);
    }
}

static void set_play_visible(int show) {
    app_set_hidden(s_hud_chip, !show);
    app_set_hidden(s_task_chip, !show);
    app_set_hidden(s_orb_glow, !show);
    app_set_hidden(s_orb_core, !show);
    app_set_hidden(s_orb_tap, !show);
    for (int i = 0; i < ORB_RUNE_COUNT; i++) app_set_hidden(s_rune_btn[i], !show);
    app_set_hidden(s_mode_btn, !show);
}

static void set_menu_visible(int show) {
    app_set_hidden(s_menu_box, !show);
    app_set_hidden(s_p_dec_btn, !show);
    app_set_hidden(s_p_inc_btn, !show);
    app_set_hidden(s_start_btn, !show);
}

static void set_overlay(int show, const char *title, const char *body, const char *btn_txt, int accent) {
    app_set_hidden(s_ov_box, !show);
    app_set_hidden(s_ov_btn, !show);
    if (show) {
        lv_label_set_text(s_ov_title, title);
        lv_label_set_text(s_ov_body, body);
        app_set_btn_text(s_ov_btn, btn_txt);
        app_style_btn(s_ov_btn, accent);
    }
}

static void render_hud(void) {
    char buf[40];
    snprintf(buf, sizeof(buf), "%s%d   %d/%d",
             app_tr("S", "P"), s_cur_p + 1, alive_count(), s_num_players);
    lv_label_set_text(s_hud_lab, buf);
    for (int i = 0; i < ORB_MAX_HEARTS; i++) {
        int on = (i < (int)s_hearts[s_cur_p]);
        lv_obj_set_style_bg_color(s_heart_obj[i],
                                  on ? lv_color_make(238, 62, 74)
                                     : lv_color_make(46, 30, 36),
                                  0);
        lv_obj_set_style_border_color(s_heart_obj[i],
                                      on ? lv_color_make(255, 178, 184)
                                         : lv_color_make(96, 68, 72),
                                      0);
    }
    app_set_btn_text(s_mode_btn, app_tr("Spieler", "Players"));
}

static void update_orb_color(int force) {
    float p = (s_fuse_ms > 0) ? ((float)s_fuse_elapsed_ms / (float)s_fuse_ms) : 0.0f;
    if (p < 0.0f) p = 0.0f;
    if (p > 1.0f) p = 1.0f;

    uint8_t r, g, b;
    if (p < 0.45f) {
        float t = p / 0.45f;
        r = (uint8_t)(64 + t * 186);
        g = (uint8_t)(210 - t * 10);
        b = (uint8_t)(250 - t * 176);
    } else {
        float t = (p - 0.45f) / 0.55f;
        r = 250;
        g = (uint8_t)(200 - t * 150);
        b = (uint8_t)(74 - t * 28);
    }

    /* Opake Vormischung gegen den Hintergrund (14, 10, 20) — kein Alpha-Flackern */
    float wave = 0.5f + 0.5f * sinf(s_pulse_ph);
    float ga = 0.25f + wave * 0.42f;
    int gr = (int)(14.0f + ((float)r - 14.0f) * ga);
    int gg = (int)(10.0f + ((float)g - 10.0f) * ga);
    int gb = (int)(20.0f + ((float)b - 20.0f) * ga);

    if (force ||
        abs(gr - s_last_glow_r) >= 2 ||
        abs(gg - s_last_glow_g) >= 2 ||
        abs(gb - s_last_glow_b) >= 2) {
        s_last_glow_r = gr;
        s_last_glow_g = gg;
        s_last_glow_b = gb;
        lv_obj_set_style_bg_color(s_orb_glow, lv_color_make((uint8_t)gr, (uint8_t)gg, (uint8_t)gb), 0);
    }

    if (force ||
        abs((int)r - s_last_core_r) >= 2 ||
        abs((int)g - s_last_core_g) >= 2 ||
        abs((int)b - s_last_core_b) >= 2) {
        s_last_core_r = (int)r;
        s_last_core_g = (int)g;
        s_last_core_b = (int)b;
        lv_obj_set_style_border_color(s_orb_core, lv_color_make(r, g, b), 0);
        lv_obj_set_style_bg_color(s_orb_core, lv_color_make(r / 4, g / 4, b / 4), 0);
    }
}

static void assign_task(void) {
    int max_t = s_imu_ok ? TASK_COUNT : 2; /* Ohne IMU nur Tap/Rune */
    OrbTask next;
    if (!s_imu_ok) {
        next = (s_prev_task == TASK_TAP3) ? TASK_RUNE : TASK_TAP3;
    } else {
        do {
            next = (OrbTask)(esp_random() % (uint32_t)max_t);
        } while ((int)next == s_prev_task);
    }
    s_prev_task = (int)next;
    s_task = next;
    s_tap_cnt = 0;
    s_shake_hits = 0;
    s_tilt_hold_s = 0.0f;

    for (int i = 0; i < ORB_RUNE_COUNT; i++) style_rune(i, 0);
    lv_obj_set_style_border_color(s_task_chip, lv_color_make(190, 160, 96), 0);

    if (s_task == TASK_TAP3) {
        lv_label_set_text(s_task_lab, app_tr("3x Kristall tippen!", "Tap crystal 3x!"));
        lv_label_set_text(s_orb_lab, "0 / 3");
    } else if (s_task == TASK_SHAKE) {
        lv_label_set_text(s_task_lab, app_tr("Kraeftig schuetteln!", "Shake hard!"));
        lv_label_set_text(s_orb_lab, app_tr("SCHUETTELN", "SHAKE"));
    } else if (s_task == TASK_TILT) {
        s_tilt_dir = (int)(esp_random() % 4u);
        imu_tilt_zero_reset(&s_task_zero);
        if (s_imu_ok) {
            (void)imu_tilt_zero_capture(&s_task_zero);
        }
        static const char *const k_de[4] = {"LINKS", "RECHTS", "VORNE", "ZURUECK"};
        static const char *const k_en[4] = {"LEFT", "RIGHT", "FORWARD", "BACK"};
        static const char *const k_arr[4] = {"<--", "-->", "^", "v"};
        char buf[48];
        snprintf(buf, sizeof(buf), app_tr("Kippen: %s!", "Tilt: %s!"),
                 app_tr(k_de[s_tilt_dir], k_en[s_tilt_dir]));
        lv_label_set_text(s_task_lab, buf);
        lv_label_set_text(s_orb_lab, k_arr[s_tilt_dir]);
    } else {
        s_target_rune = (int)(esp_random() % ORB_RUNE_COUNT);
        style_rune(s_target_rune, 1);
        char buf[48];
        snprintf(buf, sizeof(buf), app_tr("Rune %s tippen!", "Tap rune %s!"),
                 k_rune_glyph[s_target_rune]);
        lv_label_set_text(s_task_lab, buf);
        lv_label_set_text(s_orb_lab, k_rune_glyph[s_target_rune]);
    }
    s_state = ORB_ST_PLAY;
    render_hud();
}

static void complete_task(void) {
    app_host_notify_activity();
    app_audio_play(APP_SFX_COINS);
    for (int i = 0; i < ORB_RUNE_COUNT; i++) style_rune(i, 0);
    s_cur_p = next_alive_after(s_cur_p);
    s_state = ORB_ST_PASS;
    s_pass_until_ms = now_ms() + 1100u;

    char buf[48];
    snprintf(buf, sizeof(buf), app_tr("WEITERGEBEN! -> S%d", "PASS IT! -> P%d"), s_cur_p + 1);
    lv_label_set_text(s_task_lab, buf);
    lv_obj_set_style_border_color(s_task_chip, lv_color_make(84, 232, 134), 0);
    lv_label_set_text(s_orb_lab, app_tr("WEITER!", "PASS!"));
    render_hud();
}

static void trigger_boom(void) {
    int victim = s_cur_p;
    if (s_hearts[victim] > 0) s_hearts[victim]--;
    lv_obj_set_style_bg_color(s_layer, lv_color_make(120, 18, 22), 0);
    app_audio_play(APP_SFX_ORB_BOOM);
    set_play_visible(0);

    if (alive_count() <= 1) {
        int win_p = first_alive();
        s_state = ORB_ST_VICTORY;
        app_audio_play(APP_SFX_LEVEL_UP);
        char body[136];
        snprintf(body, sizeof(body),
                 app_tr("Spieler %d ist explodiert!\n\nSieger: Spieler %d!",
                        "Player %d exploded!\n\nWinner: Player %d!"),
                 victim + 1, win_p + 1);
        set_overlay(1, app_tr("VERLIERER!", "LOSER!"), body,
                    app_tr("NOCHMAL", "AGAIN"), 2);
    } else {
        s_state = ORB_ST_BOOM;
        s_cur_p = next_alive_after(victim);
        char body[136];
        snprintf(body, sizeof(body),
                 app_tr("Spieler %d verliert 1 Herz! (%d uebrig)\nWeiter mit Spieler %d!",
                        "Player %d loses 1 heart! (%d left)\nNext: Player %d!"),
                 victim + 1, (int)s_hearts[victim], s_cur_p + 1);
        set_overlay(1, app_tr("VERLIERER!", "LOSER!"), body,
                    app_tr("NAECHSTE RUNDE", "NEXT ROUND"), 2);
    }
}

static void start_round(void) {
    lv_obj_set_style_bg_color(s_layer, lv_color_make(14, 10, 20), 0);
    s_fuse_ms = 14000u + (esp_random() % 16001u); /* 14..30s */
    s_fuse_elapsed_ms = 0;
    s_pulse_ph = 0.0f;
    s_last_glow_ms = 0;
    s_pause_at_ms = 0;
    s_last_tick_ms = now_ms();
    s_next_tick_ms = s_last_tick_ms + 800u;
    s_prev_task = -1;
    set_menu_visible(0);
    set_overlay(0, "", "", "", 0);
    set_play_visible(1);
    assign_task();
    update_orb_color(1);
}

static void start_match(void) {
    for (int i = 0; i < ORB_MAX_PLAYERS; i++) {
        s_hearts[i] = (i < s_num_players) ? ORB_MAX_HEARTS : 0;
    }
    s_cur_p = 0;
    start_round();
}

static void show_menu(void) {
    s_state = ORB_ST_MENU;
    lv_obj_set_style_bg_color(s_layer, lv_color_make(14, 10, 20), 0);
    set_play_visible(0);
    set_overlay(0, "", "", "", 0);
    set_menu_visible(1);

    lv_label_set_text(s_menu_title, app_tr("INSTABILER KRISTALL", "UNSTABLE ORB"));
    char pbuf[32];
    snprintf(pbuf, sizeof(pbuf), app_tr("Spieler: %d", "Players: %d"), s_num_players);
    lv_label_set_text(s_players_lab, pbuf);
    app_style_btn(s_p_dec_btn, (s_num_players <= 2) ? 3 : 0);
    app_style_btn(s_p_inc_btn, (s_num_players >= ORB_MAX_PLAYERS) ? 3 : 0);
    app_set_btn_text(s_start_btn, "START");
    app_style_btn(s_start_btn, 1);
}

static void on_timer(lv_timer_t *tm) {
    (void)tm;
    if (!s_active || app_host_is_paused()) {
        if (s_active && s_pause_at_ms == 0) {
            s_pause_at_ms = now_ms();
        }
        s_last_tick_ms = now_ms();
        return;
    }
    uint32_t now = now_ms();
    if (s_pause_at_ms != 0) {
        uint32_t pd = now - s_pause_at_ms;
        s_pause_at_ms = 0;
        s_next_tick_ms += pd;
        s_pass_until_ms += pd;
        s_last_tick_ms = now;
    }
    uint32_t dt_ms = now - s_last_tick_ms;
    s_last_tick_ms = now;
    if (dt_ms > 60u) dt_ms = 60u;
    float dt = (float)dt_ms / 1000.0f;

    if (s_state != ORB_ST_PLAY && s_state != ORB_ST_PASS) return;

    s_fuse_elapsed_ms += dt_ms;
    if (s_fuse_elapsed_ms >= s_fuse_ms) {
        trigger_boom();
        return;
    }

    float p = (float)s_fuse_elapsed_ms / (float)s_fuse_ms;
    s_pulse_ph += dt * (2.2f + p * 3.8f);
    if (s_pulse_ph >= 6.2831853f) s_pulse_ph -= 6.2831853f;
    if ((int32_t)(now - s_next_tick_ms) >= 0) {
        app_audio_play(APP_SFX_ORB_TICK);
        uint32_t iv = (uint32_t)(850.0f - p * 710.0f);
        if (iv < 140u) iv = 140u;
        s_next_tick_ms = now + iv;
    }
    if ((now - s_last_glow_ms) >= 50u) {
        s_last_glow_ms = now;
        update_orb_color(0);
    }

    if (s_state == ORB_ST_PASS) {
        if ((int32_t)(now - s_pass_until_ms) >= 0) {
            assign_task();
        }
        return;
    }

    /* IMU-Aufgaben */
    if (s_imu_ok && (s_task == TASK_SHAKE || s_task == TASK_TILT)) {
        float ax = 0.0f, ay = 0.0f, az = 1.0f;
        if (imu_qmi8658_read_accel(&ax, &ay, &az)) {
            if (s_task == TASK_SHAKE) {
                float mag = sqrtf(ax * ax + ay * ay + az * az);
                float dx = ax - s_prev_ax, dy = ay - s_prev_ay, dz = az - s_prev_az;
                float delta = sqrtf(dx * dx + dy * dy + dz * dz);
                if ((fabsf(mag - 1.0f) > 0.72f || delta > 0.85f) &&
                    (now - s_last_shake_ms) >= 180u) {
                    if (s_shake_hits > 0 && (now - s_last_shake_ms) > 900u) {
                        s_shake_hits = 0;
                    }
                    s_last_shake_ms = now;
                    s_shake_hits++;
                    app_audio_play(APP_SFX_WALL_BUMP);
                    if (s_shake_hits >= 2) {
                        complete_task();
                        return;
                    }
                }
            } else if (s_task == TASK_TILT) {
                float gx = 0.0f, gy = 0.0f;
                imu_tilt_apply(&s_task_zero, ax, ay, az, &gx, &gy);
                int ok = 0;
                if (s_tilt_dir == 0 && gx < -0.42f) ok = 1;
                else if (s_tilt_dir == 1 && gx > 0.42f) ok = 1;
                else if (s_tilt_dir == 2 && gy < -0.42f) ok = 1;
                else if (s_tilt_dir == 3 && gy > 0.42f) ok = 1;
                if (ok) {
                    s_tilt_hold_s += dt;
                    if (s_tilt_hold_s >= 0.15f) {
                        complete_task();
                        return;
                    }
                } else {
                    s_tilt_hold_s = 0.0f;
                }
            }
            s_prev_ax = ax;
            s_prev_ay = ay;
            s_prev_az = az;
        }
    }
}

static void on_orb_tap(lv_event_t *e) {
    (void)e;
    if (!s_active) return;
    app_host_notify_activity();
    if (s_state == ORB_ST_PASS) {
        assign_task();
        return;
    }
    if (s_state == ORB_ST_PLAY && s_task == TASK_TAP3) {
        s_tap_cnt++;
        app_audio_play(APP_SFX_CLICK);
        char buf[16];
        snprintf(buf, sizeof(buf), "%d / 3", s_tap_cnt);
        lv_label_set_text(s_orb_lab, buf);
        if (s_tap_cnt >= 3) complete_task();
    }
}

static void on_rune_tap(lv_event_t *e) {
    if (!s_active || s_state != ORB_ST_PLAY) return;
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    app_host_notify_activity();
    if (s_task == TASK_RUNE && idx == s_target_rune) {
        complete_task();
    } else {
        app_audio_play(APP_SFX_NAT1);
    }
}

static void on_players_step(lv_event_t *e) {
    if (!s_active || s_state != ORB_ST_MENU) return;
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    int n = s_num_players + d;
    if (n < 2) n = 2;
    if (n > ORB_MAX_PLAYERS) n = ORB_MAX_PLAYERS;
    s_num_players = n;
    app_audio_play(APP_SFX_CLICK);
    show_menu();
}

static void on_start_btn(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != ORB_ST_MENU) return;
    app_audio_play(APP_SFX_CLICK);
    start_match();
}

static void on_ov_btn(lv_event_t *e) {
    (void)e;
    if (!s_active) return;
    app_audio_play(APP_SFX_CLICK);
    if (s_state == ORB_ST_BOOM) start_round();
    else if (s_state == ORB_ST_VICTORY) start_match();
}

static void on_mode_btn(lv_event_t *e) {
    (void)e;
    if (!s_active) return;
    app_audio_play(APP_SFX_CLICK);
    show_menu();
}

static void unstable_orb_init(const AppHostCtx *ctx) {
    s_active = 0;

    s_layer = app_make_layer(ctx->disc);
    lv_obj_set_style_bg_color(s_layer, lv_color_make(14, 10, 20), 0);
    lv_obj_set_style_bg_opa(s_layer, LV_OPA_COVER, 0);

    s_hud_chip = app_make_chip(s_layer, 1);
    lv_obj_set_size(s_hud_chip, 240, 24);
    lv_obj_set_style_pad_all(s_hud_chip, 0, 0);
    lv_obj_align(s_hud_chip, LV_ALIGN_TOP_MID, 0, 48);

    s_hud_lab = lv_label_create(s_hud_chip);
    lv_obj_set_style_text_font(s_hud_lab, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_hud_lab, lv_color_make(255, 224, 132), 0);
    lv_obj_align(s_hud_lab, LV_ALIGN_LEFT_MID, 14, 0);

    for (int i = 0; i < ORB_MAX_HEARTS; i++) {
        lv_obj_t *h = lv_obj_create(s_hud_chip);
        lv_obj_remove_style_all(h);
        lv_obj_set_size(h, 12, 12);
        lv_obj_set_style_radius(h, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(h, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(h, 1, 0);
        lv_obj_align(h, LV_ALIGN_RIGHT_MID, -14 - i * 18, 0);
        lv_obj_set_clickable(h, false);
        s_heart_obj[i] = h;
    }

    s_task_chip = app_make_chip(s_layer, 1);
    lv_obj_set_size(s_task_chip, 312, 42);
    lv_obj_set_style_pad_all(s_task_chip, 0, 0);
    lv_obj_align(s_task_chip, LV_ALIGN_TOP_MID, 0, 78);
    s_task_lab = lv_label_create(s_task_chip);
    lv_obj_set_style_text_font(s_task_lab, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_task_lab, lv_color_make(250, 240, 214), 0);
    lv_obj_center(s_task_lab);

    s_orb_glow = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_orb_glow);
    lv_obj_set_size(s_orb_glow, 178, 178);
    lv_obj_set_style_radius(s_orb_glow, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_orb_glow, lv_color_make(36, 98, 124), 0);
    lv_obj_set_style_bg_opa(s_orb_glow, LV_OPA_COVER, 0);
    lv_obj_align(s_orb_glow, LV_ALIGN_CENTER, 0, ORB_CENTER_DY);
    lv_obj_set_clickable(s_orb_glow, false);

    s_orb_core = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_orb_core);
    lv_obj_set_size(s_orb_core, 142, 142);
    lv_obj_set_style_radius(s_orb_core, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_orb_core, lv_color_make(16, 48, 62), 0);
    lv_obj_set_style_bg_opa(s_orb_core, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_orb_core, lv_color_make(64, 210, 250), 0);
    lv_obj_set_style_border_width(s_orb_core, 4, 0);
    lv_obj_align(s_orb_core, LV_ALIGN_CENTER, 0, ORB_CENTER_DY);
    lv_obj_set_clickable(s_orb_core, false);

    s_orb_lab = lv_label_create(s_orb_core);
    lv_obj_set_style_text_font(s_orb_lab, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_orb_lab, lv_color_white(), 0);
    lv_obj_center(s_orb_lab);

    s_orb_tap = lv_button_create(ctx->scr);
    lv_obj_remove_style_all(s_orb_tap);
    lv_obj_set_size(s_orb_tap, 156, 156);
    lv_obj_set_style_radius(s_orb_tap, LV_RADIUS_CIRCLE, 0);
    lv_obj_align(s_orb_tap, LV_ALIGN_CENTER, 0, ORB_CENTER_DY);
    lv_obj_add_event_cb(s_orb_tap, on_orb_tap, LV_EVENT_PRESSED, NULL);
    app_set_hidden(s_orb_tap, 1);

    for (int i = 0; i < ORB_RUNE_COUNT; i++) {
        lv_obj_t *b = lv_button_create(ctx->scr);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, 64, 64);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(b, 2, 0);
        lv_obj_align(b, LV_ALIGN_CENTER, k_rune_pos[i][0], k_rune_pos[i][1]);
        lv_obj_set_ext_click_area(b, 6);
        lv_obj_t *lab = lv_label_create(b);
        lv_label_set_text(lab, k_rune_glyph[i]);
        lv_obj_set_style_text_font(lab, &lv_font_montserrat_20, 0);
        lv_obj_center(lab);
        lv_obj_add_event_cb(b, on_rune_tap, LV_EVENT_PRESSED, (void *)(intptr_t)i);
        s_rune_btn[i] = b;
        style_rune(i, 0);
        app_set_hidden(b, 1);
    }

    s_mode_btn = app_make_btn(ctx->scr, "Spieler", on_mode_btn, NULL);
    lv_obj_set_size(s_mode_btn, 118, 34);
    lv_obj_align(s_mode_btn, LV_ALIGN_TOP_MID, 0, 404);
    lv_obj_set_ext_click_area(s_mode_btn, 10);
    app_set_hidden(s_mode_btn, 1);

    /* Start-Menue */
    s_menu_box = lv_obj_create(s_layer);
    lv_obj_set_size(s_menu_box, 304, 212);
    lv_obj_align(s_menu_box, LV_ALIGN_TOP_MID, 0, 128);
    lv_obj_set_style_bg_color(s_menu_box, lv_color_make(16, 12, 24), 0);
    lv_obj_set_style_bg_opa(s_menu_box, LV_OPA_90, 0);
    lv_obj_set_style_radius(s_menu_box, 18, 0);
    lv_obj_set_style_border_color(s_menu_box, lv_color_make(210, 176, 98), 0);
    lv_obj_set_style_border_width(s_menu_box, 2, 0);
    lv_obj_set_scrollable(s_menu_box, false);
    lv_obj_set_clickable(s_menu_box, false);
    app_set_hidden(s_menu_box, 1);

    s_menu_title = lv_label_create(s_menu_box);
    lv_obj_set_style_text_font(s_menu_title, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_menu_title, lv_color_make(255, 224, 132), 0);
    lv_obj_align(s_menu_title, LV_ALIGN_TOP_MID, 0, 8);

    s_p_dec_btn = app_make_btn(ctx->scr, "-", on_players_step, (void *)(intptr_t)-1);
    lv_obj_set_size(s_p_dec_btn, 54, 44);
    lv_obj_align(s_p_dec_btn, LV_ALIGN_TOP_MID, -98, 202);
    lv_obj_set_ext_click_area(s_p_dec_btn, 6);
    app_set_hidden(s_p_dec_btn, 1);

    s_players_lab = lv_label_create(s_menu_box);
    lv_obj_set_style_text_font(s_players_lab, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_players_lab, lv_color_make(244, 236, 218), 0);
    lv_obj_align(s_players_lab, LV_ALIGN_TOP_MID, 0, 68);

    s_p_inc_btn = app_make_btn(ctx->scr, "+", on_players_step, (void *)(intptr_t)1);
    lv_obj_set_size(s_p_inc_btn, 54, 44);
    lv_obj_align(s_p_inc_btn, LV_ALIGN_TOP_MID, 98, 202);
    lv_obj_set_ext_click_area(s_p_inc_btn, 6);
    app_set_hidden(s_p_inc_btn, 1);

    s_start_btn = app_make_btn(ctx->scr, "START", on_start_btn, NULL);
    lv_obj_set_size(s_start_btn, 220, 48);
    lv_obj_align(s_start_btn, LV_ALIGN_TOP_MID, 0, 266);
    lv_obj_set_ext_click_area(s_start_btn, 8);
    app_set_hidden(s_start_btn, 1);

    /* Overlay */
    s_ov_box = lv_obj_create(s_layer);
    lv_obj_set_size(s_ov_box, 298, 174);
    lv_obj_align(s_ov_box, LV_ALIGN_TOP_MID, 0, 148);
    lv_obj_set_style_bg_color(s_ov_box, lv_color_make(16, 12, 22), 0);
    lv_obj_set_style_bg_opa(s_ov_box, LV_OPA_90, 0);
    lv_obj_set_style_radius(s_ov_box, 16, 0);
    lv_obj_set_style_border_color(s_ov_box, lv_color_make(240, 118, 96), 0);
    lv_obj_set_style_border_width(s_ov_box, 2, 0);
    lv_obj_set_scrollable(s_ov_box, false);
    lv_obj_set_clickable(s_ov_box, false);
    app_set_hidden(s_ov_box, 1);

    s_ov_title = lv_label_create(s_ov_box);
    lv_obj_set_style_text_font(s_ov_title, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_ov_title, lv_color_make(255, 224, 130), 0);
    lv_obj_align(s_ov_title, LV_ALIGN_TOP_MID, 0, 8);

    s_ov_body = lv_label_create(s_ov_box);
    lv_obj_set_width(s_ov_body, 268);
    lv_label_set_long_mode(s_ov_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_ov_body, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_ov_body, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_ov_body, lv_color_make(240, 232, 214), 0);
    lv_obj_align(s_ov_body, LV_ALIGN_TOP_MID, 0, 44);

    s_ov_btn = app_make_btn(ctx->scr, "WEITER", on_ov_btn, NULL);
    lv_obj_set_size(s_ov_btn, 210, 46);
    lv_obj_align(s_ov_btn, LV_ALIGN_TOP_MID, 0, 304);
    lv_obj_set_ext_click_area(s_ov_btn, 12);
    app_set_hidden(s_ov_btn, 1);
}

static void unstable_orb_enter(void) {
    s_active = 1;
    s_imu_ok = imu_qmi8658_init() ? 1 : 0;
    s_last_tick_ms = now_ms();
    s_pause_at_ms = 0;
    app_set_hidden(s_layer, 0);
    show_menu();
    if (!s_tm) s_tm = lv_timer_create(on_timer, 25, NULL);
    else lv_timer_resume(s_tm);
    ESP_LOGI(TAG, "Instabiler Kristall aktiv (IMU=%s)", s_imu_ok ? "OK" : "FEHLER");
}

static void unstable_orb_leave(void) {
    s_active = 0;
    if (s_tm) lv_timer_pause(s_tm);
    app_set_hidden(s_layer, 1);
    set_play_visible(0);
    set_menu_visible(0);
    set_overlay(0, "", "", "", 0);
}

static void unstable_orb_side_key(int dir) {
    if (!s_active) return;
    if (dir > 0) {
        if (s_state == ORB_ST_MENU) start_match();
        else if (s_state == ORB_ST_BOOM || s_state == ORB_ST_VICTORY) on_ov_btn(NULL);
        else on_orb_tap(NULL);
    }
}

const AppDesc k_unstable_orb_app = {
    .id = "unstable_orb",
    .title_de = "Instabiler Kristall",
    .title_en = "Unstable Orb",
    .subtitle_de = "Heisse Kartoffel (2-6)",
    .subtitle_en = "Hot Potato (2-6)",
    .accent = 0,
    .init = unstable_orb_init,
    .enter = unstable_orb_enter,
    .leave = unstable_orb_leave,
    .on_side_key = unstable_orb_side_key,
    .tick = NULL,
};
