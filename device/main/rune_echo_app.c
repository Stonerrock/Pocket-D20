#include "rune_echo_app.h"

#include "app_audio.h"
#include "app_lang.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "highscores.h"
#include "nvs.h"

#include <stdint.h>
#include <stdio.h>

static const char *TAG = "rune_echo";
static const char *NVS_NS = "pocket_echo";

#define ECHO_RUNE_COUNT   6
#define ECHO_MAX_SEQ      64
#define ECHO_MAX_PLAYERS  6
#define ECHO_CENTER_DY    12
#define ECHO_ORB_SZ       68

typedef enum {
    ECHO_ST_MENU = 0,
    ECHO_ST_SHOW,
    ECHO_ST_INPUT,
    ECHO_ST_PASS_READY,
    ECHO_ST_PASS_REPEAT,
    ECHO_ST_PASS_ADD,
    ECHO_ST_NEXT_WAIT,
    ECHO_ST_GAMEOVER,
    ECHO_ST_VICTORY,
    ECHO_ST_TOP5
} EchoState;

typedef struct {
    int16_t ox;
    int16_t oy;
    uint8_t r, g, b;
    const char *glyph;
} RuneDef;

static const RuneDef k_runes[ECHO_RUNE_COUNT] = {
    {  69, -108, 236,  72,  76, "I"   },
    { 138,   12,  58, 206, 238, "II"  },
    {  69,  132,  76, 224, 118, "III" },
    { -69,  132, 248, 204,  66, "IV"  },
    {-138,   12, 184,  96, 250, "V"   },
    { -69, -108,  84, 146, 252, "VI"  },
};

static int s_active = 0;
static EchoState s_state = ECHO_ST_MENU;
static int s_is_pass = 0;
static int s_num_players = 2;
static uint8_t s_alive[ECHO_MAX_PLAYERS];
static int s_cur_p = 0;

static uint8_t s_seq[ECHO_MAX_SEQ];
static int s_seq_len = 0;
static int s_input_idx = 0;
static uint32_t s_best = 0;
static HsTable s_hs;
static int s_hs_submitted = 0;

static int s_show_idx = 0;
static int s_show_on = 0;
static int s_lit_rune = -1;
static uint32_t s_lit_until_ms = 0;
static uint32_t s_step_until_ms = 0;
static uint32_t s_last_act_ms = 0;
static uint32_t s_pause_at_ms = 0;

/* UI */
static lv_obj_t *s_layer;
static lv_obj_t *s_hud_lab;
static lv_obj_t *s_core;
static lv_obj_t *s_core_lab;
static lv_obj_t *s_rune_btn[ECHO_RUNE_COUNT];
static lv_obj_t *s_menu_box;
static lv_obj_t *s_menu_title;
static lv_obj_t *s_players_lab;
static lv_obj_t *s_solo_btn;
static lv_obj_t *s_p_dec_btn;
static lv_obj_t *s_p_inc_btn;
static lv_obj_t *s_pass_btn;
static lv_obj_t *s_top5_btn;

static lv_obj_t *s_ov_box;
static lv_obj_t *s_ov_title;
static lv_obj_t *s_ov_body;
static lv_obj_t *s_ov_btn;

static lv_obj_t *s_reset_btn;
static lv_obj_t *s_mode_btn;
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

static int alive_count(void) {
    int c = 0;
    for (int i = 0; i < s_num_players; i++) {
        if (s_alive[i]) c++;
    }
    return c;
}

static int first_alive(void) {
    for (int i = 0; i < s_num_players; i++) {
        if (s_alive[i]) return i;
    }
    return 0;
}

static int next_alive_after(int cur) {
    for (int step = 1; step <= s_num_players; step++) {
        int cand = (cur + step) % s_num_players;
        if (s_alive[cand]) return cand;
    }
    return cur;
}

static void style_rune(int i, int lit) {
    if (i < 0 || i >= ECHO_RUNE_COUNT || !s_rune_btn[i]) return;
    const RuneDef *rn = &k_runes[i];
    lv_color_t bg = lit ? lv_color_make(rn->r, rn->g, rn->b)
                        : lv_color_make(rn->r / 4, rn->g / 4, rn->b / 4);
    lv_color_t bd = lit ? lv_color_white()
                        : lv_color_make(rn->r / 2 + 40, rn->g / 2 + 40, rn->b / 2 + 40);
    lv_obj_set_style_bg_color(s_rune_btn[i], bg, 0);
    lv_obj_set_style_border_color(s_rune_btn[i], bd, 0);
    lv_obj_set_style_border_width(s_rune_btn[i], lit ? 4 : 2, 0);
    lv_obj_t *lab = lv_obj_get_child(s_rune_btn[i], 0);
    if (lab) {
        lv_obj_set_style_text_color(lab, lit ? lv_color_make(12, 10, 16)
                                             : lv_color_make(245, 238, 224), 0);
    }
}

static void clear_all_lit(void) {
    for (int i = 0; i < ECHO_RUNE_COUNT; i++) style_rune(i, 0);
    s_lit_rune = -1;
}

static void flash_rune(int idx, uint32_t dur_ms) {
    clear_all_lit();
    if (idx >= 0 && idx < ECHO_RUNE_COUNT) {
        style_rune(idx, 1);
        s_lit_rune = idx;
        s_lit_until_ms = now_ms() + dur_ms;
        app_audio_play((AppSfx)(APP_SFX_RUNE_1 + idx));
    }
}

static void set_runes_visible(int show) {
    for (int i = 0; i < ECHO_RUNE_COUNT; i++) app_set_hidden(s_rune_btn[i], !show);
}

static void set_menu_visible(int show) {
    app_set_hidden(s_menu_box, !show);
    app_set_hidden(s_solo_btn, !show);
    app_set_hidden(s_p_dec_btn, !show);
    app_set_hidden(s_p_inc_btn, !show);
    app_set_hidden(s_pass_btn, !show);
    app_set_hidden(s_top5_btn, !show);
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
    char buf[48];
    if (!s_is_pass) {
        snprintf(buf, sizeof(buf), app_tr("Kette: %d | Best: %lu", "Chain: %d | Best: %lu"),
                 s_seq_len, (unsigned long)s_best);
    } else {
        snprintf(buf, sizeof(buf), app_tr("%s%d | Kette: %d | %d/%d", "%s%d | Len: %d | %d/%d"),
                 app_tr("S", "P"), s_cur_p + 1, s_seq_len, alive_count(), s_num_players);
    }
    lv_label_set_text(s_hud_lab, buf);
    app_set_btn_text(s_reset_btn, app_tr("Neu", "Reset"));
    app_set_btn_text(s_mode_btn, app_tr("Modus", "Mode"));
}

static void set_core(const char *txt, lv_color_t bd, lv_color_t bg) {
    lv_label_set_text(s_core_lab, txt);
    lv_obj_set_style_border_color(s_core, bd, 0);
    lv_obj_set_style_bg_color(s_core, bg, 0);
}

static void show_menu(void) {
    s_state = ECHO_ST_MENU;
    clear_all_lit();
    set_runes_visible(0);
    set_overlay(0, "", "", "", 0);
    app_set_hidden(s_reset_btn, 1);
    app_set_hidden(s_mode_btn, 1);
    app_set_hidden(s_core, 1);
    set_menu_visible(1);

    lv_label_set_text(s_menu_title, app_tr("RUNEN-ECHO", "RUNE ECHO"));
    app_set_btn_text(s_solo_btn, app_tr("Solo (Highscore)", "Solo (High Score)"));
    app_style_btn(s_solo_btn, 1);

    char pbuf[28];
    snprintf(pbuf, sizeof(pbuf), app_tr("Spieler: %d", "Players: %d"), s_num_players);
    lv_label_set_text(s_players_lab, pbuf);
    app_style_btn(s_p_dec_btn, (s_num_players <= 2) ? 3 : 0);
    app_style_btn(s_p_inc_btn, (s_num_players >= ECHO_MAX_PLAYERS) ? 3 : 0);

    app_set_btn_text(s_pass_btn, app_tr("Weitergeben", "Pass & Play"));
    app_style_btn(s_pass_btn, 0);
    app_set_btn_text(s_top5_btn, "Top 5");
    app_style_btn(s_top5_btn, 0);

    char hbuf[40];
    snprintf(hbuf, sizeof(hbuf), app_tr("Solo-Bestwert: %lu", "Solo Best: %lu"), (unsigned long)s_best);
    lv_label_set_text(s_hud_lab, hbuf);
}

static void begin_solo_show(void) {
    if (s_seq_len >= ECHO_MAX_SEQ) s_seq_len = ECHO_MAX_SEQ - 1;
    s_seq[s_seq_len++] = (uint8_t)(esp_random() % ECHO_RUNE_COUNT);
    s_show_idx = 0;
    s_show_on = 0;
    s_input_idx = 0;
    s_state = ECHO_ST_SHOW;
    s_step_until_ms = now_ms() + 360u;
    clear_all_lit();
    set_menu_visible(0);
    set_overlay(0, "", "", "", 0);
    app_set_hidden(s_core, 0);
    set_runes_visible(1);
    app_set_hidden(s_reset_btn, 0);
    app_set_hidden(s_mode_btn, 0);
    set_core(app_tr("SCHAU\nGENAU!", "WATCH\nCLOSELY!"),
             lv_color_make(120, 198, 255), lv_color_make(16, 22, 34));
    render_hud();
}

static void start_solo(void) {
    s_is_pass = 0;
    s_seq_len = 0;
    s_hs_submitted = 0;
    begin_solo_show();
}

static void show_pass_ready(const char *extra_line) {
    s_state = ECHO_ST_PASS_READY;
    clear_all_lit();
    set_menu_visible(0);
    set_runes_visible(0);
    app_set_hidden(s_core, 1);
    app_set_hidden(s_reset_btn, 1);
    app_set_hidden(s_mode_btn, 1);
    char body[128];
    if (s_seq_len == 0) {
        snprintf(body, sizeof(body), "%s%s",
                 extra_line ? extra_line : "",
                 app_tr("Starte mit 1 Rune!", "Start with 1 rune!"));
    } else {
        snprintf(body, sizeof(body), "%s%s",
                 extra_line ? extra_line : "",
                 app_tr("Kette wiederholen\nund +1 Rune tippen!",
                        "Repeat the chain\nand add +1 rune!"));
    }
    char title[40];
    snprintf(title, sizeof(title), app_tr("SPIELER %d", "PLAYER %d"), s_cur_p + 1);
    set_overlay(1, title, body, app_tr("BEREIT", "READY"), 1);
    render_hud();
}

static void start_pass(void) {
    s_is_pass = 1;
    s_seq_len = 0;
    s_input_idx = 0;
    for (int i = 0; i < ECHO_MAX_PLAYERS; i++) {
        s_alive[i] = (i < s_num_players) ? 1 : 0;
    }
    s_cur_p = 0;
    show_pass_ready(NULL);
}

static void on_echo_hs_done(const char *name4, void *ud) {
    uint32_t score = (uint32_t)(uintptr_t)ud;
    if (!s_active) return;
    hs_insert(&s_hs, name4, score, (uint16_t)score);
    hs_save(NVS_NS, &s_hs);
    char body[192];
    hs_format_lines(&s_hs, body, sizeof(body), "");
    s_state = ECHO_ST_GAMEOVER;
    set_runes_visible(0);
    app_set_hidden(s_core, 1);
    set_overlay(1, app_tr("TOP 5 ECHO", "TOP 5 ECHO"), body,
                app_tr("NOCHMAL", "AGAIN"), 1);
}

static void fail_solo(void) {
    uint32_t achieved = (s_seq_len > 0) ? (uint32_t)(s_seq_len - 1) : 0u;
    if (achieved > s_best) {
        s_best = achieved;
        nvs_save();
    }
    app_audio_play(APP_SFX_NAT1);
    app_audio_play(APP_SFX_GAME_OVER);
    set_runes_visible(0);
    app_set_hidden(s_core, 1);
    app_set_hidden(s_reset_btn, 1);
    app_set_hidden(s_mode_btn, 1);

    if (achieved > 0u && !s_hs_submitted && hs_qualifies(&s_hs, achieved)) {
        s_hs_submitted = 1;
        char sub[48];
        snprintf(sub, sizeof(sub), app_tr("Kette: %lu", "Chain: %lu"), (unsigned long)achieved);
        set_overlay(0, "", "", "", 0);
        hs_picker_open(app_tr("NEUE TOP 5!", "NEW TOP 5!"), sub,
                       on_echo_hs_done, (void *)(uintptr_t)achieved);
    } else {
        s_state = ECHO_ST_GAMEOVER;
        char body[120];
        snprintf(body, sizeof(body),
                 app_tr("Geschaffte Kette: %lu\nBestwert: %lu",
                        "Chain cleared: %lu\nBest: %lu"),
                 (unsigned long)achieved, (unsigned long)s_best);
        set_overlay(1, app_tr("FALSCHE RUNE!", "WRONG RUNE!"), body,
                    app_tr("NOCHMAL", "AGAIN"), 2);
    }
}

static void fail_pass(void) {
    int out_p = s_cur_p;
    s_alive[out_p] = 0;
    app_audio_play(APP_SFX_NAT1);
    app_audio_play(APP_SFX_GAME_OVER);

    if (alive_count() <= 1) {
        int win_p = first_alive();
        s_state = ECHO_ST_VICTORY;
        set_runes_visible(0);
        app_set_hidden(s_core, 1);
        app_set_hidden(s_reset_btn, 1);
        app_set_hidden(s_mode_btn, 1);
        app_audio_play(APP_SFX_LEVEL_UP);
        char body[112];
        snprintf(body, sizeof(body),
                 app_tr("Spieler %d ist raus!\n\nSieger: Spieler %d!",
                        "Player %d is out!\n\nWinner: Player %d!"),
                 out_p + 1, win_p + 1);
        set_overlay(1, app_tr("SIEG!", "VICTORY!"), body,
                    app_tr("NOCHMAL", "AGAIN"), 1);
        return;
    }

    s_seq_len = 0;
    s_input_idx = 0;
    s_cur_p = next_alive_after(out_p);
    char extra[64];
    snprintf(extra, sizeof(extra),
             app_tr("Spieler %d ist raus!\n", "Player %d is out!\n"),
             out_p + 1);
    show_pass_ready(extra);
}

static void on_rune_press(lv_event_t *e) {
    if (!s_active) return;
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    app_host_notify_activity();

    if (s_state == ECHO_ST_INPUT) {
        flash_rune(idx, 200u);
        if (idx != (int)s_seq[s_input_idx]) {
            fail_solo();
            return;
        }
        s_input_idx++;
        if (s_input_idx >= s_seq_len) {
            if ((uint32_t)s_seq_len > s_best) {
                s_best = (uint32_t)s_seq_len;
                nvs_save();
            }
            render_hud();
            s_state = ECHO_ST_NEXT_WAIT;
            s_step_until_ms = now_ms() + 620u;
            set_core(app_tr("RICHTIG!", "NICE!"),
                     lv_color_make(84, 232, 134), lv_color_make(18, 42, 26));
        } else {
            char cbuf[32];
            snprintf(cbuf, sizeof(cbuf), "%d / %d", s_input_idx, s_seq_len);
            set_core(cbuf, lv_color_make(255, 224, 128), lv_color_make(30, 24, 16));
        }
        return;
    }

    if (s_state == ECHO_ST_PASS_REPEAT) {
        flash_rune(idx, 200u);
        if (idx != (int)s_seq[s_input_idx]) {
            fail_pass();
            return;
        }
        s_input_idx++;
        if (s_input_idx >= s_seq_len) {
            s_state = ECHO_ST_PASS_ADD;
            set_core(app_tr("+1 RUNE\nTIPPEN!", "ADD +1\nRUNE!"),
                     lv_color_make(255, 218, 96), lv_color_make(46, 36, 16));
        } else {
            char cbuf[32];
            snprintf(cbuf, sizeof(cbuf), "%d / %d", s_input_idx, s_seq_len);
            set_core(cbuf, lv_color_make(120, 198, 255), lv_color_make(16, 24, 34));
        }
        return;
    }

    if (s_state == ECHO_ST_PASS_ADD) {
        flash_rune(idx, 240u);
        if (s_seq_len < ECHO_MAX_SEQ) {
            s_seq[s_seq_len++] = (uint8_t)idx;
        }
        s_cur_p = next_alive_after(s_cur_p);
        show_pass_ready(app_tr("Weitergeben!\n", "Pass device!\n"));
    }
}

static void on_timer(lv_timer_t *tm) {
    (void)tm;
    if (!s_active || app_host_is_paused()) {
        if (s_active && s_pause_at_ms == 0) {
            s_pause_at_ms = now_ms();
        }
        return;
    }
    uint32_t now = now_ms();
    if (s_pause_at_ms != 0) {
        uint32_t pd = now - s_pause_at_ms;
        s_pause_at_ms = 0;
        s_lit_until_ms += pd;
        s_step_until_ms += pd;
    }

    if (s_lit_rune >= 0 && (int32_t)(now - s_lit_until_ms) >= 0) {
        clear_all_lit();
    }

    if (s_state == ECHO_ST_SHOW && (int32_t)(now - s_step_until_ms) >= 0) {
        uint32_t on_ms = (uint32_t)((s_seq_len >= 12) ? 210 : (380 - s_seq_len * 14));
        if (!s_show_on) {
            if (s_show_idx >= s_seq_len) {
                clear_all_lit();
                s_state = ECHO_ST_INPUT;
                s_input_idx = 0;
                char cbuf[32];
                snprintf(cbuf, sizeof(cbuf), app_tr("DU BIST\nDRAN! (%d)", "YOUR\nTURN! (%d)"), s_seq_len);
                set_core(cbuf, lv_color_make(255, 218, 96), lv_color_make(36, 28, 16));
                return;
            }
            flash_rune(s_seq[s_show_idx], on_ms);
            s_show_on = 1;
            s_step_until_ms = now + on_ms;
        } else {
            clear_all_lit();
            s_show_on = 0;
            s_show_idx++;
            s_step_until_ms = now + 140u;
        }
        if ((now - s_last_act_ms) > 2000u) {
            s_last_act_ms = now;
            app_host_notify_activity();
        }
    } else if (s_state == ECHO_ST_NEXT_WAIT && (int32_t)(now - s_step_until_ms) >= 0) {
        begin_solo_show();
    }
}

static void on_solo_btn(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != ECHO_ST_MENU) return;
    app_audio_play(APP_SFX_CLICK);
    start_solo();
}

static void on_players_step(lv_event_t *e) {
    if (!s_active || s_state != ECHO_ST_MENU) return;
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    int n = s_num_players + delta;
    if (n < 2) n = 2;
    if (n > ECHO_MAX_PLAYERS) n = ECHO_MAX_PLAYERS;
    s_num_players = n;
    app_audio_play(APP_SFX_CLICK);
    show_menu();
}

static void on_pass_btn(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != ECHO_ST_MENU) return;
    app_audio_play(APP_SFX_CLICK);
    start_pass();
}

static void on_top5_btn(lv_event_t *e) {
    (void)e;
    if (!s_active || s_state != ECHO_ST_MENU) return;
    app_audio_play(APP_SFX_CLICK);
    char body[192];
    hs_format_lines(&s_hs, body, sizeof(body), "");
    set_menu_visible(0);
    s_state = ECHO_ST_TOP5;
    set_overlay(1, app_tr("TOP 5 ECHO", "TOP 5 ECHO"), body,
                app_tr("SCHLIESSEN", "CLOSE"), 0);
}

static void on_ov_btn(lv_event_t *e) {
    (void)e;
    if (!s_active) return;
    app_audio_play(APP_SFX_CLICK);
    if (s_state == ECHO_ST_PASS_READY) {
        set_overlay(0, "", "", "", 0);
        set_runes_visible(1);
        app_set_hidden(s_core, 0);
        app_set_hidden(s_reset_btn, 0);
        app_set_hidden(s_mode_btn, 0);
        s_input_idx = 0;
        if (s_seq_len == 0) {
            s_state = ECHO_ST_PASS_ADD;
            set_core(app_tr("+1 RUNE\nTIPPEN!", "ADD +1\nRUNE!"),
                     lv_color_make(255, 218, 96), lv_color_make(46, 36, 16));
        } else {
            s_state = ECHO_ST_PASS_REPEAT;
            char cbuf[32];
            snprintf(cbuf, sizeof(cbuf), app_tr("0 / %d\nWIEDERHOLEN", "0 / %d\nREPEAT"), s_seq_len);
            set_core(cbuf, lv_color_make(120, 198, 255), lv_color_make(16, 24, 34));
        }
        render_hud();
    } else if (s_state == ECHO_ST_TOP5) {
        show_menu();
    } else if (s_state == ECHO_ST_VICTORY) {
        start_pass();
    } else if (s_state == ECHO_ST_GAMEOVER) {
        if (s_is_pass) start_pass();
        else start_solo();
    }
}

static void on_reset_btn(lv_event_t *e) {
    (void)e;
    if (!s_active) return;
    app_audio_play(APP_SFX_CLICK);
    if (s_is_pass) start_pass();
    else start_solo();
}

static void on_mode_btn(lv_event_t *e) {
    (void)e;
    if (!s_active) return;
    app_audio_play(APP_SFX_CLICK);
    show_menu();
}

static void rune_echo_init(const AppHostCtx *ctx) {
    s_active = 0;
    nvs_load();

    s_layer = app_make_layer(ctx->disc);
    lv_obj_set_style_bg_color(s_layer, lv_color_make(12, 10, 18), 0);
    lv_obj_set_style_bg_opa(s_layer, LV_OPA_COVER, 0);

    lv_obj_t *ring = lv_obj_create(s_layer);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, 318, 318);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(ring, lv_color_make(18, 15, 26), 0);
    lv_obj_set_style_bg_opa(ring, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ring, lv_color_make(118, 96, 56), 0);
    lv_obj_set_style_border_width(ring, 2, 0);
    lv_obj_align(ring, LV_ALIGN_CENTER, 0, ECHO_CENTER_DY);
    lv_obj_set_clickable(ring, false);

    lv_obj_t *hc = app_make_chip(s_layer, 1);
    lv_obj_set_size(hc, 256, 24);
    lv_obj_set_style_pad_all(hc, 0, 0);
    lv_obj_align(hc, LV_ALIGN_TOP_MID, 0, 48);
    s_hud_lab = lv_label_create(hc);
    lv_obj_set_style_text_font(s_hud_lab, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_hud_lab, lv_color_make(255, 224, 132), 0);
    lv_obj_center(s_hud_lab);

    s_core = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_core);
    lv_obj_set_size(s_core, 136, 136);
    lv_obj_set_style_radius(s_core, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_core, lv_color_make(22, 18, 32), 0);
    lv_obj_set_style_bg_opa(s_core, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_core, lv_color_make(174, 142, 82), 0);
    lv_obj_set_style_border_width(s_core, 3, 0);
    lv_obj_align(s_core, LV_ALIGN_CENTER, 0, ECHO_CENTER_DY);
    lv_obj_set_clickable(s_core, false);

    s_core_lab = lv_label_create(s_core);
    lv_obj_set_style_text_font(s_core_lab, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_core_lab, lv_color_make(250, 240, 214), 0);
    lv_obj_set_style_text_align(s_core_lab, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(s_core_lab);

    /* 6 grosse Runen-Buttons im Hexagon auf ctx->scr */
    for (int i = 0; i < ECHO_RUNE_COUNT; i++) {
        lv_obj_t *b = lv_button_create(ctx->scr);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, ECHO_ORB_SZ, ECHO_ORB_SZ);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(b, 2, 0);
        lv_obj_align(b, LV_ALIGN_CENTER, k_runes[i].ox, k_runes[i].oy);
        lv_obj_set_ext_click_area(b, 8);
        lv_obj_t *lab = lv_label_create(b);
        lv_label_set_text(lab, k_runes[i].glyph);
        lv_obj_set_style_text_font(lab, &lv_font_montserrat_20, 0);
        lv_obj_center(lab);
        lv_obj_add_event_cb(b, on_rune_press, LV_EVENT_PRESSED, (void *)(intptr_t)i);
        s_rune_btn[i] = b;
        style_rune(i, 0);
        app_set_hidden(b, 1);
    }

    /* Modus-Menue */
    s_menu_box = lv_obj_create(s_layer);
    lv_obj_set_size(s_menu_box, 312, 268);
    lv_obj_align(s_menu_box, LV_ALIGN_TOP_MID, 0, 102);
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
    lv_obj_align(s_menu_title, LV_ALIGN_TOP_MID, 0, 4);

    s_solo_btn = app_make_btn(ctx->scr, "Solo", on_solo_btn, NULL);
    lv_obj_set_size(s_solo_btn, 252, 44);
    lv_obj_align(s_solo_btn, LV_ALIGN_TOP_MID, 0, 148);
    lv_obj_set_ext_click_area(s_solo_btn, 6);
    app_set_hidden(s_solo_btn, 1);

    s_p_dec_btn = app_make_btn(ctx->scr, "-", on_players_step, (void *)(intptr_t)-1);
    lv_obj_set_size(s_p_dec_btn, 52, 40);
    lv_obj_align(s_p_dec_btn, LV_ALIGN_TOP_MID, -100, 206);
    lv_obj_set_ext_click_area(s_p_dec_btn, 6);
    app_set_hidden(s_p_dec_btn, 1);

    s_players_lab = lv_label_create(s_menu_box);
    lv_obj_set_style_text_font(s_players_lab, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_players_lab, lv_color_make(244, 236, 218), 0);
    lv_obj_align(s_players_lab, LV_ALIGN_TOP_MID, 0, 98);

    s_p_inc_btn = app_make_btn(ctx->scr, "+", on_players_step, (void *)(intptr_t)1);
    lv_obj_set_size(s_p_inc_btn, 52, 40);
    lv_obj_align(s_p_inc_btn, LV_ALIGN_TOP_MID, 100, 206);
    lv_obj_set_ext_click_area(s_p_inc_btn, 6);
    app_set_hidden(s_p_inc_btn, 1);

    s_pass_btn = app_make_btn(ctx->scr, "Weitergeben", on_pass_btn, NULL);
    lv_obj_set_size(s_pass_btn, 252, 44);
    lv_obj_align(s_pass_btn, LV_ALIGN_TOP_MID, 0, 256);
    lv_obj_set_ext_click_area(s_pass_btn, 6);
    app_set_hidden(s_pass_btn, 1);

    s_top5_btn = app_make_btn(ctx->scr, "Top 5", on_top5_btn, NULL);
    lv_obj_set_size(s_top5_btn, 136, 36);
    lv_obj_align(s_top5_btn, LV_ALIGN_TOP_MID, 0, 314);
    lv_obj_set_ext_click_area(s_top5_btn, 6);
    app_set_hidden(s_top5_btn, 1);

    /* Overlay */
    s_ov_box = lv_obj_create(s_layer);
    lv_obj_set_size(s_ov_box, 296, 174);
    lv_obj_align(s_ov_box, LV_ALIGN_TOP_MID, 0, 148);
    lv_obj_set_style_bg_color(s_ov_box, lv_color_make(14, 12, 22), 0);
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
    lv_obj_set_width(s_ov_body, 268);
    lv_label_set_long_mode(s_ov_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_ov_body, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_ov_body, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_ov_body, lv_color_make(240, 232, 214), 0);
    lv_obj_align(s_ov_body, LV_ALIGN_TOP_MID, 0, 42);

    s_ov_btn = app_make_btn(ctx->scr, "BEREIT", on_ov_btn, NULL);
    lv_obj_set_size(s_ov_btn, 200, 46);
    lv_obj_align(s_ov_btn, LV_ALIGN_TOP_MID, 0, 304);
    lv_obj_set_ext_click_area(s_ov_btn, 12);
    app_set_hidden(s_ov_btn, 1);

    /* Untere Spiel-Buttons */
    s_reset_btn = app_make_btn(ctx->scr, "Neu", on_reset_btn, NULL);
    lv_obj_set_size(s_reset_btn, 96, 34);
    lv_obj_align(s_reset_btn, LV_ALIGN_TOP_MID, -56, 406);
    lv_obj_set_ext_click_area(s_reset_btn, 10);
    app_set_hidden(s_reset_btn, 1);

    s_mode_btn = app_make_btn(ctx->scr, "Modus", on_mode_btn, NULL);
    lv_obj_set_size(s_mode_btn, 96, 34);
    lv_obj_align(s_mode_btn, LV_ALIGN_TOP_MID, 56, 406);
    lv_obj_set_ext_click_area(s_mode_btn, 10);
    app_set_hidden(s_mode_btn, 1);
}

static void rune_echo_enter(void) {
    s_active = 1;
    nvs_load();
    s_last_act_ms = now_ms();
    s_pause_at_ms = 0;
    app_set_hidden(s_layer, 0);
    show_menu();
    if (!s_tm) s_tm = lv_timer_create(on_timer, 25, NULL);
    else lv_timer_resume(s_tm);
    ESP_LOGI(TAG, "Runen-Echo aktiv (Solo-Best=%lu)", (unsigned long)s_best);
}

static void rune_echo_leave(void) {
    s_active = 0;
    hs_picker_close();
    if (s_tm) lv_timer_pause(s_tm);
    app_set_hidden(s_layer, 1);
    set_runes_visible(0);
    set_menu_visible(0);
    set_overlay(0, "", "", "", 0);
    app_set_hidden(s_reset_btn, 1);
    app_set_hidden(s_mode_btn, 1);
}

static void rune_echo_side_key(int dir) {
    if (!s_active) return;
    if (dir > 0 && (s_state == ECHO_ST_PASS_READY || s_state == ECHO_ST_TOP5 ||
                    s_state == ECHO_ST_GAMEOVER || s_state == ECHO_ST_VICTORY)) {
        on_ov_btn(NULL);
    }
}

const AppDesc k_rune_echo_app = {
    .id = "rune_echo",
    .title_de = "Runen-Echo",
    .title_en = "Rune Echo",
    .subtitle_de = "Solo & Weitergeben",
    .subtitle_en = "Solo & Pass-Play",
    .accent = 0,
    .init = rune_echo_init,
    .enter = rune_echo_enter,
    .leave = rune_echo_leave,
    .on_side_key = rune_echo_side_key,
    .tick = NULL,
};
