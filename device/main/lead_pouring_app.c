#include "lead_pouring_app.h"

#include "app_audio.h"
#include "app_lang.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "imu_qmi8658.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "lead_pour";

#define FIG_IMG_SZ    112
#define STEAM_COUNT   10
#define SHAPE_COUNT   18

typedef enum {
    LEAD_ST_MELT = 0,
    LEAD_ST_POUR,
    LEAD_ST_SIZZLE,
    LEAD_ST_REVEAL
} LeadState;

typedef struct {
    const char *name_de;
    const char *name_en;
    const char *oracle_de;
    const char *oracle_en;
    uint16_t bmp[16]; /* 16x16 Silhouette, Bit 15 = links */
} LeadShape;

static const LeadShape k_shapes[SHAPE_COUNT] = {
    {
        "Krone", "Crown",
        "Ein grosser Erfolg oder eine Befoerderung winkt dir bald!",
        "A big triumph or promotion is heading your way!",
        {0x0000,0x0000,0x4182,0x63C6,0x77EE,0x7FFE,0x7FFE,0x7FFE,
         0x3FFC,0x3FFC,0x3FFC,0x7FFE,0x7FFE,0x0000,0x0000,0x0000}
    },
    {
        "Schluessel", "Key",
        "Eine neue Tuer oeffnet sich bald fuer dich!",
        "A brand new door will soon open for you!",
        {0x0000,0x0F00,0x1980,0x30C0,0x30C0,0x1980,0x0F00,0x0600,
         0x0600,0x0600,0x07E0,0x0600,0x07C0,0x0600,0x0600,0x0000}
    },
    {
        "Drache", "Dragon",
        "Mut und Feuer bringen dir dieses Jahr Legenden-Ruhm!",
        "Courage and fire bring you legendary glory this year!",
        {0x0000,0x0C00,0x1E30,0x1F78,0x0FF8,0x37F0,0x7FE0,0x7FF0,
         0x3F78,0x1F38,0x0F00,0x1980,0x30C0,0x6060,0x0000,0x0000}
    },
    {
        "Schiff", "Ship",
        "Eine spannende Reise oder ein grosses Abenteuer wartet!",
        "An exciting journey or grand adventure awaits!",
        {0x0000,0x0200,0x0600,0x0E00,0x1E00,0x3E40,0x7EC0,0x02C0,
         0x0200,0xFFFF,0x7FFE,0x3FFC,0x1FF8,0x0000,0x0000,0x0000}
    },
    {
        "Kelch", "Chalice",
        "Frohe Feste, gute Gesellschaft und volle Glaeser!",
        "Joyful feasts, great company, and overflowing cups!",
        {0x0000,0x0000,0x3FFC,0x3FFC,0x3FFC,0x1FF8,0x0FF0,0x07E0,
         0x0180,0x0180,0x0180,0x03C0,0x0FF0,0x1FF8,0x0000,0x0000}
    },
    {
        "Eule", "Owl",
        "Kluge Entscheidungen fuehren dich sicher durch das Jahr!",
        "Wise choices will guide you safely through the year!",
        {0x0000,0x2004,0x381C,0x3FFC,0x2DB4,0x3FFC,0x1E78,0x3FFC,
         0x7FFE,0x7FFE,0x7FFE,0x3FFC,0x1FF8,0x0C30,0x0000,0x0000}
    },
    {
        "Herz", "Heart",
        "Liebe, Waerme und echte Freundschaft bluehen auf!",
        "Love, warmth, and true friendship will flourish!",
        {0x0000,0x0000,0x1C38,0x3E7C,0x7FFE,0x7FFE,0x7FFE,0x3FFC,
         0x1FF8,0x0FF0,0x07E0,0x03C0,0x0180,0x0000,0x0000,0x0000}
    },
    {
        "Kompass", "Compass",
        "Vertraue deinem inneren Kompass — er kennt den Weg!",
        "Trust your inner compass — it knows the true path!",
        {0x0000,0x0180,0x07E0,0x0DB0,0x1818,0x318C,0x33CC,0x67E6,
         0x67E6,0x33CC,0x318C,0x1818,0x0DB0,0x07E0,0x0180,0x0000}
    },
    {
        "Stern", "Star",
        "Ein stiller Wunsch geht bald ueberraschend in Erfuellung!",
        "A quiet wish will surprisingly come true very soon!",
        {0x0000,0x0180,0x0180,0x03C0,0x07E0,0x7FFE,0x3FFC,0x1FF8,
         0x0FF0,0x1FF8,0x1C38,0x381C,0x6006,0x0000,0x0000,0x0000}
    },
    {
        "Schatztruhe", "Chest",
        "Unerwarteter Wohlstand oder ein toller Fund naht!",
        "Unexpected wealth or a lucky discovery approaches!",
        {0x0000,0x0000,0x1FF8,0x3FFC,0x7FFE,0x7FFE,0x7FFE,0xFFFF,
         0xFE7F,0xFE7F,0xFFFF,0x7FFE,0x7FFE,0x0000,0x0000,0x0000}
    },
    {
        "Schwert", "Sword",
        "Du meisterst jede Herausforderung mit sauberem Schnitt!",
        "You will conquer every challenge with a clean strike!",
        {0x0000,0x0180,0x03C0,0x03C0,0x03C0,0x03C0,0x03C0,0x03C0,
         0x03C0,0x03C0,0x1FF8,0x1FF8,0x0180,0x0180,0x03C0,0x0000}
    },
    {
        "Katze", "Cat",
        "Sieben Leben, leise Pfoten und jede Menge Glueck!",
        "Nine lives, quiet paws, and plenty of good luck!",
        {0x0000,0x2004,0x300C,0x3FFC,0x2DB4,0x3FFC,0x1FF8,0x0FF0,
         0x0FF0,0x1FF8,0x1FF8,0x1FF8,0x0FF0,0x0000,0x0000,0x0000}
    },
    {
        "Anker", "Anchor",
        "Ruhe, Sicherheit und fester Halt in stuermischen Zeiten!",
        "Calm, safety, and steady ground in stormy times!",
        {0x0000,0x03C0,0x0660,0x03C0,0x0180,0x1FF8,0x0180,0x0180,
         0x0180,0x4182,0x6186,0x3FFc,0x1FF8,0x07E0,0x0000,0x0000}
    },
    {
        "Glueckspilz", "Mushroom",
        "Pures Glueck spriesst dieses Jahr direkt vor deinen Fuessen!",
        "Pure good fortune sprouts right at your feet this year!",
        {0x0000,0x07E0,0x1FF8,0x3ADC,0x7FFA,0x7BFE,0xFFFF,0xFFFF,
         0x07E0,0x03C0,0x03C0,0x03C0,0x07E0,0x0000,0x0000,0x0000}
    },
    {
        "Hufeisen", "Horseshoe",
        "Der Klassiker: Das Glueck bleibt fest an deiner Seite!",
        "A true classic: luck stays firmly by your side!",
        {0x0000,0x0FF0,0x3FFC,0x7C3E,0x700E,0x6006,0x6006,0x6006,
         0x6006,0x6006,0x700E,0x381C,0x381C,0x0000,0x0000,0x0000}
    },
    {
        "Mond", "Moon",
        "Gute Traeume, Kreativitaet und ruhige Sternennaechte!",
        "Sweet dreams, creativity, and peaceful starry nights!",
        {0x0000,0x01E0,0x07C0,0x0F80,0x1F00,0x3E00,0x3E00,0x3C00,
         0x3E00,0x3E00,0x1F00,0x0F80,0x07C0,0x01E0,0x0000,0x0000}
    },
    {
        "Turm", "Tower",
        "Du baust etwas Dauerhaftes mit bestem Ausblick!",
        "You are building something lasting with a grand view!",
        {0x0000,0x5554,0x7FFC,0x7FFC,0x1FF0,0x1E70,0x1E70,0x1FF0,
         0x1FF0,0x1FF0,0x3FF8,0x3FF8,0x3C38,0x7C3C,0x0000,0x0000}
    },
    {
        "Diamant", "Diamond",
        "Ein seltener Moment wird bald wie ein Edelstein funkeln!",
        "A rare moment will soon sparkle like a fine gem!",
        {0x0000,0x0000,0x0FF0,0x3FFC,0x7FFE,0xFFFF,0xFFFF,0x7FFE,
         0x3FFC,0x1FF8,0x0FF0,0x07E0,0x03C0,0x0180,0x0000,0x0000}
    },
};

static int s_active = 0;
static int s_imu_ok = 0;
static LeadState s_state = LEAD_ST_MELT;
static float s_melt = 0.0f;       /* 0..100 */
static float s_pour_t = 0.0f;     /* 0..0.65s */
static float s_sizzle_t = 0.0f;   /* 0..1.6s */
static float s_anim_t = 0.0f;
static float s_zero_x = 0.0f, s_zero_y = 0.0f;
static int s_shape_idx = 0;
static int s_last_shape = -1;
static uint32_t s_last_tick_ms = 0;
static uint32_t s_bubble_ms = 0;
static uint32_t s_last_act_ms = 0;

static float s_stx[STEAM_COUNT], s_sty[STEAM_COUNT], s_stspd[STEAM_COUNT];

static uint16_t *s_fig_buf = NULL;
static lv_image_dsc_t s_fig_dsc;

/* UI */
static lv_obj_t *s_layer;
static lv_obj_t *s_prompt_lab;
static lv_obj_t *s_spoon;
static lv_obj_t *s_lead_lump;
static lv_obj_t *s_flame_out;
static lv_obj_t *s_flame_in;
static lv_obj_t *s_candle;
static lv_obj_t *s_melt_bg;
static lv_obj_t *s_melt_fill;
static lv_obj_t *s_bowl;
static lv_obj_t *s_stream;
static lv_obj_t *s_steam[STEAM_COUNT];
static lv_obj_t *s_fig_img;
static lv_obj_t *s_shape_lab;
static lv_obj_t *s_oracle_lab;
static lv_obj_t *s_tap_hit;
static lv_obj_t *s_again_btn;
static lv_timer_t *s_tm;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((uint16_t)(r & 0xF8) << 8) |
                      ((uint16_t)(g & 0xFC) << 3) |
                      ((uint16_t)(b >> 3)));
}

static void render_figure_buf(int idx) {
    if (!s_fig_buf || idx < 0 || idx >= SHAPE_COUNT) return;
    const uint16_t *bmp = k_shapes[idx].bmp;

    for (int y = 0; y < FIG_IMG_SZ; y++) {
        uint16_t *row = s_fig_buf + (size_t)y * FIG_IMG_SZ;
        for (int x = 0; x < FIG_IMG_SZ; x++) {
            /* Dunkles Orakel-Wasser als Hintergrund */
            float dx = (float)(x - FIG_IMG_SZ / 2);
            float dy = (float)(y - FIG_IMG_SZ / 2);
            float d = sqrtf(dx * dx + dy * dy) / (FIG_IMG_SZ * 0.5f);
            if (d > 1.0f) d = 1.0f;
            uint8_t br = (uint8_t)(28.0f * (1.0f - d * 0.55f));
            uint8_t bg = (uint8_t)(46.0f * (1.0f - d * 0.55f));
            uint8_t bb = (uint8_t)(78.0f * (1.0f - d * 0.50f));
            row[x] = rgb565(br, bg, bb);

            /* 16x16 Bitmap -> 6x6 px skaliert, zentriert (Offset 8) */
            int gx = (x - 8) / 6;
            int gy = (y - 8) / 6;
            int sx = (x - 12) / 6; /* Schatten-Offset (+4,+5) */
            int sy = (y - 13) / 6;

            int in_shape = (x >= 8 && y >= 8 && gx >= 0 && gx < 16 && gy >= 0 && gy < 16 &&
                            ((bmp[gy] >> (15 - gx)) & 1));
            if (in_shape) {
                int lx = (x - 8) % 6;
                int ly = (y - 8) % 6;
                /* Zinn-/Silber-Glanz mit Licht von oben links */
                int shade = 158 + (15 - gx - gy) * 3;
                if (lx <= 1 || ly <= 1) shade += 38;
                if (lx == 5 || ly == 5) shade -= 42;
                if (shade < 86) shade = 86;
                if (shade > 250) shade = 250;
                row[x] = rgb565((uint8_t)(shade - 4), (uint8_t)shade, (uint8_t)((shade + 12 > 255) ? 255 : shade + 12));
            } else if (x >= 12 && y >= 13 && sx >= 0 && sx < 16 && sy >= 0 && sy < 16 &&
                       ((bmp[sy] >> (15 - sx)) & 1)) {
                row[x] = rgb565(8, 12, 22);
            }
        }
    }

    memset(&s_fig_dsc, 0, sizeof(s_fig_dsc));
    s_fig_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_fig_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_fig_dsc.header.w = FIG_IMG_SZ;
    s_fig_dsc.header.h = FIG_IMG_SZ;
    s_fig_dsc.header.stride = FIG_IMG_SZ * 2u;
    s_fig_dsc.data_size = FIG_IMG_SZ * FIG_IMG_SZ * 2u;
    s_fig_dsc.data = (const uint8_t *)s_fig_buf;
    lv_image_set_src(s_fig_img, &s_fig_dsc);
    lv_obj_invalidate(s_fig_img);
}

static void calibrate_zero(void) {
    float ax = 0.0f, ay = 0.0f, az = 1.0f;
    if (s_imu_ok && imu_qmi8658_read_accel(&ax, &ay, &az)) {
        s_zero_x = -ay;
        s_zero_y = -ax;
    }
}

static void start_melt(void) {
    s_state = LEAD_ST_MELT;
    s_melt = 0.0f;
    s_pour_t = 0.0f;
    s_sizzle_t = 0.0f;
    s_last_tick_ms = now_ms();
    calibrate_zero();

    app_set_hidden(s_spoon, 0);
    app_set_hidden(s_lead_lump, 0);
    app_set_hidden(s_flame_out, 0);
    app_set_hidden(s_flame_in, 0);
    app_set_hidden(s_candle, 0);
    app_set_hidden(s_melt_bg, 0);
    app_set_hidden(s_melt_fill, 0);
    app_set_hidden(s_bowl, 1);
    app_set_hidden(s_stream, 1);
    for (int i = 0; i < STEAM_COUNT; i++) app_set_hidden(s_steam[i], 1);
    app_set_hidden(s_fig_img, 1);
    app_set_hidden(s_shape_lab, 1);
    app_set_hidden(s_oracle_lab, 1);
    app_set_hidden(s_again_btn, 1);
    app_set_hidden(s_tap_hit, 0);

    lv_label_set_text(s_prompt_lab, app_tr("Schmelzen... (Tippen heizt!)", "Melting... (Tap to heat!)"));
    lv_obj_set_style_text_color(s_prompt_lab, lv_color_make(255, 222, 132), 0);
}

static void enter_pour(void) {
    s_state = LEAD_ST_POUR;
    s_pour_t = 0.0f;
    calibrate_zero();
    app_audio_play(APP_SFX_COINS);
    app_set_hidden(s_flame_out, 1);
    app_set_hidden(s_flame_in, 1);
    app_set_hidden(s_candle, 1);
    app_set_hidden(s_melt_bg, 1);
    app_set_hidden(s_melt_fill, 1);
    app_set_hidden(s_bowl, 0);
    lv_label_set_text(s_prompt_lab, app_tr("NACH UNTEN KIPPEN!", "TILT DOWN NOW!"));
    lv_obj_set_style_text_color(s_prompt_lab, lv_color_make(122, 232, 255), 0);
}

static void start_sizzle(void) {
    s_state = LEAD_ST_SIZZLE;
    s_sizzle_t = 0.0f;
    app_set_hidden(s_spoon, 1);
    app_set_hidden(s_lead_lump, 1);
    app_set_hidden(s_stream, 1);
    app_set_hidden(s_tap_hit, 1);
    app_audio_play(APP_SFX_LEAD_SIZZLE);

    int next;
    do {
        next = (int)(esp_random() % SHAPE_COUNT);
    } while (next == s_last_shape && SHAPE_COUNT > 1);
    s_last_shape = next;
    s_shape_idx = next;
    render_figure_buf(s_shape_idx);

    for (int i = 0; i < STEAM_COUNT; i++) {
        s_stx[i] = -60.0f + (float)(esp_random() % 121u);
        s_sty[i] = 60.0f + (float)(esp_random() % 40u);
        s_stspd[i] = 48.0f + (float)(esp_random() % 56u);
        lv_obj_align(s_steam[i], LV_ALIGN_CENTER, (int)s_stx[i], (int)s_sty[i]);
        lv_obj_set_style_bg_opa(s_steam[i], LV_OPA_70, 0);
        app_set_hidden(s_steam[i], 0);
    }
    lv_label_set_text(s_prompt_lab, app_tr("Es zischt...", "Sizzling..."));
    lv_obj_set_style_text_color(s_prompt_lab, lv_color_make(218, 234, 248), 0);
}

static void enter_reveal(void) {
    s_state = LEAD_ST_REVEAL;
    for (int i = 0; i < STEAM_COUNT; i++) app_set_hidden(s_steam[i], 1);
    app_set_hidden(s_bowl, 1);
    app_set_hidden(s_fig_img, 0);
    app_set_hidden(s_shape_lab, 0);
    app_set_hidden(s_oracle_lab, 0);
    app_set_hidden(s_again_btn, 0);
    app_audio_play(APP_SFX_M8_REVEAL);

    const LeadShape *sh = &k_shapes[s_shape_idx];
    lv_label_set_text(s_prompt_lab, app_tr("Dein Orakel-Guss:", "Your Oracle Cast:"));
    lv_obj_set_style_text_color(s_prompt_lab, lv_color_make(255, 224, 132), 0);
    lv_label_set_text(s_shape_lab, app_tr(sh->name_de, sh->name_en));
    lv_label_set_text(s_oracle_lab, app_tr(sh->oracle_de, sh->oracle_en));
    app_set_btn_text(s_again_btn, app_tr("Naechster Guss", "Cast Again"));
    app_style_btn(s_again_btn, 1);
}

static void on_timer(lv_timer_t *tm) {
    (void)tm;
    if (!s_active || app_host_is_screen_off()) {
        s_last_tick_ms = now_ms();
        return;
    }
    uint32_t now = now_ms();
    uint32_t dt_ms = now - s_last_tick_ms;
    s_last_tick_ms = now;
    if (dt_ms > 60u) dt_ms = 60u;
    float dt = (float)dt_ms / 1000.0f;
    s_anim_t += dt;

    if (s_state == LEAD_ST_MELT) {
        s_melt += 31.0f * dt; /* ~3.2s ruhig halten */
        if (s_melt > 100.0f) s_melt = 100.0f;

        int flk = (int)(sinf(s_anim_t * 19.0f) * 4.0f + cosf(s_anim_t * 31.0f) * 2.0f);
        lv_obj_set_size(s_flame_out, 24 + flk / 2, 36 + flk);
        lv_obj_align(s_flame_out, LV_ALIGN_CENTER, flk / 3, 28 - flk / 2);

        float t = s_melt / 100.0f;
        uint8_t mr = (uint8_t)(132 + t * 123);
        uint8_t mg = (uint8_t)(136 + t * 62);
        uint8_t mb = (uint8_t)(148 - t * 64);
        lv_obj_set_style_bg_color(s_lead_lump, lv_color_make(mr, mg, mb), 0);
        lv_obj_set_width(s_melt_fill, (int)lroundf((s_melt * 188.0f) / 100.0f));

        if (s_melt > 35.0f && (now - s_bubble_ms) >= 340u) {
            s_bubble_ms = now;
            app_audio_play(APP_SFX_BUBBLE);
        }
        if (s_melt >= 100.0f) {
            enter_pour();
        }
        return;
    }

    if (s_state == LEAD_ST_POUR) {
        if (s_pour_t > 0.0f) {
            s_pour_t += dt;
            int h = (int)lroundf((s_pour_t / 0.65f) * 140.0f);
            if (h > 140) h = 140;
            lv_obj_set_size(s_stream, 10, h);
            lv_obj_align(s_stream, LV_ALIGN_TOP_MID, 0, 178);
            app_set_hidden(s_stream, 0);
            if (s_pour_t >= 0.65f) {
                start_sizzle();
            }
            return;
        }
        if (s_imu_ok) {
            float ax = 0.0f, ay = 0.0f, az = 1.0f;
            if (imu_qmi8658_read_accel(&ax, &ay, &az)) {
                float gx = -ay - s_zero_x;
                float gy = -ax - s_zero_y;
                /* Nur nach unten (Sued, +Y) kippen loest den Guss aus */
                if (gy > 0.36f && fabsf(gx) < gy * 1.15f) {
                    app_host_notify_activity();
                    s_pour_t = 0.01f;
                }
            }
        }
        if ((now - s_last_act_ms) >= 2000u) {
            s_last_act_ms = now;
            app_host_notify_activity();
        }
        return;
    }

    if (s_state == LEAD_ST_SIZZLE) {
        s_sizzle_t += dt;
        float p = s_sizzle_t / 1.6f;
        if (p > 1.0f) p = 1.0f;
        lv_opa_t opa = (lv_opa_t)((1.0f - p) * 200.0f);
        for (int i = 0; i < STEAM_COUNT; i++) {
            s_sty[i] -= s_stspd[i] * dt;
            s_stx[i] += sinf(s_anim_t * 5.0f + i) * 18.0f * dt;
            lv_obj_align(s_steam[i], LV_ALIGN_CENTER, (int)s_stx[i], (int)s_sty[i]);
            lv_obj_set_style_bg_opa(s_steam[i], opa, 0);
        }
        if (s_sizzle_t >= 1.6f) {
            enter_reveal();
        }
    }
}

static void on_tap(lv_event_t *e) {
    (void)e;
    if (!s_active) return;
    app_host_notify_activity();
    if (s_state == LEAD_ST_MELT) {
        s_melt += 18.0f;
        app_audio_play(APP_SFX_BUBBLE);
        if (s_melt >= 100.0f) {
            s_melt = 100.0f;
            enter_pour();
        }
    } else if (!s_imu_ok && s_state == LEAD_ST_POUR && s_pour_t == 0.0f) {
        s_pour_t = 0.01f;
    }
}

static void on_again(lv_event_t *e) {
    (void)e;
    if (!s_active) return;
    app_audio_play(APP_SFX_CLICK);
    start_melt();
}

static void lead_init(const AppHostCtx *ctx) {
    s_active = 0;

    s_layer = app_make_layer(ctx->disc);
    lv_obj_set_style_bg_color(s_layer, lv_color_make(12, 10, 22), 0);
    lv_obj_set_style_bg_opa(s_layer, LV_OPA_COVER, 0);

    lv_obj_t *hdr = app_make_chip(s_layer, 1);
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 56);
    s_prompt_lab = lv_label_create(hdr);
    lv_obj_set_style_text_font(s_prompt_lab, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_prompt_lab, lv_color_make(255, 222, 132), 0);
    lv_obj_center(s_prompt_lab);

    /* Giessloeffel & Metall */
    s_spoon = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_spoon);
    lv_obj_set_size(s_spoon, 108, 36);
    lv_obj_set_style_radius(s_spoon, 18, 0);
    lv_obj_set_style_bg_color(s_spoon, lv_color_make(84, 82, 92), 0);
    lv_obj_set_style_bg_opa(s_spoon, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_spoon, lv_color_make(174, 172, 184), 0);
    lv_obj_set_style_border_width(s_spoon, 3, 0);
    lv_obj_align(s_spoon, LV_ALIGN_CENTER, 0, -56);
    lv_obj_set_clickable(s_spoon, false);

    s_lead_lump = lv_obj_create(s_spoon);
    lv_obj_remove_style_all(s_lead_lump);
    lv_obj_set_size(s_lead_lump, 54, 18);
    lv_obj_set_style_radius(s_lead_lump, 9, 0);
    lv_obj_set_style_bg_color(s_lead_lump, lv_color_make(148, 152, 166), 0);
    lv_obj_set_style_bg_opa(s_lead_lump, LV_OPA_COVER, 0);
    lv_obj_center(s_lead_lump);

    /* Kerze */
    s_flame_out = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_flame_out);
    lv_obj_set_size(s_flame_out, 24, 36);
    lv_obj_set_style_radius(s_flame_out, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_flame_out, lv_color_make(255, 134, 36), 0);
    lv_obj_set_style_bg_opa(s_flame_out, LV_OPA_COVER, 0);
    lv_obj_align(s_flame_out, LV_ALIGN_CENTER, 0, 28);
    lv_obj_set_clickable(s_flame_out, false);

    s_flame_in = lv_obj_create(s_flame_out);
    lv_obj_remove_style_all(s_flame_in);
    lv_obj_set_size(s_flame_in, 12, 20);
    lv_obj_set_style_radius(s_flame_in, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_flame_in, lv_color_make(255, 244, 148), 0);
    lv_obj_set_style_bg_opa(s_flame_in, LV_OPA_COVER, 0);
    lv_obj_align(s_flame_in, LV_ALIGN_BOTTOM_MID, 0, -3);

    s_candle = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_candle);
    lv_obj_set_size(s_candle, 40, 74);
    lv_obj_set_style_radius(s_candle, 6, 0);
    lv_obj_set_style_bg_color(s_candle, lv_color_make(226, 214, 192), 0);
    lv_obj_set_style_bg_opa(s_candle, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_candle, lv_color_make(166, 148, 122), 0);
    lv_obj_set_style_border_width(s_candle, 2, 0);
    lv_obj_align(s_candle, LV_ALIGN_CENTER, 0, 86);
    lv_obj_set_clickable(s_candle, false);

    /* Schmelz-Fortschritt */
    s_melt_bg = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_melt_bg);
    lv_obj_set_size(s_melt_bg, 194, 16);
    lv_obj_set_style_radius(s_melt_bg, 8, 0);
    lv_obj_set_style_bg_color(s_melt_bg, lv_color_make(24, 20, 32), 0);
    lv_obj_set_style_bg_opa(s_melt_bg, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_melt_bg, lv_color_make(190, 160, 96), 0);
    lv_obj_set_style_border_width(s_melt_bg, 2, 0);
    lv_obj_align(s_melt_bg, LV_ALIGN_TOP_MID, 0, 378);
    lv_obj_set_clickable(s_melt_bg, false);

    s_melt_fill = lv_obj_create(s_melt_bg);
    lv_obj_remove_style_all(s_melt_fill);
    lv_obj_set_size(s_melt_fill, 0, 10);
    lv_obj_set_style_radius(s_melt_fill, 5, 0);
    lv_obj_set_style_bg_color(s_melt_fill, lv_color_make(255, 168, 56), 0);
    lv_obj_set_style_bg_opa(s_melt_fill, LV_OPA_COVER, 0);
    lv_obj_align(s_melt_fill, LV_ALIGN_LEFT_MID, 3, 0);

    /* Wasserschale & Metallstrahl */
    s_bowl = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_bowl);
    lv_obj_set_size(s_bowl, 196, 86);
    lv_obj_set_style_radius(s_bowl, 42, 0);
    lv_obj_set_style_bg_color(s_bowl, lv_color_make(30, 82, 146), 0);
    lv_obj_set_style_bg_opa(s_bowl, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_bowl, lv_color_make(174, 198, 224), 0);
    lv_obj_set_style_border_width(s_bowl, 4, 0);
    lv_obj_align(s_bowl, LV_ALIGN_CENTER, 0, 88);
    lv_obj_set_clickable(s_bowl, false);
    app_set_hidden(s_bowl, 1);

    s_stream = lv_obj_create(s_layer);
    lv_obj_remove_style_all(s_stream);
    lv_obj_set_size(s_stream, 10, 40);
    lv_obj_set_style_radius(s_stream, 5, 0);
    lv_obj_set_style_bg_color(s_stream, lv_color_make(244, 214, 166), 0);
    lv_obj_set_style_bg_opa(s_stream, LV_OPA_COVER, 0);
    lv_obj_set_clickable(s_stream, false);
    app_set_hidden(s_stream, 1);

    /* Dampf-Partikel */
    for (int i = 0; i < STEAM_COUNT; i++) {
        lv_obj_t *st = lv_obj_create(s_layer);
        lv_obj_remove_style_all(st);
        lv_obj_set_size(st, 30, 30);
        lv_obj_set_style_radius(st, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(st, lv_color_make(224, 232, 244), 0);
        lv_obj_set_style_bg_opa(st, LV_OPA_60, 0);
        lv_obj_set_clickable(st, false);
        app_set_hidden(st, 1);
        s_steam[i] = st;
    }

    /* Enthuellte Figur & Orakeltext */
    s_fig_img = lv_image_create(s_layer);
    lv_obj_align(s_fig_img, LV_ALIGN_TOP_MID, 0, 110);
    lv_obj_set_clickable(s_fig_img, false);
    app_set_hidden(s_fig_img, 1);

    s_shape_lab = lv_label_create(s_layer);
    lv_obj_set_style_text_font(s_shape_lab, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_shape_lab, lv_color_make(255, 224, 128), 0);
    lv_obj_align(s_shape_lab, LV_ALIGN_TOP_MID, 0, 236);
    app_set_hidden(s_shape_lab, 1);

    s_oracle_lab = lv_label_create(s_layer);
    lv_obj_set_width(s_oracle_lab, 294);
    lv_label_set_long_mode(s_oracle_lab, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_oracle_lab, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_oracle_lab, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_oracle_lab, lv_color_make(240, 234, 222), 0);
    lv_obj_align(s_oracle_lab, LV_ALIGN_TOP_MID, 0, 274);
    app_set_hidden(s_oracle_lab, 1);

    /* Interaktive Flaechen auf ctx->scr */
    s_tap_hit = lv_button_create(ctx->scr);
    lv_obj_remove_style_all(s_tap_hit);
    lv_obj_set_size(s_tap_hit, 466, 350);
    lv_obj_align(s_tap_hit, LV_ALIGN_TOP_MID, 0, 56);
    lv_obj_add_event_cb(s_tap_hit, on_tap, LV_EVENT_PRESSED, NULL);
    app_set_hidden(s_tap_hit, 1);

    s_again_btn = app_make_btn(ctx->scr, "Naechster Guss", on_again, NULL);
    lv_obj_set_size(s_again_btn, 208, 46);
    lv_obj_align(s_again_btn, LV_ALIGN_TOP_MID, 0, 374);
    lv_obj_set_ext_click_area(s_again_btn, 12);
    app_set_hidden(s_again_btn, 1);
}

static void lead_enter(void) {
    if (!s_fig_buf) {
        size_t sz = (size_t)FIG_IMG_SZ * FIG_IMG_SZ * 2u;
        s_fig_buf = (uint16_t *)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_fig_buf) {
            s_fig_buf = (uint16_t *)heap_caps_malloc(sz, MALLOC_CAP_8BIT);
        }
    }
    s_active = 1;
    s_imu_ok = imu_qmi8658_init() ? 1 : 0;
    s_last_act_ms = now_ms();
    app_set_hidden(s_layer, 0);
    start_melt();
    if (!s_tm) s_tm = lv_timer_create(on_timer, 25, NULL);
    else lv_timer_resume(s_tm);
    ESP_LOGI(TAG, "Bleigiessen aktiv (IMU=%s)", s_imu_ok ? "OK" : "FEHLER");
}

static void lead_leave(void) {
    s_active = 0;
    if (s_tm) lv_timer_pause(s_tm);
    app_set_hidden(s_layer, 1);
    app_set_hidden(s_tap_hit, 1);
    app_set_hidden(s_again_btn, 1);
    if (s_fig_buf) {
        lv_image_set_src(s_fig_img, NULL);
        free(s_fig_buf);
        s_fig_buf = NULL;
    }
}

static void lead_side_key(int dir) {
    if (!s_active) return;
    if (dir > 0) {
        if (s_state == LEAD_ST_REVEAL) start_melt();
        else on_tap(NULL);
    }
}

const AppDesc k_lead_pouring_app = {
    .id = "lead_pour",
    .title_de = "Bleigiessen",
    .title_en = "Oracle Cast",
    .subtitle_de = "Silvester-Orakel",
    .subtitle_en = "New Year Oracle",
    .accent = 0,
    .init = lead_init,
    .enter = lead_enter,
    .leave = lead_leave,
    .on_side_key = lead_side_key,
    .tick = NULL,
};
