#pragma once

/* Swipe-Down-Einstellungs-Overlay auf lv_layer_top() (pausiert laufende Spiele) */
void settings_drawer_init(void);
void settings_drawer_open(void);
void settings_drawer_close(void);
int settings_drawer_is_open(void);
void settings_drawer_set_in_game(int in_game);
void settings_drawer_refresh(void);
