#pragma once

typedef enum {
    APP_SFX_NONE = 0,
    APP_SFX_CLICK,
    APP_SFX_DICE_ROLL,
    APP_SFX_NAT20,
    APP_SFX_NAT1,
    APP_SFX_M8_REVEAL,
    APP_SFX_M8_LEGENDARY,
    APP_SFX_HIT,
    APP_SFX_CRIT,
    APP_SFX_BLOCK,
    APP_SFX_POTION,
    APP_SFX_COINS,
    APP_SFX_LEVEL_UP,
    APP_SFX_GAME_OVER,
    APP_SFX_WALL_BUMP,
    APP_SFX_TRAP,
    APP_SFX_PORTAL,
    APP_SFX_LOCK_PIN,
    APP_SFX_LOCK_BREAK,
    APP_SFX_LOCK_OPEN,
    APP_SFX_KAISER_FANFARE,
    APP_SFX_KAISER_BAD,
    APP_SFX_PUCK_HIT,
    APP_SFX_PUCK_GOAL,
    APP_SFX_SWORD_CLANG,
    APP_SFX_GOBLIN_BUILD,
    APP_SFX_GOBLIN_SAVE,
    APP_SFX_ANVIL,
    APP_SFX_BUBBLE,
    APP_SFX_BOW_SHOT,
    APP_SFX_ARROW_HIT,
    APP_SFX_RUNE_1,
    APP_SFX_RUNE_2,
    APP_SFX_RUNE_3,
    APP_SFX_RUNE_4,
    APP_SFX_RUNE_5,
    APP_SFX_RUNE_6,
    APP_SFX_ORB_TICK,
    APP_SFX_ORB_BOOM,
    APP_SFX_WING_FLAP,
    APP_SFX_LEAD_SIZZLE,
    APP_SFX_WYRM_EAT,
    APP_SFX_THEREMIN_LOCK
} AppSfx;

typedef enum {
    APP_BGM_MENU = 0,
    APP_BGM_DUNGEON,
    APP_BGM_DICE,
    APP_BGM_MAGIC8,
    APP_BGM_MAZE,
    APP_BGM_LOCKPICK,
    APP_BGM_KAISER,
    APP_BGM_PUCK,
    APP_BGM_DUEL,
    APP_BGM_GOBLINS,
    APP_BGM_TILTPONG,
    APP_BGM_FORGE,
    APP_BGM_ALCHEMY,
    APP_BGM_ARCHERY,
    APP_BGM_DODGER,
    APP_BGM_ECHO,
    APP_BGM_ORB,
    APP_BGM_RUNEORBS,
    APP_BGM_DRAGON,
    APP_BGM_LEAD,
    APP_BGM_WYRM,
    APP_BGM_THEREMIN,
    APP_BGM_COUNT
} AppBgmTrack;

typedef enum {
    APP_SYNTH_WAVE_CLASSIC = 0,
    APP_SYNTH_WAVE_CRYSTAL = 1,
    APP_SYNTH_WAVE_ORGAN   = 2,
    APP_SYNTH_WAVE_SYNTH   = 3,
    APP_SYNTH_WAVE_COUNT   = 4
} AppSynthWave;

/* Initialisiert NVS-Tonstatus, ES8311-Codec (I2S) und den FreeRTOS-Audio-Task. */
void app_audio_init(void);

/* Nicht-blockierend: reiht einen synthetischen Soundeffekt ein. */
void app_audio_play(AppSfx sfx);

int app_audio_is_enabled(void);
void app_audio_set_enabled(int on);
int app_audio_toggle(void);

/* Lautstaerke in Prozent (0..100, Standard 60), dauerhaft in NVS gespeichert. */
int app_audio_get_volume(void);
void app_audio_set_volume(int pct);
int app_audio_volume_step(int delta_pct);

/* Getrennter Musik-Schalter (NVS), SFX laufen weiter wenn Musik AUS ist. */
int app_audio_is_music_enabled(void);
void app_audio_set_music_enabled(int on);
int app_audio_toggle_music(void);

/* Loopende Hintergrundmusik (respektiert Lautstaerke/Mute & Musik-Schalter). */
void app_audio_set_music(int on);
void app_audio_set_music_track(AppBgmTrack track);
int app_audio_is_music_active(void);

/* Musik-Pegel relativ zur Nutzerlautstaerke (0..100 %, z. B. 28 beim Dimmen). */
void app_audio_set_music_duck(int pct);

/* Kontinuierlicher Echtzeit-Synthesizer (z. B. Aether-Theremin).
 * exclusive=1 pausiert die BGM sauber, solange das Instrument aktiv ist. */
void app_audio_synth_set_exclusive(int on);
void app_audio_synth_set(int active, float freq_hz, float amp, float timbre,
                         float vib_depth, AppSynthWave wave);
void app_audio_synth_play_cue(float freq_hz, int ms, float amp);
void app_audio_synth_stop(void);
