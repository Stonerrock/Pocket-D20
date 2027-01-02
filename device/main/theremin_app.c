#include "theremin_app.h"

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

static const char *TAG = "theremin";
static const char *NVS_NS = "pocket_therem";

#define TH_CENTER_X      233.0f
#define TH_CENTER_DY     12
#define TH_CENTER_Y      (233.0f + (float)TH_CENTER_DY)
#define TH_ARENA_R       142.0f
#define TH_PITCH_SPAN_PX 118.0f
#define TH_VOL_SPAN_PX   112.0f

#define TH_BASE_HZ       261.6256f /* C4 */
#define TH_OCTAVES       2.0f      /* C4 .. C6 (24 Halbtone) */
#define TH_MAX_SEMI      24.0f
#define TH_BEND_SEMI     4.5f      /* Neigungs-Pitch-Bend links/rechts */

#define TH_ROUND_SEC     45.0f
#define TH_MAX_TIME_SEC  55.0f
#define TH_LOCK_TIME_S   0.72f
#define TH_WAVE_BARS     7
#define TH_PI_F          3.14159265f

typedef enum {
    TH_MODE_GAME = 0,
    TH_MODE_FREE = 1
} ThereminMode;

typedef enum {
    TH_FREE_GLISS = 0, /* Klassisches stufenloses Theremin (Touch + Neigung) */
    TH_FREE_PENTA = 1, /* D-Moll Pentatonik + Neigungs-Bend */
    TH_FREE_AIR   = 2, /* Reines Luft-Theremin per Neigung (ohne Touch noetig) */
    TH_FREE_COUNT = 3
} ThereminFreeStyle;

typedef enum {
    TH_ST_PLAY = 0,
    TH_ST_OVER = 1,
    TH_ST_TOP5 = 2
} ThereminState;

static const char *const k_note_names[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

/* D-Moll-Pentatonik innerhalb 2 Oktaven (Halbton-Abstaende ab C4) */
static const float k_penta_notes[] = {
    0.0f, 2.0f, 5.0f, 7.0f, 9.0f,
    12.0f, 14.0f, 17.0f, 19.0f, 21.0f, 24.0f
};
#define TH_PENTA_COUNT ((int)(sizeof(k_penta_notes) / sizeof(k_penta_notes[0])))

/* Spiel-Zieltoene: musikalische D-Moll/C-Dur-Noten im gut erreichbaren Bereich */
static const float k_target_semis[] = {
    2.0f, 4.0f, 5.0f, 7.0f, 9.0f, 11.0f,
    12.0f, 14.0f, 16.0f, 17.0f, 19.0f, 21.0f, 22.0f
};
#define TH_TARGET_SEMI_COUNT ((int)(sizeof(k_target_semis) / sizeof(k_target_semis[0])))

/* App-Zustand */
static int s_active = 0;
static ThereminMode s_mode = TH_MODE_GAME;
static ThereminFreeStyle s_free_style = TH_FREE_GLISS;
static ThereminState s_state = TH_ST_PLAY;
static AppSynthWave s_wave = APP_SYNTH_WAVE_CLASSIC;

static int s_imu_ok = 0;
static ImuTiltZero s_zero;
static float s_tilt_gx = 0.0f;
static float s_tilt_gy = 0.0f;

/* Touch-Zustand */
static int s_touch_down = 0;
static float s_touch_x = 0.0f; /* Relativ zum Arena-Zentrum */
static float s_touch_y = 0.0f;

/* Aktueller Synth-Zustand */
static int s_playing = 0;
static float s_cur_semi = 12.0f;
static float s_cur_freq = 523.25f;
static float s_cur_amp = 0.0f;
static float s_cur_timbre = 0.35f;
static float s_cur_vib = 0.15f;
static float s_disp_x = 0.0f;
static float s_disp_y = 0.0f;

/* Spiel-Zustand (Resonanz-Jagd) */
static int s_round_started = 0;
static uint32_t s_score = 0;
static uint32_t s_best = 0;
static int s_caught = 0;
static int s_combo = 1;
static int s_max_combo = 1;
static float s_time_left = TH_ROUND_SEC;

static float s_tgt_semi = 12.0f;
static float s_tgt_base_semi = 12.0f;
static float s_tgt_vol = 0.65f; /* 0.28 .. 0.90 */
static float s_tgt_base_vol = 0.65f;
static float s_tgt_tol_semi = 1.65f;
static float s_tgt_tol_vol = 0.28f;
static float s_tgt_drift_amp = 0.0f;
static float s_tgt_drift_spd = 0.0f;
static float s_tgt_drift_ph = 0.0f;
static int s_tgt_tilt_bonus = 0; /* 1 = Violetter Neigungs-Bonus-Orb (2x bei Tilt) */
static float s_tgt_age = 0.0f;
static float s_lock_prog = 0.0f;
static float s_flash_s = 0.0f;

static HsTable s_hs;
static int s_hs_submitted = 0;

static uint32_t s_last_tick_ms = 0;
static uint32_t s_last_act_ms = 0;
static uint32_t s_last_hud_ms = 0;
static int s_last_lang = -1;
static float s_anim_phase = 0.0f;

/* LVGL-Objekte */
static lv_obj_t *s_layer;
static lv_obj_t *s_arena;
static lv_obj_t *s_hud_lab;
static lv_obj_t *s_sub_lab;
static lv_obj_t *s_wave_bar[TH_WAVE_BARS];
static lv_obj_t *s_charge_bg;
static lv_obj_t *s_charge_fill;

static lv_obj_t *s_tgt_ring;
static lv_obj_t *s_tgt_core;
static lv_obj_t *s_tgt_lab;
static lv_obj_t *s_touch_ghost;
static lv_obj_t *s_cur_halo;
static lv_obj_t *s_cur_dot;

static lv_obj_t *s_arena_hit;
static lv_obj_t *s_mode_btn;
static lv_obj_t *s_wave_btn;
static lv_obj_t *s_right_btn;

static lv_obj_t *s_overlay_box;
static lv_obj_t *s_overlay_title;
static lv_obj_t *s_overlay_body;
static lv_obj_t *s_overlay_btn;
static lv_timer_t *s_tm;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float semi_to_hz(float semi) {
    return TH_BASE_HZ * powf(2.0f, semi / 12.0f);
}

static float semi_to_x(float semi) {
    float norm = (semi / TH_MAX_SEMI) * 2.0f - 1.0f;
    return clampf(norm, -1.0f, 1.0f) * TH_PITCH_SPAN_PX;
}

static float vol_to_y(float vol) {
    /* vol 1.0 -> oben (-TH_VOL_SPAN_PX * 0.72), vol 0.20 -> unten (+TH_VOL_SPAN_PX * 0.72) */
    float norm = (0.60f - vol) / 0.40f;
    return clampf(norm, -0.82f, 0.82f) * TH_VOL_SPAN_PX;
}

static void clamp_inside_arena(float *x, float *y, float max_r) {
    float r = sqrtf((*x) * (*x) + (*y) * (*y));
    if (r > max_r && r > 0.001f) {
        float s = max_r / r;
        *x *= s;
        *y *= s;
    }
}

static void format_note(float semi, char *out, size_t len) {
    int nearest = (int)lroundf(semi);
    int oct = 4 + (nearest / 12);
    int idx = nearest % 12;
    if (idx < 0) {
        idx += 12;
        oct--;
    }
    snprintf(out, len, "%s%d", k_note_names[idx], oct);
}

static const char *wave_label(AppSynthWave w) {
    switch (w) {
    case APP_SYNTH_WAVE_CRYSTAL: return app_tr("Krist.", "Cryst.");
    case APP_SYNTH_WAVE_ORGAN:   return app_tr("Orgel", "Organ");
    case APP_SYNTH_WAVE_SYNTH:   return "Synth";
    case APP_SYNTH_WAVE_CLASSIC:
    default:                     return "Aether";
    }
}

static const char *free_style_label(ThereminFreeStyle st) {
    switch (st) {
    case TH_FREE_PENTA: return "Penta";
    case TH_FREE_AIR:   return app_tr("Luft", "Air");
    case TH_FREE_GLISS:
    default:            return "Gliss";
    }
}

static void nvs_load(void) {
    s_best = 0;
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        uint32_t v = 0;
        if (nvs_get_u32(h, "best", &v) == ESP_OK) s_best = v;
        uint8_t w = 0;
        if (nvs_get_u8(h, "wave", &w) == ESP_OK && w < APP_SYNTH_WAVE_COUNT) {
            s_wave = (AppSynthWave)w;
        }
        nvs_close(h);
    }
    hs_load(NVS_NS, &s_hs);
}

static void nvs_save(void) {
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        (void)nvs_set_u32(h, "best", s_best);
        (void)nvs_set_u8(h, "wave", (uint8_t)s_wave);
        (void)nvs_commit(h);
        nvs_close(h);
    }
}

static void calibrate_zero(void) {
    if (s_imu_ok) {
        (void)imu_tilt_zero_capture(&s_zero);
    }
}

static float snap_to_penta(float semi) {
    float best = k_penta_notes[0];
    float best_d = fabsf(semi - best);
    for (int i = 1; i < TH_PENTA_COUNT; i++) {
        float d = fabsf(semi - k_penta_notes[i]);
        if (d < best_d) {
            best_d = d;
            best = k_penta_notes[i];
        }
    }
    return best;
}

static void position_target_visuals(void) {
    if (s_mode != TH_MODE_GAME || s_state != TH_ST_PLAY) {
        app_set_hidden(s_tgt_ring, 1);
        app_set_hidden(s_tgt_core, 1);
        app_set_hidden(s_tgt_lab, 1);
        return;
    }

    float tx = semi_to_x(s_tgt_semi);
    float ty = vol_to_y(s_tgt_vol);
    clamp_inside_arena(&tx, &ty, TH_ARENA_R - 32.0f);

    int ring_d = (int)lroundf(44.0f + s_tgt_tol_semi * 8.0f);
    if (ring_d < 46) ring_d = 46;
    if (ring_d > 68) ring_d = 68;
    lv_obj_set_size(s_tgt_ring, ring_d, ring_d);
    lv_obj_align(s_tgt_ring, LV_ALIGN_CENTER,
                 (int)lroundf(tx), (int)lroundf(ty) + TH_CENTER_DY);

    int core_d = 12 + (int)lroundf(s_lock_prog * (float)(ring_d - 16));
    lv_obj_set_size(s_tgt_core, core_d, core_d);
    lv_obj_align(s_tgt_core, LV_ALIGN_CENTER,
                 (int)lroundf(tx), (int)lroundf(ty) + TH_CENTER_DY);

    lv_color_t ring_col;
    lv_color_t core_col;
    if (s_lock_prog > 0.05f) {
        ring_col = lv_color_make(110, 255, 178);
        core_col = lv_color_make(84, 238, 156);
    } else if (s_tgt_tilt_bonus) {
        ring_col = lv_color_make(222, 126, 255);
        core_col = lv_color_make(166, 78, 224);
    } else {
        ring_col = lv_color_make(255, 214, 102);
        core_col = lv_color_make(210, 152, 54);
    }
    lv_obj_set_style_border_color(s_tgt_ring, ring_col, 0);
    lv_obj_set_style_bg_color(s_tgt_core, core_col, 0);
    lv_obj_set_style_bg_opa(s_tgt_core,
                            (s_lock_prog > 0.05f) ? LV_OPA_70 : LV_OPA_30, 0);

    char nbuf[12];
    char lbuf[16];
    format_note(s_tgt_semi, nbuf, sizeof(nbuf));
    if (s_tgt_tilt_bonus) {
        snprintf(lbuf, sizeof(lbuf), "%s ~", nbuf);
    } else {
        snprintf(lbuf, sizeof(lbuf), "%s", nbuf);
    }
    lv_label_set_text(s_tgt_lab, lbuf);
    lv_obj_align(s_tgt_lab, LV_ALIGN_CENTER,
                 (int)lroundf(tx), (int)lroundf(ty) + TH_CENTER_DY - ring_d / 2 - 11);

    app_set_hidden(s_tgt_ring, 0);
    app_set_hidden(s_tgt_core, 0);
    app_set_hidden(s_tgt_lab, 0);
}

static void spawn_next_target(int play_cue) {
    float prev_semi = s_tgt_base_semi;
    float chosen = k_target_semis[esp_random() % TH_TARGET_SEMI_COUNT];
    for (int tries = 0; tries < 8; tries++) {
        float cand = k_target_semis[esp_random() % TH_TARGET_SEMI_COUNT];
        if (fabsf(cand - prev_semi) >= 3.0f) {
            chosen = cand;
            break;
        }
    }

    s_tgt_base_semi = chosen;
    s_tgt_semi = chosen;

    /* Lautstaerke-Ziel im angenehmen mittleren bis oberen Bereich (0.40 .. 0.86) */
    float rv = (float)(esp_random() % 1000u) / 1000.0f;
    s_tgt_base_vol = 0.42f + rv * 0.44f;
    s_tgt_vol = s_tgt_base_vol;

    /* Schwierigkeit skaliert sanft mit gefangenen Toenen */
    int lvl = s_caught / 3;
    s_tgt_tol_semi = clampf(1.85f - (float)lvl * 0.10f, 1.05f, 1.85f);
    s_tgt_tol_vol = clampf(0.32f - (float)lvl * 0.015f, 0.20f, 0.32f);

    if (s_caught >= 4) {
        /* Sanfte schwebende Ziel-Orbs fuer echtes Theremin-Glissando */
        s_tgt_drift_amp = clampf(0.9f + (float)(s_caught - 4) * 0.16f, 0.9f, 2.6f);
        s_tgt_drift_spd = clampf(0.9f + (float)(s_caught - 4) * 0.08f, 0.9f, 2.0f);
        s_tgt_drift_ph = (float)(esp_random() % 628u) * 0.01f;
    } else {
        s_tgt_drift_amp = 0.0f;
        s_tgt_drift_spd = 0.0f;
        s_tgt_drift_ph = 0.0f;
    }

    /* Ab 3 gefangenen Toenen tauchen regelmaessig violette Neigungs-Bonus-Orbs (2x) auf */
    s_tgt_tilt_bonus = (s_caught >= 3 && ((s_caught % 3) == 0)) ? 1 : 0;

    s_tgt_age = 0.0f;
    s_lock_prog = 0.0f;
    position_target_visuals();

    if (play_cue && s_active && s_mode == TH_MODE_GAME && s_state == TH_ST_PLAY) {
        app_audio_synth_play_cue(semi_to_hz(s_tgt_semi), 340, 0.28f);
    }
}

static void render_buttons(void) {
    s_last_lang = app_lang_is_en();
    app_set_btn_text(s_mode_btn,
                     (s_mode == TH_MODE_GAME) ? app_tr("Spiel", "Game")
                                              : app_tr("Frei", "Free"));
    app_style_btn(s_mode_btn, (s_mode == TH_MODE_GAME) ? 1 : 0);

    app_set_btn_text(s_wave_btn, wave_label(s_wave));
    app_style_btn(s_wave_btn, 0);

    if (s_mode == TH_MODE_GAME) {
        app_set_btn_text(s_right_btn, "Top 5");
        app_style_btn(s_right_btn, 0);
    } else {
        app_set_btn_text(s_right_btn, free_style_label(s_free_style));
        app_style_btn(s_right_btn, (s_free_style == TH_FREE_AIR) ? 1 : 0);
    }
}

static void render_hud(void) {
    char hbuf[56];
    char sbuf[72];

    if (s_mode == TH_MODE_GAME) {
        int sec = (int)ceilf(s_time_left);
        if (sec < 0) sec = 0;
        snprintf(hbuf, sizeof(hbuf),
                 app_tr("Pkt: %lu | x%d | %ds", "Pts: %lu | x%d | %ds"),
                 (unsigned long)s_score, s_combo, sec);
        lv_label_set_text(s_hud_lab, hbuf);
        lv_obj_set_style_text_color(
            s_hud_lab,
            (s_time_left <= 10.0f && s_round_started) ? lv_color_make(255, 118, 108)
                                                      : lv_color_make(255, 224, 132),
            0);

        char tnote[12];
        format_note(s_tgt_semi, tnote, sizeof(tnote));
        int thz = (int)lroundf(semi_to_hz(s_tgt_semi));
        if (s_playing) {
            char pnote[12];
            format_note(s_cur_semi, pnote, sizeof(pnote));
            if (s_tgt_tilt_bonus) {
                snprintf(sbuf, sizeof(sbuf),
                         app_tr("Ziel: %s (2x Neig.) | Du: %s",
                                "Target: %s (2x Tilt) | You: %s"),
                         tnote, pnote);
            } else {
                snprintf(sbuf, sizeof(sbuf),
                         app_tr("Ziel: %s %dHz | Du: %s",
                                "Target: %s %dHz | You: %s"),
                         tnote, thz, pnote);
            }
        } else if (!s_round_started) {
            snprintf(sbuf, sizeof(sbuf),
                     app_tr("Tippe & neige zum Ziel %s (%dHz)",
                            "Touch & tilt to hit %s (%dHz)"),
                     tnote, thz);
        } else {
            snprintf(sbuf, sizeof(sbuf),
                     app_tr("Ziel: %s (%d Hz) | Best: %lu",
                            "Target: %s (%d Hz) | Best: %lu"),
                     tnote, thz, (unsigned long)s_best);
        }
        lv_label_set_text(s_sub_lab, sbuf);
        lv_obj_set_style_text_color(
            s_sub_lab,
            s_tgt_tilt_bonus ? lv_color_make(226, 152, 255) : lv_color_make(166, 220, 244),
            0);
    } else {
        if (s_playing) {
            char pnote[12];
            format_note(s_cur_semi, pnote, sizeof(pnote));
            int hz = (int)lroundf(s_cur_freq);
            int vol_pct = (int)lroundf(s_cur_amp * 100.0f);
            snprintf(hbuf, sizeof(hbuf), "%s  %d Hz | %d%%", pnote, hz, vol_pct);
        } else {
            snprintf(hbuf, sizeof(hbuf),
                     app_tr("Freies Spiel | %s", "Free Play | %s"),
                     wave_label(s_wave));
        }
        lv_label_set_text(s_hud_lab, hbuf);
        lv_obj_set_style_text_color(s_hud_lab, lv_color_make(134, 242, 255), 0);

        if (s_free_style == TH_FREE_AIR) {
            snprintf(sbuf, sizeof(sbuf), "%s",
                     app_tr("Neigen: Ton & Laut | Touch: Vibrato",
                            "Tilt: Pitch & Vol | Touch: Vibrato"));
        } else if (s_free_style == TH_FREE_PENTA) {
            snprintf(sbuf, sizeof(sbuf), "%s",
                     app_tr("Pentatonik | Neigen: Bend & Klang",
                            "Pentatonic | Tilt: Bend & Timbre"));
        } else {
            snprintf(sbuf, sizeof(sbuf), "%s",
                     app_tr("Touch: Ton/Laut | Neig.: Bend/Klang",
                            "Touch: Pitch/Vol | Tilt: Bend/Tone"));
        }
        lv_label_set_text(s_sub_lab, sbuf);
        lv_obj_set_style_text_color(s_sub_lab, lv_color_make(188, 178, 224), 0);
    }
}

static void show_overlay(int show, const char *title, const char *body,
                         const char *btn_txt, int accent) {
    app_set_hidden(s_overlay_box, !show);
    app_set_hidden(s_overlay_btn, !show);
    app_set_hidden(s_arena_hit, show);
    app_set_hidden(s_mode_btn, show);
    app_set_hidden(s_wave_btn, show);
    app_set_hidden(s_right_btn, show);

    if (show) {
        s_touch_down = 0;
        s_playing = 0;
        app_audio_synth_stop();
        lv_label_set_text(s_overlay_title, title ? title : "");
        lv_label_set_text(s_overlay_body, body ? body : "");
        app_set_btn_text(s_overlay_btn, btn_txt ? btn_txt : "OK");
        app_style_btn(s_overlay_btn, accent);
        lv_obj_move_foreground(s_overlay_box);
        lv_obj_move_foreground(s_overlay_btn);
    }
}

static void start_game_run(void) {
    s_state = TH_ST_PLAY;
    s_round_started = 0;
    s_score = 0;
    s_caught = 0;
    s_combo = 1;
    s_max_combo = 1;
    s_time_left = TH_ROUND_SEC;
    s_lock_prog = 0.0f;
    s_flash_s = 0.0f;
    s_hs_submitted = 0;
    s_touch_down = 0;
    s_playing = 0;
    app_audio_synth_stop();
    calibrate_zero();

    show_overlay(0, NULL, NULL, NULL, 0);
    app_set_hidden(s_charge_bg, 0);
    app_set_hidden(s_charge_fill, 0);
    lv_obj_set_width(s_charge_fill, 0);
    spawn_next_target(1);
    render_buttons();
    render_hud();
    s_last_tick_ms = now_ms();
}

static void open_top5(void) {
    s_state = TH_ST_TOP5;
    char body[220];
    hs_format_lines(&s_hs, body, sizeof(body), app_tr(" P", " pts"));
    show_overlay(1, app_tr("TOP 5 THEREMIN", "TOP 5 THEREMIN"),
                 body, app_tr("WEITER", "CONTINUE"), 1);
}

static void show_game_over_overlay(void) {
    char body[180];
    snprintf(body, sizeof(body),
             app_tr("Punkte: %lu\nToene: %d | Max-Combo: x%d\nBestwert: %lu",
                    "Score: %lu\nNotes: %d | Max Combo: x%d\nBest: %lu"),
             (unsigned long)s_score, s_caught, s_max_combo, (unsigned long)s_best);
    show_overlay(1, app_tr("ZEIT ABGELAUFEN", "TIME UP"),
                 body, app_tr("NOCHMAL", "AGAIN"), 1);
}

static void on_hs_done(const char *name4, void *ud) {
    (void)ud;
    if (!s_active) return;
    if (name4 && name4[0]) {
        hs_insert(&s_hs, name4, s_score, (uint16_t)s_caught);
        hs_save(NVS_NS, &s_hs);
    }
    show_game_over_overlay();
}

static void finish_game_run(void) {
    s_state = TH_ST_OVER;
    s_touch_down = 0;
    s_playing = 0;
    app_audio_synth_stop();

    if (s_score > s_best) {
        s_best = s_score;
        nvs_save();
    }
    app_audio_play((s_caught >= 5) ? APP_SFX_LEVEL_UP : APP_SFX_GAME_OVER);

    if (!s_hs_submitted && s_score > 0 && hs_qualifies(&s_hs, s_score)) {
        s_hs_submitted = 1;
        char sub[64];
        snprintf(sub, sizeof(sub), app_tr("Punkte: %lu", "Score: %lu"), (unsigned long)s_score);
        show_overlay(0, NULL, NULL, NULL, 0);
        app_set_hidden(s_arena_hit, 1);
        app_set_hidden(s_mode_btn, 1);
        app_set_hidden(s_wave_btn, 1);
        app_set_hidden(s_right_btn, 1);
        hs_picker_open(app_tr("NEUER HIGHSCORE!", "NEW HIGH SCORE!"),
                       sub, on_hs_done, NULL);
    } else {
        show_game_over_overlay();
    }
}

static void update_ether_visuals(void) {
    /* Plasma-Cursor */
    if (s_playing && s_state == TH_ST_PLAY) {
        float px = s_disp_x;
        float py = s_disp_y;
        clamp_inside_arena(&px, &py, TH_ARENA_R - 18.0f);

        int halo_d = 26 + (int)lroundf(s_cur_amp * 24.0f);
        lv_obj_set_size(s_cur_halo, halo_d, halo_d);
        lv_obj_align(s_cur_halo, LV_ALIGN_CENTER,
                     (int)lroundf(px), (int)lroundf(py) + TH_CENTER_DY);
        lv_obj_align(s_cur_dot, LV_ALIGN_CENTER,
                     (int)lroundf(px), (int)lroundf(py) + TH_CENTER_DY);

        /* Farbverlauf je nach Neigungs-Klangfarbe (Cyan -> Gold -> Magenta) */
        int cr = 56 + (int)lroundf(s_cur_timbre * 192.0f);
        int cg = 236 - (int)lroundf(s_cur_timbre * 96.0f);
        int cb = 255 - (int)lroundf(s_cur_timbre * 32.0f);
        if (s_lock_prog > 0.05f && s_mode == TH_MODE_GAME) {
            cr = 120; cg = 255; cb = 180;
        }
        lv_color_t col = lv_color_make((uint8_t)cr, (uint8_t)cg, (uint8_t)cb);
        lv_obj_set_style_border_color(s_cur_halo, col, 0);
        lv_obj_set_style_bg_color(s_cur_halo, col, 0);
        lv_obj_set_style_bg_opa(s_cur_halo,
                                (lv_opa_t)(38 + (int)lroundf(s_cur_amp * 52.0f)), 0);
        lv_obj_set_style_bg_color(s_cur_dot, col, 0);

        app_set_hidden(s_cur_halo, 0);
        app_set_hidden(s_cur_dot, 0);

        /* Zeige Touch-Geisterpunkt, wenn Neigung den Ton merklich verbiegt */
        if (s_touch_down && fabsf(px - s_touch_x) > 8.0f && s_free_style != TH_FREE_AIR) {
            float gx = s_touch_x;
            float gy = s_touch_y;
            clamp_inside_arena(&gx, &gy, TH_ARENA_R - 14.0f);
            lv_obj_align(s_touch_ghost, LV_ALIGN_CENTER,
                         (int)lroundf(gx), (int)lroundf(gy) + TH_CENTER_DY);
            app_set_hidden(s_touch_ghost, 0);
        } else {
            app_set_hidden(s_touch_ghost, 1);
        }
    } else {
        app_set_hidden(s_cur_halo, 1);
        app_set_hidden(s_cur_dot, 1);
        app_set_hidden(s_touch_ghost, 1);
    }

    /* Animierte Aether-Wellenbalken in der Arena-Mitte */
    float energy = s_playing ? clampf(s_cur_amp, 0.15f, 1.0f) : 0.08f;
    float freq_spd = 0.6f + (s_cur_semi / TH_MAX_SEMI) * 1.8f;
    for (int i = 0; i < TH_WAVE_BARS; i++) {
        float w = 0.5f + 0.5f * sinf(s_anim_phase * freq_spd + (float)i * 0.85f);
        float center_w = 1.0f - fabsf((float)i - 3.0f) * 0.16f;
        int h = 6 + (int)lroundf(energy * center_w * (22.0f + 56.0f * w));
        if (h < 6) h = 6;
        if (h > 88) h = 88;
        lv_obj_set_height(s_wave_bar[i], h);
        lv_color_t bcol = s_playing
            ? lv_color_make((uint8_t)(44 + (int)(s_cur_timbre * 140.0f)),
                            (uint8_t)(164 - (int)(s_cur_timbre * 44.0f)),
                            (uint8_t)(214))
            : lv_color_make(36, 46, 76);
        lv_obj_set_style_bg_color(s_wave_bar[i], bcol, 0);
    }

    /* Arena-Rahmen pulsiert beim Treffer oder beim Spielen */
    if (s_flash_s > 0.0f) {
        lv_obj_set_style_border_color(s_arena, lv_color_make(122, 255, 186), 0);
    } else if (s_playing) {
        int r = 92 + (int)lroundf(s_cur_timbre * 148.0f);
        int g = 196 - (int)lroundf(s_cur_timbre * 50.0f);
        int b = 232;
        lv_obj_set_style_border_color(s_arena, lv_color_make((uint8_t)r, (uint8_t)g, (uint8_t)b), 0);
    } else {
        lv_obj_set_style_border_color(s_arena, lv_color_make(118, 96, 174), 0);
    }

    /* Resonanz-Ladebalken im Spiel-Modus */
    if (s_mode == TH_MODE_GAME && s_state == TH_ST_PLAY) {
        int fw = (int)lroundf(clampf(s_lock_prog, 0.0f, 1.0f) * 148.0f);
        lv_obj_set_width(s_charge_fill, fw);
    }
}

/* ============================================================================
 * TOUCH- & BUTTON-CALLBACKS
 * ========================================================================== */

static void on_arena_touch(lv_event_t *e) {
    if (!s_active || s_state != TH_ST_PLAY || app_host_is_paused()) {
        return;
    }
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_touch_down = 0;
        return;
    }
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) {
        lv_indev_t *indev = lv_indev_active();
        if (!indev) return;
        lv_point_t pt;
        lv_indev_get_point(indev, &pt);
        float dx = (float)pt.x - TH_CENTER_X;
        float dy = (float)pt.y - TH_CENTER_Y;
        clamp_inside_arena(&dx, &dy, TH_ARENA_R - 8.0f);
        s_touch_x = dx;
        s_touch_y = dy;
        s_touch_down = 1;
        if (s_mode == TH_MODE_GAME && !s_round_started) {
            s_round_started = 1;
        }
        app_host_notify_activity();
    }
}

static void on_mode_btn(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != TH_ST_PLAY) return;
    app_audio_synth_stop();
    app_audio_play(APP_SFX_CLICK);
    s_touch_down = 0;
    s_playing = 0;

    if (s_mode == TH_MODE_GAME) {
        s_mode = TH_MODE_FREE;
        app_set_hidden(s_tgt_ring, 1);
        app_set_hidden(s_tgt_core, 1);
        app_set_hidden(s_tgt_lab, 1);
        app_set_hidden(s_charge_bg, 1);
        app_set_hidden(s_charge_fill, 1);
        calibrate_zero();
        render_buttons();
        render_hud();
    } else {
        s_mode = TH_MODE_GAME;
        start_game_run();
    }
}

static void on_wave_btn(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != TH_ST_PLAY) return;
    s_wave = (AppSynthWave)(((int)s_wave + 1) % APP_SYNTH_WAVE_COUNT);
    nvs_save();
    app_audio_play(APP_SFX_CLICK);
    render_buttons();
    render_hud();
}

static void on_right_btn(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != TH_ST_PLAY) return;
    app_audio_play(APP_SFX_CLICK);
    if (s_mode == TH_MODE_GAME) {
        open_top5();
    } else {
        s_free_style = (ThereminFreeStyle)(((int)s_free_style + 1) % TH_FREE_COUNT);
        s_touch_down = 0;
        s_playing = 0;
        app_audio_synth_stop();
        calibrate_zero();
        render_buttons();
        render_hud();
    }
}

static void on_overlay_btn(lv_event_t *e) {
    (void)e;
    if (!s_active) return;
    app_audio_play(APP_SFX_CLICK);
    if (s_state == TH_ST_TOP5) {
        s_state = TH_ST_PLAY;
        show_overlay(0, NULL, NULL, NULL, 0);
        position_target_visuals();
        render_buttons();
        render_hud();
        s_last_tick_ms = now_ms();
    } else {
        start_game_run();
    }
}

/* ============================================================================
 * 40-HZ ECHTZEIT-LOOP (SYNTH + IMU + SPIELLOGIK + VISUALS)
 * ========================================================================== */

static void on_timer(lv_timer_t *t) {
    (void)t;
    if (!s_active) return;

    uint32_t now = now_ms();
    float dt = (float)(now - s_last_tick_ms) * 0.001f;
    if (dt < 0.005f) dt = 0.005f;
    if (dt > 0.10f) dt = 0.10f;
    s_last_tick_ms = now;

    if (app_host_is_paused() || hs_picker_is_open() || s_state != TH_ST_PLAY) {
        if (s_playing) {
            s_playing = 0;
            app_audio_synth_stop();
        }
        return;
    }

    /* IMU-Neigung lesen & sanft glaetten */
    if (s_imu_ok) {
        float gx = 0.0f, gy = 0.0f;
        if (imu_tilt_read(&s_zero, &gx, &gy)) {
            s_tilt_gx += (clampf(gx, -1.0f, 1.0f) - s_tilt_gx) * 0.30f;
            s_tilt_gy += (clampf(gy, -1.0f, 1.0f) - s_tilt_gy) * 0.30f;
        }
    }

    /* Deadzone fuer ruhiges Halten */
    float dz_gx = (fabsf(s_tilt_gx) < 0.035f) ? 0.0f : s_tilt_gx;
    float dz_gy = (fabsf(s_tilt_gy) < 0.035f) ? 0.0f : s_tilt_gy;

    /* Tonhoehe, Lautstaerke, Klangfarbe & Vibrato aus Touch + Neigung berechnen */
    if (s_mode == TH_MODE_FREE && s_free_style == TH_FREE_AIR) {
        /* Reines Luft-Theremin: Neigung links/rechts = Tonhoehe, vor/zurueck = Lautstaerke */
        float norm_x = clampf(s_tilt_gx / 0.62f, -1.0f, 1.0f);
        float semi = (norm_x + 1.0f) * 12.0f;
        /* Nach hinten kippen (gy > 0.28) = Stille; waagerecht..vorne = schwillt bis 100% an */
        float vol = clampf((0.30f - s_tilt_gy) / 0.72f, 0.0f, 1.0f);
        float timbre = 0.32f;
        float vib = 0.20f;
        if (s_touch_down) {
            timbre = clampf(0.5f + s_touch_x / (TH_PITCH_SPAN_PX * 2.0f), 0.05f, 1.0f);
            vib = clampf(0.5f - s_touch_y / (TH_VOL_SPAN_PX * 2.0f), 0.05f, 1.0f);
        }
        s_cur_semi = clampf(semi, 0.0f, TH_MAX_SEMI);
        s_cur_freq = semi_to_hz(s_cur_semi);
        s_cur_amp = vol;
        s_cur_timbre = timbre;
        s_cur_vib = vib;
        s_playing = (vol > 0.04f) ? 1 : 0;
        s_disp_x = semi_to_x(s_cur_semi);
        s_disp_y = vol_to_y(clampf(vol, 0.20f, 1.0f));
    } else {
        /* Dual-Steuerung (Touch + Neigung) fuer Spiel-Modus & Freies Spiel */
        if (s_touch_down) {
            float norm_x = clampf(s_touch_x / TH_PITCH_SPAN_PX, -1.0f, 1.0f);
            float base_semi = (norm_x + 1.0f) * 12.0f;
            if (s_mode == TH_MODE_FREE && s_free_style == TH_FREE_PENTA) {
                base_semi = snap_to_penta(base_semi);
            }
            float bend = clampf(dz_gx / 0.55f, -1.0f, 1.0f) * TH_BEND_SEMI;
            float semi = clampf(base_semi + bend, 0.0f, TH_MAX_SEMI);

            float norm_y = clampf(s_touch_y / TH_VOL_SPAN_PX, -1.0f, 1.0f);
            float vol = clampf(0.60f - 0.40f * norm_y, 0.20f, 1.0f);

            /* Neigen nach vorne oeffnet Obertoene, nach hinten vertieft Theremin-Vibrato */
            float timbre = clampf(0.38f - dz_gy * 0.85f, 0.05f, 1.0f);
            float vib = clampf(0.16f + fmaxf(0.0f, dz_gy) * 1.15f + fabsf(dz_gx) * 0.35f, 0.08f, 1.0f);

            s_cur_semi = semi;
            s_cur_freq = semi_to_hz(semi);
            s_cur_amp = vol;
            s_cur_timbre = timbre;
            s_cur_vib = vib;
            s_playing = 1;
            s_disp_x = semi_to_x(semi);
            s_disp_y = vol_to_y(vol);
        } else {
            s_playing = 0;
            s_cur_amp = 0.0f;
        }
    }

    if (s_playing) {
        app_audio_synth_set(1, s_cur_freq, s_cur_amp, s_cur_timbre, s_cur_vib, s_wave);
    } else {
        app_audio_synth_set(0, s_cur_freq, 0.0f, s_cur_timbre, s_cur_vib, s_wave);
    }

    /* Spiel-Logik (Resonanz-Jagd) */
    if (s_mode == TH_MODE_GAME) {
        if (s_flash_s > 0.0f) {
            s_flash_s -= dt;
            if (s_flash_s < 0.0f) s_flash_s = 0.0f;
        }

        /* Schwebender Ziel-Orb ab Level 4+ */
        if (s_tgt_drift_amp > 0.01f && s_round_started) {
            s_tgt_drift_ph += dt * s_tgt_drift_spd;
            s_tgt_semi = clampf(s_tgt_base_semi + sinf(s_tgt_drift_ph) * s_tgt_drift_amp,
                                1.5f, TH_MAX_SEMI - 1.5f);
            s_tgt_vol = clampf(s_tgt_base_vol + cosf(s_tgt_drift_ph * 0.7f) * 0.08f,
                               0.36f, 0.88f);
        }

        if (s_round_started) {
            s_tgt_age += dt;
            s_time_left -= dt;
            if (s_time_left <= 0.0f) {
                s_time_left = 0.0f;
                render_hud();
                finish_game_run();
                return;
            }
        }

        /* Pruefen, ob Spieler im Ziel-Ton & Lautstaerke-Fenster liegt */
        int on_target = 0;
        float prec_factor = 1.0f;
        if (s_playing) {
            float d_semi = fabsf(s_cur_semi - s_tgt_semi);
            float d_vol = fabsf(s_cur_amp - s_tgt_vol);
            if (d_semi <= s_tgt_tol_semi && d_vol <= s_tgt_tol_vol) {
                on_target = 1;
                /* Genau in der Mitte laedt 35% schneller! */
                float norm_err = (d_semi / s_tgt_tol_semi) * 0.7f + (d_vol / s_tgt_tol_vol) * 0.3f;
                prec_factor = 1.35f - clampf(norm_err, 0.0f, 1.0f) * 0.45f;
            }
        }

        if (on_target) {
            s_lock_prog += (dt / TH_LOCK_TIME_S) * prec_factor;
            if (s_lock_prog >= 1.0f) {
                /* TREFFER / RESONANZ GESPERRT! */
                s_caught++;
                int speed_bonus = (int)lroundf(clampf(4.5f - s_tgt_age, 0.0f, 4.5f) * 18.0f);
                int prec_bonus = (fabsf(s_cur_semi - s_tgt_semi) < 0.45f) ? 45 : 0;
                uint32_t pts = (uint32_t)((100 + speed_bonus + prec_bonus) * s_combo);
                if (s_tgt_tilt_bonus && (fabsf(s_tilt_gx) > 0.14f || fabsf(s_tilt_gy) > 0.14f)) {
                    pts *= 2u;
                }
                s_score += pts;
                if (s_score > s_best) {
                    s_best = s_score;
                    nvs_save();
                }
                if (s_combo < 5) s_combo++;
                if (s_combo > s_max_combo) s_max_combo = s_combo;

                float time_add = clampf(2.4f - (float)s_caught * 0.05f, 1.1f, 2.4f);
                s_time_left = clampf(s_time_left + time_add, 0.0f, TH_MAX_TIME_SEC);
                s_flash_s = 0.28f;

                app_audio_play(APP_SFX_THEREMIN_LOCK);
                spawn_next_target(1);
                render_hud();
                s_last_hud_ms = now;
            }
        } else {
            if (s_lock_prog > 0.0f) {
                s_lock_prog -= dt * 0.90f;
                if (s_lock_prog < 0.0f) s_lock_prog = 0.0f;
            }
            /* Wenn ein Ziel lange (> 7s) verfehlt wird, faellt die Combo sanft auf x1 */
            if (s_round_started && s_tgt_age > 7.5f && s_combo > 1) {
                s_combo = 1;
            }
        }
        position_target_visuals();
    }

    s_anim_phase += dt * (s_playing ? 9.5f : 2.8f);
    if (s_anim_phase > 628.0f) s_anim_phase -= 628.0f;

    update_ether_visuals();

    if (app_lang_is_en() != s_last_lang) {
        render_buttons();
        render_hud();
        s_last_hud_ms = now;
    } else if ((now - s_last_hud_ms) >= 90u) {
        s_last_hud_ms = now;
        render_hud();
    }

    if (s_playing && (now - s_last_act_ms) > 2000u) {
        s_last_act_ms = now;
        app_host_notify_activity();
    }
}

/* ============================================================================
 * UI-AUFBAU & APP-LEBENSZYKLUS
 * ========================================================================== */

static void theremin_init(const AppHostCtx *ctx) {
    s_active = 0;
    imu_tilt_zero_reset(&s_zero);
    nvs_load();

    s_layer = app_make_layer(ctx->disc);
    lv_obj_set_style_bg_color(s_layer, lv_color_make(8, 10, 20), 0);
    lv_obj_set_style_bg_opa(s_layer, LV_OPA_COVER, 0);

    /* Runde Aether-Arena */
    int arena_d = (int)(TH_ARENA_R * 2.0f);
    s_arena = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_arena);
    lv_obj_set_size(s_arena, arena_d, arena_d);
    lv_obj_set_style_radius(s_arena, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_arena, lv_color_make(12, 14, 28), 0);
    lv_obj_set_style_bg_opa(s_arena, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_arena, lv_color_make(118, 96, 174), 0);
    lv_obj_set_style_border_width(s_arena, 3, 0);
    lv_obj_align(s_arena, LV_ALIGN_CENTER, 0, TH_CENTER_DY);
    lv_obj_set_clickable(s_arena, false);

    /* Zwei konzentrische Resonanz-Ringe */
    const int ring_sizes[2] = {188, 96};
    for (int i = 0; i < 2; i++) {
        lv_obj_t *r = lv_obj_create(s_layer);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, ring_sizes[i], ring_sizes[i]);
        lv_obj_set_style_radius(r, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_color(r, lv_color_make(36, 44, 78), 0);
        lv_obj_set_style_border_width(r, 1, 0);
        lv_obj_align(r, LV_ALIGN_CENTER, 0, TH_CENTER_DY);
        lv_obj_set_clickable(r, false);
    }

    /* Dezente vertikale Oktav-Hilfslinien (C4, C5, C6) */
    const int guide_x[3] = {-104, 0, 104};
    const int guide_h[3] = {148, 250, 148};
    const char *guide_txt[3] = {"C4", "C5", "C6"};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *ln = lv_obj_create(s_layer);
        lv_obj_remove_style_all(ln);
        lv_obj_set_size(ln, 1, guide_h[i]);
        lv_obj_set_style_bg_color(ln, lv_color_make(38, 46, 82), 0);
        lv_obj_set_style_bg_opa(ln, LV_OPA_60, 0);
        lv_obj_align(ln, LV_ALIGN_CENTER, guide_x[i], TH_CENTER_DY);
        lv_obj_set_clickable(ln, false);

        lv_obj_t *gl = lv_label_create(s_layer);
        lv_label_set_text(gl, guide_txt[i]);
        lv_obj_set_style_text_font(gl, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(gl, lv_color_make(76, 92, 138), 0);
        lv_obj_align(gl, LV_ALIGN_CENTER, guide_x[i], TH_CENTER_DY + guide_h[i] / 2 + 9);
        lv_obj_set_clickable(gl, false);
    }

    /* 7 animierte Aether-Wellenbalken */
    for (int i = 0; i < TH_WAVE_BARS; i++) {
        lv_obj_t *b = lv_obj_create(s_layer);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, 6, 12);
        lv_obj_set_style_radius(b, 3, 0);
        lv_obj_set_style_bg_color(b, lv_color_make(36, 46, 76), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_50, 0);
        lv_obj_align(b, LV_ALIGN_CENTER, (i - 3) * 26, TH_CENTER_DY);
        lv_obj_set_clickable(b, false);
        s_wave_bar[i] = b;
    }

    /* Resonanz-Ladebalken im unteren Arena-Bogen */
    s_charge_bg = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_charge_bg);
    lv_obj_set_size(s_charge_bg, 152, 8);
    lv_obj_set_style_radius(s_charge_bg, 4, 0);
    lv_obj_set_style_bg_color(s_charge_bg, lv_color_make(22, 26, 44), 0);
    lv_obj_set_style_bg_opa(s_charge_bg, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_charge_bg, lv_color_make(84, 96, 140), 0);
    lv_obj_set_style_border_width(s_charge_bg, 1, 0);
    lv_obj_align(s_charge_bg, LV_ALIGN_TOP_MID, 0, 386);
    lv_obj_set_clickable(s_charge_bg, false);

    s_charge_fill = lv_obj_create(s_charge_bg);
    lv_obj_remove_style_all(s_charge_fill);
    lv_obj_set_size(s_charge_fill, 0, 6);
    lv_obj_set_style_radius(s_charge_fill, 3, 0);
    lv_obj_set_style_bg_color(s_charge_fill, lv_color_make(110, 255, 178), 0);
    lv_obj_set_style_bg_opa(s_charge_fill, LV_OPA_COVER, 0);
    lv_obj_align(s_charge_fill, LV_ALIGN_LEFT_MID, 1, 0);
    lv_obj_set_clickable(s_charge_fill, false);

    /* Ziel-Resonanz-Orb (Spiel-Modus) */
    s_tgt_core = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_tgt_core);
    lv_obj_set_size(s_tgt_core, 16, 16);
    lv_obj_set_style_radius(s_tgt_core, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_tgt_core, lv_color_make(210, 152, 54), 0);
    lv_obj_set_style_bg_opa(s_tgt_core, LV_OPA_30, 0);
    lv_obj_set_clickable(s_tgt_core, false);

    s_tgt_ring = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_tgt_ring);
    lv_obj_set_size(s_tgt_ring, 56, 56);
    lv_obj_set_style_radius(s_tgt_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_tgt_ring, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(s_tgt_ring, lv_color_make(255, 214, 102), 0);
    lv_obj_set_style_border_width(s_tgt_ring, 3, 0);
    lv_obj_set_clickable(s_tgt_ring, false);

    s_tgt_lab = lv_label_create(s_layer);
    lv_obj_set_style_text_font(s_tgt_lab, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_tgt_lab, lv_color_make(255, 236, 168), 0);
    lv_obj_set_clickable(s_tgt_lab, false);

    /* Geister-Punkt fuer rohe Touch-Position waehrend Pitch-Bend */
    s_touch_ghost = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_touch_ghost);
    lv_obj_set_size(s_touch_ghost, 10, 10);
    lv_obj_set_style_radius(s_touch_ghost, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_touch_ghost, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(s_touch_ghost, lv_color_make(120, 150, 190), 0);
    lv_obj_set_style_border_width(s_touch_ghost, 1, 0);
    lv_obj_set_clickable(s_touch_ghost, false);
    app_set_hidden(s_touch_ghost, 1);

    /* Spieler-Plasma-Cursor */
    s_cur_halo = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_cur_halo);
    lv_obj_set_size(s_cur_halo, 36, 36);
    lv_obj_set_style_radius(s_cur_halo, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_cur_halo, lv_color_make(84, 232, 255), 0);
    lv_obj_set_style_bg_opa(s_cur_halo, LV_OPA_40, 0);
    lv_obj_set_style_border_color(s_cur_halo, lv_color_make(124, 246, 255), 0);
    lv_obj_set_style_border_width(s_cur_halo, 2, 0);
    lv_obj_set_clickable(s_cur_halo, false);
    app_set_hidden(s_cur_halo, 1);

    s_cur_dot = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_cur_dot);
    lv_obj_set_size(s_cur_dot, 12, 12);
    lv_obj_set_style_radius(s_cur_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_cur_dot, lv_color_make(224, 252, 255), 0);
    lv_obj_set_style_bg_opa(s_cur_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_cur_dot, lv_color_make(255, 255, 255), 0);
    lv_obj_set_style_border_width(s_cur_dot, 1, 0);
    lv_obj_set_clickable(s_cur_dot, false);
    app_set_hidden(s_cur_dot, 1);

    /* HUD-Chip oben */
    lv_obj_t *hc = app_make_chip(s_layer, 1);
    lv_obj_set_size(hc, 264, 24);
    lv_obj_set_style_pad_all(hc, 0, 0);
    lv_obj_align(hc, LV_ALIGN_TOP_MID, 0, 50);
    s_hud_lab = lv_label_create(hc);
    lv_obj_set_style_text_font(s_hud_lab, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_hud_lab, lv_color_make(255, 224, 132), 0);
    lv_obj_center(s_hud_lab);

    /* Zweite Info-Zeile (Ziel-Ton / Hinweis) */
    s_sub_lab = lv_label_create(s_layer);
    lv_obj_set_style_text_font(s_sub_lab, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_sub_lab, lv_color_make(166, 220, 244), 0);
    lv_obj_align(s_sub_lab, LV_ALIGN_TOP_MID, 0, 77);
    lv_obj_set_clickable(s_sub_lab, false);

    /* Unsichtbare Touch-Flaeche ueber der runden Arena (auf Root-Screen) */
    s_arena_hit = lv_obj_create(ctx->scr);
    lv_obj_remove_style_all(s_arena_hit);
    lv_obj_set_size(s_arena_hit, 286, 286);
    lv_obj_set_style_radius(s_arena_hit, LV_RADIUS_CIRCLE, 0);
    lv_obj_align(s_arena_hit, LV_ALIGN_CENTER, 0, TH_CENTER_DY);
    lv_obj_set_clickable(s_arena_hit, true);
    lv_obj_set_scrollable(s_arena_hit, false);
    lv_obj_add_event_cb(s_arena_hit, on_arena_touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_arena_hit, on_arena_touch, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_arena_hit, on_arena_touch, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_arena_hit, on_arena_touch, LV_EVENT_PRESS_LOST, NULL);
    app_set_hidden(s_arena_hit, 1);

    /* 3 kompakte untere Buttons auf Root-Screen */
    s_mode_btn = app_make_btn(ctx->scr, "Spiel", on_mode_btn, NULL);
    lv_obj_set_size(s_mode_btn, 76, 32);
    lv_obj_align(s_mode_btn, LV_ALIGN_TOP_MID, -84, 400);
    lv_obj_set_ext_click_area(s_mode_btn, 6);
    app_set_hidden(s_mode_btn, 1);

    s_wave_btn = app_make_btn(ctx->scr, "Aether", on_wave_btn, NULL);
    lv_obj_set_size(s_wave_btn, 76, 32);
    lv_obj_align(s_wave_btn, LV_ALIGN_TOP_MID, 0, 400);
    lv_obj_set_ext_click_area(s_wave_btn, 6);
    app_set_hidden(s_wave_btn, 1);

    s_right_btn = app_make_btn(ctx->scr, "Top 5", on_right_btn, NULL);
    lv_obj_set_size(s_right_btn, 76, 32);
    lv_obj_align(s_right_btn, LV_ALIGN_TOP_MID, 84, 400);
    lv_obj_set_ext_click_area(s_right_btn, 6);
    app_set_hidden(s_right_btn, 1);

    /* Overlay (Game Over / Top 5) */
    s_overlay_box = lv_obj_create(s_layer);
    lv_obj_set_size(s_overlay_box, 294, 168);
    lv_obj_align(s_overlay_box, LV_ALIGN_TOP_MID, 0, 150);
    lv_obj_set_style_bg_color(s_overlay_box, lv_color_make(12, 14, 28), 0);
    lv_obj_set_style_bg_opa(s_overlay_box, LV_OPA_90, 0);
    lv_obj_set_style_radius(s_overlay_box, 16, 0);
    lv_obj_set_style_border_color(s_overlay_box, lv_color_make(168, 142, 232), 0);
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
    lv_obj_set_style_text_color(s_overlay_body, lv_color_make(236, 232, 248), 0);
    lv_obj_set_style_text_font(s_overlay_body, &lv_font_montserrat_14, 0);
    lv_obj_align(s_overlay_body, LV_ALIGN_TOP_MID, 0, 42);

    s_overlay_btn = app_make_btn(ctx->scr, "NOCHMAL", on_overlay_btn, NULL);
    lv_obj_set_size(s_overlay_btn, 196, 44);
    lv_obj_align(s_overlay_btn, LV_ALIGN_TOP_MID, 0, 298);
    lv_obj_set_ext_click_area(s_overlay_btn, 12);
    app_set_hidden(s_overlay_btn, 1);
}

static void theremin_enter(void) {
    s_active = 1;
    nvs_load();
    s_imu_ok = imu_qmi8658_init() ? 1 : 0;
    s_tilt_gx = 0.0f;
    s_tilt_gy = 0.0f;
    s_touch_down = 0;
    s_playing = 0;

    /* BGM sauber stummschalten, damit reine Theremin-Toene erklingen */
    app_audio_synth_set_exclusive(1);
    app_audio_synth_stop();

    app_set_hidden(s_layer, 0);
    s_mode = TH_MODE_GAME;
    start_game_run();

    if (!s_tm) {
        s_tm = lv_timer_create(on_timer, 25, NULL);
    } else {
        lv_timer_resume(s_tm);
    }
    ESP_LOGI(TAG, "Aether-Theremin aktiv (Best=%lu)", (unsigned long)s_best);
}

static void theremin_leave(void) {
    s_active = 0;
    s_touch_down = 0;
    s_playing = 0;
    app_audio_synth_stop();
    app_audio_synth_set_exclusive(0);
    hs_picker_close();
    if (s_tm) lv_timer_pause(s_tm);

    app_set_hidden(s_layer, 1);
    app_set_hidden(s_arena_hit, 1);
    app_set_hidden(s_mode_btn, 1);
    app_set_hidden(s_wave_btn, 1);
    app_set_hidden(s_right_btn, 1);
    app_set_hidden(s_overlay_btn, 1);
}

static void theremin_side_key(int dir) {
    if (!s_active) return;
    if (dir > 0 && s_state != TH_ST_PLAY) {
        on_overlay_btn(NULL);
        return;
    }
    /* Kurzes BOOT oder PWR: 3D-Neigungs-Nullpunkt kalibrieren (+ Zielton im Spiel anspielen) */
    calibrate_zero();
    if (s_mode == TH_MODE_GAME && s_state == TH_ST_PLAY) {
        app_audio_synth_play_cue(semi_to_hz(s_tgt_semi), 340, 0.28f);
    } else {
        app_audio_play(APP_SFX_CLICK);
    }
}

const AppDesc k_theremin_app = {
    .id = "theremin",
    .title_de = "Aether-Theremin",
    .title_en = "Aether Theremin",
    .subtitle_de = "Touch & Neigungs-Synth",
    .subtitle_en = "Touch & Tilt Synth",
    .accent = 0,
    .init = theremin_init,
    .enter = theremin_enter,
    .leave = theremin_leave,
    .on_side_key = theremin_side_key,
    .tick = NULL,
};
