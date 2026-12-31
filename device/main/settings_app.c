#include "settings_app.h"

#include "app_audio.h"
#include "app_host.h"
#include "app_lang.h"
#include "esp_log.h"
#include "lvgl.h"

#include <stdint.h>
#include <stdio.h>

static const char *TAG = "settings";

#define PULL_DOWN_PX 30
#define PULL_UP_PX   34

static int s_open = 0;
static int s_in_game = 0;

/* Swipe-Erkennung */
static int s_pull_drag = 0;
static int32_t s_pull_sx = 0, s_pull_sy = 0;
static int s_close_drag = 0;
static int32_t s_close_sx = 0, s_close_sy = 0;

/* Permanenter Dezenter Griff & Swipe-Down-Trigger-Zonen auf lv_layer_top() */
static lv_obj_t *s_handle;
static lv_obj_t *s_pull_top;
static lv_obj_t *s_pull_bat;

/* Overlay-Backdrop & Bedienelemente auf lv_layer_top() */
static lv_obj_t *s_backdrop;
static lv_obj_t *s_title_lab;
static lv_obj_t *s_pause_chip;
static lv_obj_t *s_pause_lab;
static lv_obj_t *s_vol_val_lab;
static lv_obj_t *s_bright_val_lab;
static lv_obj_t *s_hint_lab;

static lv_obj_t *s_lang_btn;
static lv_obj_t *s_music_btn;
static lv_obj_t *s_snd_btn;
static lv_obj_t *s_vol_down_btn;
static lv_obj_t *s_vol_up_btn;
static lv_obj_t *s_bright_down_btn;
static lv_obj_t *s_bright_up_btn;
static lv_obj_t *s_close_btn;

static void render_settings(void) {
    if (!s_backdrop) {
        return;
    }

    lv_label_set_text(s_title_lab, app_tr("Einstellungen", "Settings"));
    lv_label_set_text(s_pause_lab, app_tr("PAUSIERT", "PAUSED"));
    app_set_hidden(s_pause_chip, !s_in_game);

    app_set_btn_text(s_lang_btn, app_tr("Sprache: Deutsch", "Language: English"));
    app_style_btn(s_lang_btn, 0);

    int mus_on = app_audio_is_music_enabled();
    app_set_btn_text(s_music_btn, mus_on ? app_tr("Musik: AN", "Music: ON")
                                         : app_tr("Musik: AUS", "Music: OFF"));
    app_style_btn(s_music_btn, mus_on ? 0 : 3);

    int snd_on = app_audio_is_enabled();
    app_set_btn_text(s_snd_btn, snd_on ? app_tr("Ton: AN", "Sound: ON")
                                       : app_tr("Ton: AUS", "Sound: OFF"));
    app_style_btn(s_snd_btn, snd_on ? 0 : 3);

    int vol = app_audio_get_volume();
    char vbuf[28];
    if (snd_on) {
        snprintf(vbuf, sizeof(vbuf), app_tr("Lautst.: %d%%", "Vol: %d%%"), vol);
    } else {
        snprintf(vbuf, sizeof(vbuf), "%s", app_tr("Lautst.: AUS", "Vol: OFF"));
    }
    lv_label_set_text(s_vol_val_lab, vbuf);
    app_style_btn(s_vol_down_btn, (snd_on && vol > 0) ? 0 : 3);
    app_style_btn(s_vol_up_btn, (snd_on && vol >= 100) ? 3 : 0);

    int bright = app_host_get_brightness();
    char bbuf[28];
    snprintf(bbuf, sizeof(bbuf), app_tr("Licht: %d%%", "Bright: %d%%"), bright);
    lv_label_set_text(s_bright_val_lab, bbuf);
    app_style_btn(s_bright_down_btn, (bright <= 20) ? 3 : 0);
    app_style_btn(s_bright_up_btn, (bright >= 100) ? 3 : 0);

    lv_label_set_text(s_hint_lab, app_tr("Dim: 1 Min. | Sleep: 3 Min.", "Dim: 1m | Sleep: 3m"));
    app_set_btn_text(s_close_btn, app_tr("Schliessen", "Close"));
    app_style_btn(s_close_btn, 1);
}

static void sync_trigger_zones(void) {
    if (!s_pull_top || !s_pull_bat) {
        return;
    }
    if (s_open) {
        app_set_hidden(s_handle, 1);
        app_set_hidden(s_pull_top, 1);
        app_set_hidden(s_pull_bat, 1);
        return;
    }
    app_set_hidden(s_handle, 0);
    app_set_hidden(s_pull_top, 0);
    if (s_in_game) {
        /* Im Spiel: schmaler Rand ganz oben (laesst < Menue bei y=20..44 frei)
         * + Bereich ueber der nicht-klickbaren Akku-Pill rechts. */
        lv_obj_set_size(s_pull_top, 240, 19);
        lv_obj_align(s_pull_top, LV_ALIGN_TOP_MID, 0, 0);
        lv_obj_set_size(s_pull_bat, 110, 46);
        lv_obj_align(s_pull_bat, LV_ALIGN_TOP_MID, 54, 0);
        app_set_hidden(s_pull_bat, 0);
    } else {
        /* Im Launcher: grosszuegige Zone oberhalb des Karussells (y < 88) */
        lv_obj_set_size(s_pull_top, 300, 72);
        lv_obj_align(s_pull_top, LV_ALIGN_TOP_MID, 0, 0);
        app_set_hidden(s_pull_bat, 1);
    }
}

void settings_drawer_refresh(void) {
    render_settings();
}

void settings_drawer_set_in_game(int in_game) {
    s_in_game = in_game ? 1 : 0;
    sync_trigger_zones();
    if (s_open) {
        render_settings();
    }
}

int settings_drawer_is_open(void) {
    return s_open;
}

void settings_drawer_open(void) {
    if (!s_backdrop || s_open || app_host_is_screen_off()) {
        return;
    }
    s_open = 1;
    s_pull_drag = 0;
    s_close_drag = 0;
    app_host_notify_activity();
    render_settings();
    sync_trigger_zones();
    app_set_hidden(s_backdrop, 0);
    lv_obj_move_foreground(s_backdrop);
    app_audio_play(APP_SFX_CLICK);
    ESP_LOGI(TAG, "Drawer geoeffnet (in_game=%d, Vol=%d%%, Licht=%d%%, Sprache=%s)",
             s_in_game, app_audio_get_volume(), app_host_get_brightness(),
             app_lang_is_en() ? "EN" : "DE");
}

void settings_drawer_close(void) {
    if (!s_backdrop || !s_open) {
        return;
    }
    s_open = 0;
    s_pull_drag = 0;
    s_close_drag = 0;
    app_set_hidden(s_backdrop, 1);
    sync_trigger_zones();
    app_host_notify_activity();
    ESP_LOGI(TAG, "Drawer geschlossen");
}

static void on_pull_touch(lv_event_t *e) {
    if (s_open || app_host_is_screen_off()) {
        s_pull_drag = 0;
        return;
    }
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt = {0, 0};
    if (indev) {
        lv_indev_get_point(indev, &pt);
    }

    if (code == LV_EVENT_PRESSED) {
        s_pull_drag = 1;
        s_pull_sx = pt.x;
        s_pull_sy = pt.y;
        return;
    }
    if (code == LV_EVENT_PRESSING) {
        if (!s_pull_drag) return;
        int32_t dx = pt.x - s_pull_sx;
        int32_t dy = pt.y - s_pull_sy;
        int32_t adx = (dx < 0) ? -dx : dx;
        if (dy >= PULL_DOWN_PX && dy > adx) {
            s_pull_drag = 0;
            settings_drawer_open();
        }
        return;
    }
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_pull_drag = 0;
    }
}

static void on_backdrop_touch(lv_event_t *e) {
    if (!s_open) {
        s_close_drag = 0;
        return;
    }
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt = {0, 0};
    if (indev) {
        lv_indev_get_point(indev, &pt);
    }

    if (code == LV_EVENT_PRESSED) {
        app_host_notify_activity();
        s_close_drag = 1;
        s_close_sx = pt.x;
        s_close_sy = pt.y;
        return;
    }
    if (code == LV_EVENT_PRESSING) {
        if (!s_close_drag) return;
        int32_t dx = pt.x - s_close_sx;
        int32_t dy = pt.y - s_close_sy;
        int32_t adx = (dx < 0) ? -dx : dx;
        if (dy <= -PULL_UP_PX && (-dy) > adx) {
            s_close_drag = 0;
            app_audio_play(APP_SFX_CLICK);
            settings_drawer_close();
        }
        return;
    }
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_close_drag = 0;
    }
}

static void on_lang_btn(lv_event_t *e) {
    (void)e;
    if (!s_open) return;
    app_host_notify_activity();
    app_audio_play(APP_SFX_CLICK);
    (void)app_lang_toggle();
    app_host_refresh_lang();
    render_settings();
}

static void on_music_btn(lv_event_t *e) {
    (void)e;
    if (!s_open) return;
    app_host_notify_activity();
    (void)app_audio_toggle_music();
    render_settings();
}

static void on_snd_btn(lv_event_t *e) {
    (void)e;
    if (!s_open) return;
    app_host_notify_activity();
    (void)app_audio_toggle();
    render_settings();
}

static void on_vol_btn(lv_event_t *e) {
    if (!s_open) return;
    app_host_notify_activity();
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    (void)app_audio_volume_step(delta);
    render_settings();
}

static void on_bright_btn(lv_event_t *e) {
    if (!s_open) return;
    app_host_notify_activity();
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    (void)app_host_step_brightness(delta);
    render_settings();
}

static void on_close_btn(lv_event_t *e) {
    (void)e;
    if (!s_open) return;
    app_audio_play(APP_SFX_CLICK);
    settings_drawer_close();
}

static void bind_pull_events(lv_obj_t *o) {
    lv_obj_add_event_cb(o, on_pull_touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(o, on_pull_touch, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(o, on_pull_touch, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(o, on_pull_touch, LV_EVENT_PRESS_LOST, NULL);
}

void settings_drawer_init(void) {
    lv_obj_t *top = lv_layer_top();

    /* Dezenter goldener Griff ganz oben am Rand */
    s_handle = lv_obj_create(top);
    lv_obj_remove_style_all(s_handle);
    lv_obj_set_size(s_handle, 46, 4);
    lv_obj_set_style_radius(s_handle, 2, 0);
    lv_obj_set_style_bg_color(s_handle, lv_color_make(232, 194, 102), 0);
    lv_obj_set_style_bg_opa(s_handle, LV_OPA_70, 0);
    lv_obj_align(s_handle, LV_ALIGN_TOP_MID, 0, 5);
    lv_obj_set_clickable(s_handle, false);

    /* Zwei nicht-ueberlappende transparente Swipe-Down-Zonen */
    s_pull_top = lv_obj_create(top);
    lv_obj_remove_style_all(s_pull_top);
    lv_obj_set_clickable(s_pull_top, true);
    lv_obj_set_scrollable(s_pull_top, false);
    bind_pull_events(s_pull_top);

    s_pull_bat = lv_obj_create(top);
    lv_obj_remove_style_all(s_pull_bat);
    lv_obj_set_clickable(s_pull_bat, true);
    lv_obj_set_scrollable(s_pull_bat, false);
    bind_pull_events(s_pull_bat);

    /* Vollbild-Drawer-Overlay (blockt alle Taps darunter & schliesst per Swipe-Up) */
    s_backdrop = lv_obj_create(top);
    lv_obj_set_size(s_backdrop, 466, 466);
    lv_obj_center(s_backdrop);
    lv_obj_set_style_bg_color(s_backdrop, lv_color_make(10, 8, 16), 0);
    lv_obj_set_style_bg_opa(s_backdrop, LV_OPA_90, 0);
    lv_obj_set_style_radius(s_backdrop, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(s_backdrop, lv_color_make(224, 186, 98), 0);
    lv_obj_set_style_border_width(s_backdrop, 2, 0);
    lv_obj_set_style_pad_all(s_backdrop, 0, 0);
    lv_obj_set_scrollable(s_backdrop, false);
    lv_obj_set_clickable(s_backdrop, true);
    lv_obj_add_event_cb(s_backdrop, on_backdrop_touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_backdrop, on_backdrop_touch, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_backdrop, on_backdrop_touch, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_backdrop, on_backdrop_touch, LV_EVENT_PRESS_LOST, NULL);
    app_set_hidden(s_backdrop, 1);

    /* Kleiner Griff oben im offenen Overlay als Swipe-Up-Hinweis */
    lv_obj_t *in_handle = lv_obj_create(s_backdrop);
    lv_obj_remove_style_all(in_handle);
    lv_obj_set_size(in_handle, 54, 4);
    lv_obj_set_style_radius(in_handle, 2, 0);
    lv_obj_set_style_bg_color(in_handle, lv_color_make(224, 186, 98), 0);
    lv_obj_set_style_bg_opa(in_handle, LV_OPA_60, 0);
    lv_obj_align(in_handle, LV_ALIGN_TOP_MID, 0, 12);
    lv_obj_set_clickable(in_handle, false);

    lv_obj_t *hdr = app_make_chip(s_backdrop, 1);
    lv_obj_align(hdr, LV_ALIGN_TOP_MID, 0, 32);
    s_title_lab = lv_label_create(hdr);
    lv_obj_set_style_text_font(s_title_lab, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_title_lab, lv_color_make(255, 224, 132), 0);
    lv_obj_center(s_title_lab);

    s_pause_chip = app_make_chip(s_backdrop, 1);
    lv_obj_set_style_bg_color(s_pause_chip, lv_color_make(76, 46, 18), 0);
    lv_obj_set_style_border_color(s_pause_chip, lv_color_make(255, 206, 96), 0);
    lv_obj_set_style_pad_hor(s_pause_chip, 12, 0);
    lv_obj_set_style_pad_ver(s_pause_chip, 2, 0);
    lv_obj_align(s_pause_chip, LV_ALIGN_TOP_MID, 0, 68);
    s_pause_lab = lv_label_create(s_pause_chip);
    lv_obj_set_style_text_font(s_pause_lab, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_pause_lab, lv_color_make(255, 232, 160), 0);
    lv_obj_center(s_pause_lab);
    app_set_hidden(s_pause_chip, 1);

    /* Sprache */
    s_lang_btn = app_make_btn(s_backdrop, "Sprache: Deutsch", on_lang_btn, NULL);
    lv_obj_set_size(s_lang_btn, 264, 42);
    lv_obj_align(s_lang_btn, LV_ALIGN_TOP_MID, 0, 102);
    lv_obj_set_ext_click_area(s_lang_btn, 6);

    /* Musik & Ton (nebeneinander) */
    s_music_btn = app_make_btn(s_backdrop, "Musik: AN", on_music_btn, NULL);
    lv_obj_set_size(s_music_btn, 134, 42);
    lv_obj_align(s_music_btn, LV_ALIGN_TOP_MID, -71, 154);
    lv_obj_set_ext_click_area(s_music_btn, 3);

    s_snd_btn = app_make_btn(s_backdrop, "Ton: AN", on_snd_btn, NULL);
    lv_obj_set_size(s_snd_btn, 134, 42);
    lv_obj_align(s_snd_btn, LV_ALIGN_TOP_MID, 71, 154);
    lv_obj_set_ext_click_area(s_snd_btn, 3);

    /* Lautstaerke */
    s_vol_down_btn = app_make_btn(s_backdrop, "-", on_vol_btn, (void *)(intptr_t)-20);
    lv_obj_set_size(s_vol_down_btn, 54, 42);
    lv_obj_align(s_vol_down_btn, LV_ALIGN_TOP_MID, -106, 208);
    lv_obj_set_ext_click_area(s_vol_down_btn, 6);
    {
        lv_obj_t *lab = lv_obj_get_child(s_vol_down_btn, 0);
        if (lab) lv_obj_set_style_text_font(lab, &lv_font_montserrat_20, 0);
    }

    lv_obj_t *vol_chip = app_make_chip(s_backdrop, 1);
    lv_obj_set_size(vol_chip, 146, 42);
    lv_obj_set_style_pad_all(vol_chip, 0, 0);
    lv_obj_align(vol_chip, LV_ALIGN_TOP_MID, 0, 208);
    s_vol_val_lab = lv_label_create(vol_chip);
    lv_obj_set_style_text_font(s_vol_val_lab, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_vol_val_lab, lv_color_make(248, 238, 214), 0);
    lv_obj_center(s_vol_val_lab);

    s_vol_up_btn = app_make_btn(s_backdrop, "+", on_vol_btn, (void *)(intptr_t)20);
    lv_obj_set_size(s_vol_up_btn, 54, 42);
    lv_obj_align(s_vol_up_btn, LV_ALIGN_TOP_MID, 106, 208);
    lv_obj_set_ext_click_area(s_vol_up_btn, 6);
    {
        lv_obj_t *lab = lv_obj_get_child(s_vol_up_btn, 0);
        if (lab) lv_obj_set_style_text_font(lab, &lv_font_montserrat_20, 0);
    }

    /* Display-Helligkeit */
    s_bright_down_btn = app_make_btn(s_backdrop, "-", on_bright_btn, (void *)(intptr_t)-20);
    lv_obj_set_size(s_bright_down_btn, 54, 42);
    lv_obj_align(s_bright_down_btn, LV_ALIGN_TOP_MID, -106, 262);
    lv_obj_set_ext_click_area(s_bright_down_btn, 6);
    {
        lv_obj_t *lab = lv_obj_get_child(s_bright_down_btn, 0);
        if (lab) lv_obj_set_style_text_font(lab, &lv_font_montserrat_20, 0);
    }

    lv_obj_t *br_chip = app_make_chip(s_backdrop, 1);
    lv_obj_set_size(br_chip, 146, 42);
    lv_obj_set_style_pad_all(br_chip, 0, 0);
    lv_obj_align(br_chip, LV_ALIGN_TOP_MID, 0, 262);
    s_bright_val_lab = lv_label_create(br_chip);
    lv_obj_set_style_text_font(s_bright_val_lab, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_bright_val_lab, lv_color_make(248, 238, 214), 0);
    lv_obj_center(s_bright_val_lab);

    s_bright_up_btn = app_make_btn(s_backdrop, "+", on_bright_btn, (void *)(intptr_t)20);
    lv_obj_set_size(s_bright_up_btn, 54, 42);
    lv_obj_align(s_bright_up_btn, LV_ALIGN_TOP_MID, 106, 262);
    lv_obj_set_ext_click_area(s_bright_up_btn, 6);
    {
        lv_obj_t *lab = lv_obj_get_child(s_bright_up_btn, 0);
        if (lab) lv_obj_set_style_text_font(lab, &lv_font_montserrat_20, 0);
    }

    /* Status-Hinweis */
    lv_obj_t *hint_chip = app_make_chip(s_backdrop, 0);
    lv_obj_align(hint_chip, LV_ALIGN_TOP_MID, 0, 320);
    s_hint_lab = lv_label_create(hint_chip);
    lv_obj_set_style_text_font(s_hint_lab, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_hint_lab, lv_color_make(198, 186, 162), 0);
    lv_obj_center(s_hint_lab);

    /* Schliessen-Button */
    s_close_btn = app_make_btn(s_backdrop, "Schliessen", on_close_btn, NULL);
    lv_obj_set_size(s_close_btn, 180, 42);
    lv_obj_align(s_close_btn, LV_ALIGN_TOP_MID, 0, 376);
    lv_obj_set_ext_click_area(s_close_btn, 10);

    s_open = 0;
    s_in_game = 0;
    render_settings();
    sync_trigger_zones();
}
