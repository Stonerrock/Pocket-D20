#include "app_audio.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#else
#include "bsp/esp-bsp.h"
#include "esp_codec_dev.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#endif
#include "esp_log.h"
#include "nvs.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

static const char *TAG = "app_audio";
static const char *NVS_NS = "pocket_cfg";
static const char *NVS_KEY = "snd";
static const char *NVS_KEY_VOL = "vol";
static const char *NVS_KEY_BGM = "bgm";

#define AUDIO_SR            22050
#define AUDIO_VOL_DEF       60
#define AUDIO_CHUNK         256
#define AUDIO_TWO_PI        6.2831853f
#define AUDIO_IDLE_MUTE_CH  130 /* ~1.5s stille Null-Samples vor I2C-Mute (verhindert Stottern) */

typedef enum {
    WAVE_SINE = 0,
    WAVE_TRI,
    WAVE_WARM_SQ,
    WAVE_NOISE,
    WAVE_BELL
} WaveKind;

#ifndef __EMSCRIPTEN__
static esp_codec_dev_handle_t s_spk = NULL;
static QueueHandle_t s_q = NULL;
#endif
static volatile int s_enabled = 1;
static volatile int s_music_enabled = 1;
static volatile int s_vol = AUDIO_VOL_DEF;
static volatile int s_vol_dirty = 1;
#ifndef __EMSCRIPTEN__
static int s_muted = 1;
#endif
static uint32_t s_noise_seed = 0x13579BDFu;
static volatile int s_bgm_wanted = 0;
static volatile int s_bgm_reset = 0;
static volatile int s_bgm_track = APP_BGM_MENU;
static int s_bgm_step = 0;
static volatile float s_bgm_target_duck = 1.0f;
static float s_bgm_duck = 0.0f;
static int s_bgm_sample_idx = 0;
static int s_bgm_step_total = 0;
static float s_bgm_drum_ph = 0.0f;

typedef struct {
    float f0;
    float f1;
    int ms;
    float amp; /* <= 0.0f bedeutet Stille-Pause */
    WaveKind wave;
    float decay;
} SfxStep;

typedef struct {
    SfxStep steps[8];
    int count;
    int cur;
    int sample_idx;
    int total_samples;
    float ph;
    float ph2;
    int active;
} SfxVoice;

static SfxVoice s_sfx_v[2];
static int s_sfx_rr = 0;

/* Kontinuierlicher Echtzeit-Synthesizer (Theremin) + Referenz-Cue */
static volatile int s_synth_exclusive = 0;
static volatile int s_synth_active = 0;
static volatile float s_synth_freq_tgt = 440.0f;
static volatile float s_synth_amp_tgt = 0.0f;
static volatile float s_synth_timbre_tgt = 0.35f;
static volatile float s_synth_vib_tgt = 0.15f;
static volatile int s_synth_wave = APP_SYNTH_WAVE_CLASSIC;

static float s_synth_freq_cur = 440.0f;
static float s_synth_amp_cur = 0.0f;
static float s_synth_timbre_cur = 0.35f;
static float s_synth_vib_cur = 0.15f;
static float s_synth_ph = 0.0f;
static float s_synth_ph2 = 0.0f;
static float s_synth_lfo_ph = 0.0f;

static volatile int s_cue_req = 0;
static volatile float s_cue_req_freq = 440.0f;
static volatile float s_cue_req_amp = 0.25f;
static volatile int s_cue_req_samples = 0;
static int s_cue_active = 0;
static int s_cue_idx = 0;
static int s_cue_total = 1;
static float s_cue_freq = 440.0f;
static float s_cue_amp = 0.25f;
static float s_cue_ph = 0.0f;
static float s_cue_ph2 = 0.0f;

/* ============================================================================
 * MENUE-HINTERGRUNDMUSIK: 64-Step Heavy-Metal / Dungeon-Synth (E-Moll/Phrygisch)
 * 8 Takte x 8 Achtel (~160 BPM -> 188 ms/Step), 100% eigene Komposition
 * ========================================================================== */

#define BGM_STEP_MS     188
#define BGM_PM          0x01u /* Palm-muted Staccato-Chug */
#define BGM_HOLD        0x02u /* Laengerer Sustain */
#define BGM_DRUM_MASK   0x0Cu
#define BGM_KICK        0x04u
#define BGM_SNARE       0x08u
#define BGM_HAT         0x0Cu

typedef struct {
    uint16_t bass_hz;
    uint16_t lead_hz;
    uint8_t flags;
} BgmStep;

/* Frequenzen (gerundet, gut hoerbar auf kleinem Speaker: Bass C3..C4 + Quinte) */
#define N_C3   131
#define N_D3   147
#define N_DS3  156
#define N_E3   165
#define N_F3   175
#define N_FS3  185
#define N_G3   196
#define N_A3   220
#define N_B3   247

#define N_G4   392
#define N_A4   440
#define N_B4   494
#define N_C5   523
#define N_D5   587
#define N_DS5  622
#define N_E5   659
#define N_FS5  740
#define N_G5   784
#define N_A5   880
#define N_B5   988
#define N_FS4  370

static const BgmStep k_bgm_seq[] = {
    /* Takt 1: Treibendes E3-Pedalton-Chug */
    {N_E3, 0,     BGM_PM | BGM_KICK},
    {N_E3, 0,     BGM_PM | BGM_HAT},
    {N_E3, 0,     BGM_PM | BGM_SNARE},
    {N_G3, 0,     BGM_PM | BGM_HAT},
    {N_E3, 0,     BGM_PM | BGM_KICK},
    {N_A3, 0,     BGM_PM | BGM_HAT},
    {N_F3, 0,     BGM_PM | BGM_SNARE},
    {N_B3, 0,     BGM_PM | BGM_HAT},
    /* Takt 2: Dramatischer Lead-Einstieg (E5-D5-C5-B4) */
    {N_E3, N_E5,  BGM_PM | BGM_KICK},
    {N_E3, N_E5,  BGM_PM | BGM_HAT},
    {N_E3, N_D5,  BGM_PM | BGM_SNARE},
    {N_G3, N_D5,  BGM_PM | BGM_HAT},
    {N_E3, N_C5,  BGM_PM | BGM_KICK},
    {N_A3, N_C5,  BGM_PM | BGM_HAT},
    {N_B3, N_B4,  BGM_HOLD | BGM_SNARE},
    {N_B3, N_B4,  BGM_PM | BGM_HAT},

    /* Takt 3: Epische Dungeon-Melodie I (E3 -> C3) */
    {N_E3, N_E5,  BGM_PM | BGM_KICK},
    {N_E3, N_B4,  BGM_PM | BGM_HAT},
    {N_E3, N_C5,  BGM_PM | BGM_SNARE},
    {N_E3, N_D5,  BGM_PM | BGM_HAT},
    {N_C3, N_C5,  BGM_PM | BGM_KICK},
    {N_C3, N_B4,  BGM_PM | BGM_HAT},
    {N_C3, N_A4,  BGM_PM | BGM_SNARE},
    {N_C3, N_G4,  BGM_PM | BGM_HAT},
    /* Takt 4: Epische Dungeon-Melodie II (D3 -> E3) */
    {N_D3, N_A4,  BGM_PM | BGM_KICK},
    {N_D3, N_B4,  BGM_PM | BGM_HAT},
    {N_D3, N_C5,  BGM_PM | BGM_SNARE},
    {N_D3, N_A4,  BGM_PM | BGM_HAT},
    {N_E3, N_B4,  BGM_HOLD | BGM_KICK},
    {N_E3, N_B4,  BGM_HOLD | BGM_HAT},
    {N_E3, N_B4,  BGM_PM | BGM_SNARE},
    {N_E3, 0,     BGM_PM | BGM_HAT},

    /* Takt 5: Harmonisch-Moll-Steigerung I (C3 -> D3) */
    {N_C3, N_E5,  BGM_PM | BGM_KICK},
    {N_C3, N_G5,  BGM_PM | BGM_HAT},
    {N_C3, N_FS5, BGM_PM | BGM_SNARE},
    {N_C3, N_E5,  BGM_PM | BGM_HAT},
    {N_D3, N_D5,  BGM_PM | BGM_KICK},
    {N_D3, N_FS5, BGM_PM | BGM_HAT},
    {N_D3, N_E5,  BGM_PM | BGM_SNARE},
    {N_D3, N_D5,  BGM_PM | BGM_HAT},
    /* Takt 6: Harmonisch-Moll-Steigerung II (B3 -> D#3 / F#3) */
    {N_B3, N_B4,  BGM_PM | BGM_KICK},
    {N_B3, N_DS5, BGM_PM | BGM_HAT},
    {N_B3, N_FS5, BGM_PM | BGM_SNARE},
    {N_B3, N_B5,  BGM_PM | BGM_HAT},
    {N_DS3, N_A5, BGM_PM | BGM_KICK},
    {N_DS3, N_G5, BGM_PM | BGM_HAT},
    {N_FS3, N_FS5, BGM_HOLD | BGM_SNARE},
    {N_FS3, N_DS5, BGM_PM | BGM_HAT},

    /* Takt 7: Galopp-Hoehepunkt (E3 -> A3) */
    {N_E3, N_E5,  BGM_PM | BGM_KICK},
    {N_E3, N_E5,  BGM_PM | BGM_KICK},
    {N_E3, N_G5,  BGM_PM | BGM_SNARE},
    {N_E3, N_FS5, BGM_PM | BGM_HAT},
    {N_A3, N_E5,  BGM_PM | BGM_KICK},
    {N_A3, N_D5,  BGM_PM | BGM_HAT},
    {N_A3, N_C5,  BGM_PM | BGM_SNARE},
    {N_A3, N_B4,  BGM_PM | BGM_HAT},
    /* Takt 8: Phrygischer Turnaround (F3 -> B3 / D#3) */
    {N_F3, N_C5,  BGM_PM | BGM_KICK},
    {N_F3, N_B4,  BGM_PM | BGM_HAT},
    {N_F3, N_A4,  BGM_PM | BGM_SNARE},
    {N_F3, N_G4,  BGM_PM | BGM_HAT},
    {N_B3, N_FS4, BGM_PM | BGM_KICK},
    {N_DS3, N_DS5, BGM_PM | BGM_KICK},
    {N_E3, N_E5,  BGM_HOLD | BGM_SNARE},
    {N_B3, 0,     BGM_PM | BGM_HAT},
};

#define BGM_LEN ((int)(sizeof(k_bgm_seq) / sizeof(k_bgm_seq[0])))

/* Zusaetzliche Noten fuer die 10 individuellen Spiel-Melodien */
#define N_G2   98
#define N_F4   349
#define N_E4   330
#define N_D4   294
#define N_C4   262
#define N_DS4  311
#define N_GS4  415
#define N_AS4  466
#define N_CS5  554
#define N_F5   698
#define N_GS5  831
#define N_AS5  932
#define N_C6   1047

/* 1. Dungeon D20: Heroisches D-Moll RPG-Abenteuer (32 Steps) */
static const BgmStep k_bgm_dungeon[] = {
    {N_D3, N_D5,  BGM_PM|BGM_KICK}, {N_D3, 0,     BGM_PM|BGM_HAT},
    {N_D3, N_F5,  BGM_PM|BGM_SNARE},{N_D3, N_E5,  BGM_PM|BGM_HAT},
    {N_A3, N_A4,  BGM_PM|BGM_KICK}, {N_A3, N_D5,  BGM_PM|BGM_HAT},
    {N_G3, N_E5,  BGM_HOLD|BGM_SNARE},{N_G3, 0,   BGM_PM|BGM_HAT},
    {N_F3, N_F5,  BGM_PM|BGM_KICK}, {N_F3, N_G5,  BGM_PM|BGM_HAT},
    {N_F3, N_A5,  BGM_HOLD|BGM_SNARE},{N_F3, N_G5,BGM_PM|BGM_HAT},
    {N_C3, N_E5,  BGM_PM|BGM_KICK}, {N_C3, N_D5,  BGM_PM|BGM_HAT},
    {N_D3, N_D5,  BGM_HOLD|BGM_SNARE},{N_D3, 0,   BGM_PM|BGM_HAT},
    {N_D3, N_A5,  BGM_PM|BGM_KICK}, {N_D3, N_G5,  BGM_PM|BGM_HAT},
    {N_D3, N_F5,  BGM_PM|BGM_SNARE},{N_C3, N_E5,  BGM_PM|BGM_HAT},
    {N_G3, N_D5,  BGM_PM|BGM_KICK}, {N_G3, N_E5,  BGM_PM|BGM_HAT},
    {N_A3, N_F5,  BGM_HOLD|BGM_SNARE},{N_A3, N_E5,BGM_PM|BGM_HAT},
    {N_F3, N_D5,  BGM_PM|BGM_KICK}, {N_G3, N_C5,  BGM_PM|BGM_HAT},
    {N_A3, N_CS5, BGM_HOLD|BGM_SNARE},{N_A3, N_E5,BGM_PM|BGM_HAT},
    {N_D3, N_D5,  BGM_HOLD|BGM_KICK},{N_D3, N_A4,  BGM_HOLD|BGM_HAT},
    {N_D3, N_D5,  BGM_HOLD|BGM_SNARE},{N_A3, 0,   BGM_PM|BGM_HAT},
};

/* 2. Dice Bag: Gemuetliche Tavernen-Laute (16 Steps) */
static const BgmStep k_bgm_dice[] = {
    {N_G3, N_G4,  BGM_HOLD|BGM_KICK}, {0,    N_B4,  BGM_PM|BGM_HAT},
    {N_D3, N_D5,  BGM_PM|BGM_SNARE},  {0,    N_B4,  BGM_PM|BGM_HAT},
    {N_F3, N_C5,  BGM_HOLD|BGM_KICK}, {0,    N_A4,  BGM_PM|BGM_HAT},
    {N_C3, N_G4,  BGM_PM|BGM_SNARE},  {0,    N_A4,  BGM_PM|BGM_HAT},
    {N_G3, N_B4,  BGM_HOLD|BGM_KICK}, {0,    N_D5,  BGM_PM|BGM_HAT},
    {N_E3, N_E5,  BGM_PM|BGM_SNARE},  {0,    N_D5,  BGM_PM|BGM_HAT},
    {N_D3, N_C5,  BGM_HOLD|BGM_KICK}, {N_D3, N_B4,  BGM_PM|BGM_HAT},
    {N_G3, N_G4,  BGM_HOLD|BGM_SNARE},{0,    0,     BGM_PM|BGM_HAT},
};

/* 3. Magic 8-Ball: Mystische Orakel-Glocken (16 Steps) */
static const BgmStep k_bgm_magic8[] = {
    {N_A3, N_E5,  BGM_HOLD}, {0,    N_A5,  BGM_HOLD},
    {0,    N_C5,  BGM_HOLD}, {0,    N_E5,  BGM_HOLD},
    {N_F3, N_C5,  BGM_HOLD}, {0,    N_F5,  BGM_HOLD},
    {0,    N_A4,  BGM_HOLD}, {0,    N_C5,  BGM_HOLD},
    {N_G3, N_D5,  BGM_HOLD}, {0,    N_G5,  BGM_HOLD},
    {0,    N_B4,  BGM_HOLD}, {0,    N_D5,  BGM_HOLD},
    {N_E3, N_E5,  BGM_HOLD}, {0,    N_GS5, BGM_HOLD},
    {N_A3, N_A5,  BGM_HOLD}, {0,    0,     0},
};

/* 4. Catacomb Maze: Geheimnisvolle Katakomben (32 Steps) */
static const BgmStep k_bgm_maze[] = {
    {N_C3, N_G4,  BGM_PM|BGM_HAT}, {0,    N_DS5, BGM_HOLD},
    {N_C3, 0,     BGM_PM|BGM_KICK},{0,    N_D5,  BGM_PM|BGM_HAT},
    {N_DS3,N_G4,  BGM_PM|BGM_HAT}, {0,    N_C5,  BGM_HOLD},
    {N_D3, 0,     BGM_PM|BGM_KICK},{0,    N_B4,  BGM_PM|BGM_HAT},
    {N_C3, N_C5,  BGM_HOLD|BGM_KICK},{0,  N_G4,  BGM_PM|BGM_HAT},
    {N_G3, N_DS5, BGM_PM|BGM_SNARE},{0,   N_D5,  BGM_PM|BGM_HAT},
    {N_F3, N_C5,  BGM_HOLD|BGM_KICK},{0,  N_GS4, BGM_PM|BGM_HAT},
    {N_G3, N_G4,  BGM_HOLD|BGM_SNARE},{0, 0,     BGM_PM|BGM_HAT},
    {N_C3, N_C5,  BGM_PM|BGM_KICK}, {N_C3, N_D5, BGM_PM|BGM_HAT},
    {N_DS3,N_DS5, BGM_PM|BGM_SNARE},{0,   N_G5,  BGM_PM|BGM_HAT},
    {N_F3, N_F5,  BGM_HOLD|BGM_KICK},{0,  N_DS5, BGM_PM|BGM_HAT},
    {N_G3, N_D5,  BGM_HOLD|BGM_SNARE},{0, N_C5,  BGM_PM|BGM_HAT},
    {N_DS3,N_DS5, BGM_PM|BGM_KICK},{0,    N_C5,  BGM_PM|BGM_HAT},
    {N_D3, N_B4,  BGM_PM|BGM_SNARE},{0,   N_G4,  BGM_PM|BGM_HAT},
    {N_C3, N_C5,  BGM_HOLD|BGM_KICK},{0,  0,     0},
    {N_G3, N_D5,  BGM_PM|BGM_HAT}, {0,    N_B4,  BGM_PM|BGM_HAT},
};

/* 5. Lockpick-Ring: Spannungsvoller Schleicher-Groove (32 Steps) */
static const BgmStep k_bgm_lockpick[] = {
    {N_FS3,0,     BGM_PM|BGM_KICK}, {N_FS3,N_CS5, BGM_PM|BGM_HAT},
    {0,    0,     BGM_PM|BGM_HAT},  {N_FS3,N_A4,  BGM_PM|BGM_HAT},
    {N_FS3,0,     BGM_PM|BGM_SNARE},{0,    N_CS5, BGM_PM|BGM_HAT},
    {N_E3, 0,     BGM_PM|BGM_KICK}, {N_FS3,N_E5,  BGM_PM|BGM_HAT},
    {N_D3, 0,     BGM_PM|BGM_KICK}, {N_D3, N_D5,  BGM_PM|BGM_HAT},
    {0,    0,     BGM_PM|BGM_HAT},  {N_D3, N_A4,  BGM_PM|BGM_HAT},
    {N_E3, 0,     BGM_PM|BGM_SNARE},{0,    N_B4,  BGM_PM|BGM_HAT},
    {N_FS3,N_CS5, BGM_PM|BGM_KICK}, {0,    0,     BGM_PM|BGM_HAT},
    {N_FS3,N_A5,  BGM_PM|BGM_KICK}, {0,    N_GS5, BGM_PM|BGM_HAT},
    {N_FS3,N_FS5, BGM_PM|BGM_SNARE},{0,    N_CS5, BGM_PM|BGM_HAT},
    {N_D3, N_D5,  BGM_PM|BGM_KICK}, {0,    N_E5,  BGM_PM|BGM_HAT},
    {N_E3, N_FS5, BGM_PM|BGM_SNARE},{0,    N_E5,  BGM_PM|BGM_HAT},
    {N_D3, N_D5,  BGM_PM|BGM_KICK}, {0,    N_CS5, BGM_PM|BGM_HAT},
    {N_E3, N_B4,  BGM_PM|BGM_SNARE},{0,    N_GS4, BGM_PM|BGM_HAT},
    {N_FS3,N_A4,  BGM_HOLD|BGM_KICK},{0,   N_CS5, BGM_PM|BGM_HAT},
    {N_FS3,N_FS4, BGM_PM|BGM_SNARE},{0,    0,     BGM_PM|BGM_HAT},
};

/* 6. Pocket Kaiser: Hoefisch-mittelalterlicher Tanz in D-Dorisch (32 Steps) */
static const BgmStep k_bgm_kaiser[] = {
    {N_D3, N_D5,  BGM_HOLD|BGM_KICK},{0,   N_E5,  BGM_PM|BGM_HAT},
    {N_A3, N_F5,  BGM_PM|BGM_SNARE}, {0,   N_G5,  BGM_PM|BGM_HAT},
    {N_C3, N_E5,  BGM_HOLD|BGM_KICK},{0,   N_D5,  BGM_PM|BGM_HAT},
    {N_G3, N_C5,  BGM_PM|BGM_SNARE}, {0,   N_A4,  BGM_PM|BGM_HAT},
    {N_D3, N_B4,  BGM_HOLD|BGM_KICK},{0,   N_C5,  BGM_PM|BGM_HAT},
    {N_A3, N_D5,  BGM_HOLD|BGM_SNARE},{0,  N_E5,  BGM_PM|BGM_HAT},
    {N_G3, N_D5,  BGM_PM|BGM_KICK},  {0,   N_B4,  BGM_PM|BGM_HAT},
    {N_D3, N_A4,  BGM_HOLD|BGM_SNARE},{0,  0,     BGM_PM|BGM_HAT},
    {N_F3, N_A5,  BGM_HOLD|BGM_KICK},{0,   N_G5,  BGM_PM|BGM_HAT},
    {N_C3, N_F5,  BGM_PM|BGM_SNARE}, {0,   N_E5,  BGM_PM|BGM_HAT},
    {N_G3, N_D5,  BGM_HOLD|BGM_KICK},{0,   N_E5,  BGM_PM|BGM_HAT},
    {N_D3, N_F5,  BGM_HOLD|BGM_SNARE},{0,  N_D5,  BGM_PM|BGM_HAT},
    {N_C3, N_E5,  BGM_PM|BGM_KICK},  {0,   N_C5,  BGM_PM|BGM_HAT},
    {N_G3, N_D5,  BGM_PM|BGM_SNARE}, {0,   N_B4,  BGM_PM|BGM_HAT},
    {N_A3, N_CS5, BGM_HOLD|BGM_KICK},{0,   N_E5,  BGM_PM|BGM_HAT},
    {N_D3, N_D5,  BGM_HOLD|BGM_SNARE},{0,  0,     BGM_PM|BGM_HAT},
};

/* 7. Tavernen-Puck: Flottes E-Moll Arcade-Riff (32 Steps) */
static const BgmStep k_bgm_puck[] = {
    {N_E3, N_E5,  BGM_PM|BGM_KICK}, {N_E3, N_G5,  BGM_PM|BGM_HAT},
    {N_E3, N_B5,  BGM_PM|BGM_SNARE},{N_E3, N_G5,  BGM_PM|BGM_HAT},
    {N_C3, N_A5,  BGM_PM|BGM_KICK}, {N_C3, N_G5,  BGM_PM|BGM_HAT},
    {N_C3, N_E5,  BGM_PM|BGM_SNARE},{N_C3, N_C5,  BGM_PM|BGM_HAT},
    {N_D3, N_FS5, BGM_PM|BGM_KICK}, {N_D3, N_A5,  BGM_PM|BGM_HAT},
    {N_D3, N_G5,  BGM_PM|BGM_SNARE},{N_D3, N_FS5, BGM_PM|BGM_HAT},
    {N_B3, N_E5,  BGM_PM|BGM_KICK}, {N_B3, N_DS5, BGM_PM|BGM_HAT},
    {N_B3, N_FS5, BGM_PM|BGM_SNARE},{N_B3, N_B4,  BGM_PM|BGM_HAT},
    {N_E3, N_G5,  BGM_PM|BGM_KICK}, {N_E3, N_E5,  BGM_PM|BGM_HAT},
    {N_G3, N_B5,  BGM_PM|BGM_SNARE},{N_G3, N_A5,  BGM_PM|BGM_HAT},
    {N_A3, N_G5,  BGM_PM|BGM_KICK}, {N_A3, N_E5,  BGM_PM|BGM_HAT},
    {N_A3, N_A5,  BGM_PM|BGM_SNARE},{N_A3, N_G5,  BGM_PM|BGM_HAT},
    {N_C3, N_FS5, BGM_PM|BGM_KICK}, {N_C3, N_E5,  BGM_PM|BGM_HAT},
    {N_D3, N_D5,  BGM_PM|BGM_SNARE},{N_D3, N_FS5, BGM_PM|BGM_HAT},
    {N_E3, N_E5,  BGM_HOLD|BGM_KICK},{N_E3, N_B4, BGM_PM|BGM_HAT},
    {N_B3, N_DS5, BGM_PM|BGM_SNARE},{N_E3, N_E5,  BGM_PM|BGM_HAT},
};

/* 8. Schwert-Spott: Piratiger A-Moll Shanty-Jig (32 Steps) */
static const BgmStep k_bgm_duel[] = {
    {N_A3, N_E5,  BGM_PM|BGM_KICK}, {0,    N_A4,  BGM_PM|BGM_HAT},
    {N_A3, N_C5,  BGM_PM|BGM_SNARE},{0,    N_E5,  BGM_PM|BGM_HAT},
    {N_G3, N_D5,  BGM_PM|BGM_KICK}, {0,    N_B4,  BGM_PM|BGM_HAT},
    {N_G3, N_G4,  BGM_PM|BGM_SNARE},{0,    N_D5,  BGM_PM|BGM_HAT},
    {N_F3, N_C5,  BGM_PM|BGM_KICK}, {0,    N_A4,  BGM_PM|BGM_HAT},
    {N_F3, N_F5,  BGM_PM|BGM_SNARE},{0,    N_E5,  BGM_PM|BGM_HAT},
    {N_E3, N_D5,  BGM_PM|BGM_KICK}, {0,    N_C5,  BGM_PM|BGM_HAT},
    {N_E3, N_B4,  BGM_HOLD|BGM_SNARE},{0,  N_GS4, BGM_PM|BGM_HAT},
    {N_A3, N_A5,  BGM_PM|BGM_KICK}, {0,    N_G5,  BGM_PM|BGM_HAT},
    {N_C3, N_E5,  BGM_PM|BGM_SNARE},{0,    N_C5,  BGM_PM|BGM_HAT},
    {N_G3, N_D5,  BGM_PM|BGM_KICK}, {0,    N_E5,  BGM_PM|BGM_HAT},
    {N_D3, N_F5,  BGM_PM|BGM_SNARE},{0,    N_D5,  BGM_PM|BGM_HAT},
    {N_F3, N_E5,  BGM_PM|BGM_KICK}, {0,    N_C5,  BGM_PM|BGM_HAT},
    {N_G3, N_B4,  BGM_PM|BGM_SNARE},{0,    N_D5,  BGM_PM|BGM_HAT},
    {N_E3, N_GS5, BGM_PM|BGM_KICK}, {0,    N_E5,  BGM_PM|BGM_HAT},
    {N_A3, N_A5,  BGM_HOLD|BGM_SNARE},{0,  0,     BGM_PM|BGM_HAT},
};

/* 9. Mini-Goblins: Verspieltes Puzzle-Chiptune (32 Steps) */
static const BgmStep k_bgm_goblins[] = {
    {N_C3, N_C5,  BGM_PM|BGM_KICK}, {0,    N_E5,  BGM_PM|BGM_HAT},
    {N_G3, N_G5,  BGM_PM|BGM_SNARE},{0,    N_E5,  BGM_PM|BGM_HAT},
    {N_A3, N_A5,  BGM_PM|BGM_KICK}, {0,    N_G5,  BGM_PM|BGM_HAT},
    {N_E3, N_E5,  BGM_PM|BGM_SNARE},{0,    N_C5,  BGM_PM|BGM_HAT},
    {N_F3, N_F5,  BGM_PM|BGM_KICK}, {0,    N_A5,  BGM_PM|BGM_HAT},
    {N_C3, N_G5,  BGM_PM|BGM_SNARE},{0,    N_F5,  BGM_PM|BGM_HAT},
    {N_G3, N_D5,  BGM_PM|BGM_KICK}, {0,    N_F5,  BGM_PM|BGM_HAT},
    {N_G3, N_G5,  BGM_PM|BGM_SNARE},{0,    N_B4,  BGM_PM|BGM_HAT},
    {N_C3, N_E5,  BGM_PM|BGM_KICK}, {0,    N_C5,  BGM_PM|BGM_HAT},
    {N_A3, N_A4,  BGM_PM|BGM_SNARE},{0,    N_E5,  BGM_PM|BGM_HAT},
    {N_F3, N_D5,  BGM_PM|BGM_KICK}, {0,    N_F5,  BGM_PM|BGM_HAT},
    {N_G3, N_E5,  BGM_PM|BGM_SNARE},{0,    N_D5,  BGM_PM|BGM_HAT},
    {N_C3, N_G5,  BGM_PM|BGM_KICK}, {0,    N_A5,  BGM_PM|BGM_HAT},
    {N_F3, N_C6,  BGM_PM|BGM_SNARE},{0,    N_A5,  BGM_PM|BGM_HAT},
    {N_G3, N_G5,  BGM_PM|BGM_KICK}, {0,    N_B4,  BGM_PM|BGM_HAT},
    {N_C3, N_C5,  BGM_HOLD|BGM_SNARE},{0,  0,     BGM_PM|BGM_HAT},
};

/* 10. Schild-Duell: Treibendes G-Moll Synth-Pong (32 Steps) */
static const BgmStep k_bgm_tiltpong[] = {
    {N_G3, N_G5,  BGM_PM|BGM_KICK}, {N_G3, N_AS5, BGM_PM|BGM_HAT},
    {N_G3, N_G5,  BGM_PM|BGM_SNARE},{N_G3, N_D5,  BGM_PM|BGM_HAT},
    {N_DS3,N_DS5, BGM_PM|BGM_KICK}, {N_DS3,N_G5,  BGM_PM|BGM_HAT},
    {N_DS3,N_AS5, BGM_PM|BGM_SNARE},{N_DS3,N_G5,  BGM_PM|BGM_HAT},
    {N_F3, N_F5,  BGM_PM|BGM_KICK}, {N_F3, N_A5,  BGM_PM|BGM_HAT},
    {N_F3, N_C6,  BGM_PM|BGM_SNARE},{N_F3, N_A5,  BGM_PM|BGM_HAT},
    {N_D3, N_D5,  BGM_PM|BGM_KICK}, {N_D3, N_FS5, BGM_PM|BGM_HAT},
    {N_D3, N_A5,  BGM_PM|BGM_SNARE},{N_D3, N_D5,  BGM_PM|BGM_HAT},
    {N_G3, N_AS5, BGM_PM|BGM_KICK}, {N_G3, N_A5,  BGM_PM|BGM_HAT},
    {N_G3, N_G5,  BGM_PM|BGM_SNARE},{N_G3, N_F5,  BGM_PM|BGM_HAT},
    {N_C3, N_DS5, BGM_PM|BGM_KICK}, {N_C3, N_G5,  BGM_PM|BGM_HAT},
    {N_C3, N_C6,  BGM_PM|BGM_SNARE},{N_C3, N_AS5, BGM_PM|BGM_HAT},
    {N_D3, N_A5,  BGM_PM|BGM_KICK}, {N_D3, N_G5,  BGM_PM|BGM_HAT},
    {N_D3, N_FS5, BGM_PM|BGM_SNARE},{N_D3, N_D5,  BGM_PM|BGM_HAT},
    {N_G3, N_G5,  BGM_HOLD|BGM_KICK},{N_G3, N_D5, BGM_PM|BGM_HAT},
    {N_D3, N_FS5, BGM_PM|BGM_SNARE},{N_G3, N_G5,  BGM_PM|BGM_HAT},
};

/* 11. Glutschmiede: Schwerer Schmiede-Rhythmus in E-Moll (16 Steps) */
static const BgmStep k_bgm_forge[] = {
    {N_E3, 0,     BGM_PM|BGM_KICK},   {N_E3, 0,     BGM_PM|BGM_HAT},
    {N_B3, N_E4,  BGM_HOLD|BGM_SNARE},{0,    0,     BGM_PM|BGM_HAT},
    {N_E3, N_G4,  BGM_PM|BGM_KICK},   {N_E3, 0,     BGM_PM|BGM_HAT},
    {N_G3, N_FS4, BGM_HOLD|BGM_SNARE},{N_FS3,N_E4,  BGM_PM|BGM_HAT},
    {N_C3, N_C5,  BGM_PM|BGM_KICK},   {N_C3, 0,     BGM_PM|BGM_HAT},
    {N_D3, N_B4,  BGM_HOLD|BGM_SNARE},{0,    N_A4,  BGM_PM|BGM_HAT},
    {N_E3, N_G4,  BGM_PM|BGM_KICK},   {N_B3, N_FS4, BGM_PM|BGM_KICK},
    {N_E3, N_E4,  BGM_HOLD|BGM_SNARE},{0,    0,     BGM_PM|BGM_HAT},
};

/* 12. Alchemie-Kessel: Blubbernder Arkan-Walzer in D-Moll (16 Steps) */
static const BgmStep k_bgm_alchemy[] = {
    {N_D3, N_A4,  BGM_HOLD},          {0,    N_F5,  BGM_PM|BGM_HAT},
    {0,    N_D5,  BGM_PM},            {N_F3, N_C5,  BGM_HOLD|BGM_HAT},
    {0,    N_A4,  BGM_PM},            {N_A3, N_E5,  BGM_HOLD|BGM_HAT},
    {N_G3, N_D5,  BGM_HOLD},          {0,    N_AS4, BGM_PM|BGM_HAT},
    {0,    N_G5,  BGM_PM},            {N_F3, N_F5,  BGM_HOLD|BGM_HAT},
    {N_E3, N_CS5, BGM_HOLD},          {0,    N_E5,  BGM_PM|BGM_HAT},
    {N_D3, N_D5,  BGM_HOLD|BGM_KICK}, {0,    N_A5,  BGM_PM},
    {0,    N_F5,  BGM_HOLD},          {0,    0,     0},
};

/* 13. Bogen-Turnier: Ruhige Waldlaeufer-Harfe in A-Moll (16 Steps) */
static const BgmStep k_bgm_archery[] = {
    {N_A3, N_E5,  BGM_HOLD},          {0,    N_A5,  BGM_PM|BGM_HAT},
    {0,    N_G5,  BGM_PM},            {N_G3, N_E5,  BGM_HOLD|BGM_HAT},
    {0,    N_D5,  BGM_PM},            {N_F3, N_C5,  BGM_HOLD|BGM_HAT},
    {0,    N_F5,  BGM_PM},            {N_E3, N_E5,  BGM_HOLD|BGM_HAT},
    {N_A3, N_C5,  BGM_HOLD},          {0,    N_D5,  BGM_PM|BGM_HAT},
    {N_G3, N_E5,  BGM_HOLD},          {0,    N_G5,  BGM_PM|BGM_HAT},
    {N_F3, N_A5,  BGM_HOLD},          {N_E3, N_GS5, BGM_HOLD},
    {N_A3, N_A5,  BGM_HOLD},          {0,    0,     0},
};

/* 14. Feuerflucht: Schneller Action-Synth in F-Moll (16 Steps) */
static const BgmStep k_bgm_dodger[] = {
    {N_F3, N_F5,  BGM_PM|BGM_KICK},   {N_F3, N_GS5, BGM_PM|BGM_HAT},
    {N_F3, N_C6,  BGM_PM|BGM_SNARE},  {N_F3, N_GS5, BGM_PM|BGM_HAT},
    {N_DS3,N_DS5, BGM_PM|BGM_KICK},   {N_DS3,N_G5,  BGM_PM|BGM_HAT},
    {N_DS3,N_AS5, BGM_PM|BGM_SNARE},  {N_DS3,N_G5,  BGM_PM|BGM_HAT},
    {N_C3, N_E5,  BGM_PM|BGM_KICK},   {N_C3, N_G5,  BGM_PM|BGM_HAT},
    {N_C3, N_AS5, BGM_PM|BGM_SNARE},  {N_C3, N_G5,  BGM_PM|BGM_HAT},
    {N_F3, N_F5,  BGM_PM|BGM_KICK},   {N_DS3,N_DS5, BGM_PM|BGM_KICK},
    {N_C3, N_C5,  BGM_PM|BGM_SNARE},  {N_F3, N_F5,  BGM_PM|BGM_HAT},
};

/* 15. Runen-Echo: Geheimnisvoller Arkan-Loop in E-Moll (16 Steps) */
static const BgmStep k_bgm_echo[] = {
    {N_E3, N_B4,  BGM_HOLD},          {0,    N_E5,  BGM_PM|BGM_HAT},
    {0,    N_G5,  BGM_HOLD},          {N_C3, N_E5,  BGM_HOLD|BGM_HAT},
    {0,    N_D5,  BGM_PM},            {N_D3, N_A4,  BGM_HOLD|BGM_HAT},
    {0,    N_FS5, BGM_HOLD},          {0,    N_D5,  BGM_PM|BGM_HAT},
    {N_E3, N_G5,  BGM_HOLD},          {0,    N_FS5, BGM_PM|BGM_HAT},
    {0,    N_E5,  BGM_HOLD},          {N_B3, N_DS5, BGM_HOLD|BGM_HAT},
    {0,    N_FS5, BGM_PM},            {N_E3, N_B4,  BGM_HOLD|BGM_KICK},
    {0,    N_E5,  BGM_HOLD},          {0,    0,     0},
};

/* 16. Instabiler Kristall: Spannungsgeladener schneller Puls in D-Moll (16 Steps) */
static const BgmStep k_bgm_orb[] = {
    {N_D3, N_D5,  BGM_PM|BGM_KICK},   {N_D3, 0,     BGM_PM|BGM_HAT},
    {N_D3, N_F5,  BGM_PM|BGM_SNARE},  {N_D3, N_E5,  BGM_PM|BGM_HAT},
    {N_DS3,N_DS5, BGM_PM|BGM_KICK},   {N_DS3,0,     BGM_PM|BGM_HAT},
    {N_D3, N_A5,  BGM_PM|BGM_SNARE},  {N_A3, N_G5,  BGM_PM|BGM_HAT},
    {N_D3, N_F5,  BGM_PM|BGM_KICK},   {N_D3, N_E5,  BGM_PM|BGM_HAT},
    {N_C3, N_E5,  BGM_PM|BGM_SNARE},  {N_C3, N_C5,  BGM_PM|BGM_HAT},
    {N_AS4,0,     BGM_PM|BGM_KICK},   {N_A3, N_CS5, BGM_PM|BGM_KICK},
    {N_D3, N_D5,  BGM_PM|BGM_SNARE},  {N_A3, N_E5,  BGM_PM|BGM_HAT},
};

/* 17. Silberkugeln: Ruhige Fantasy-Laute / Kammermusik in G-Dur (16 Steps) */
static const BgmStep k_bgm_runeorbs[] = {
    {N_G3, N_D5,  BGM_HOLD},          {0,    N_B4,  BGM_PM|BGM_HAT},
    {0,    N_G4,  BGM_PM},            {N_D3, N_A4,  BGM_HOLD|BGM_HAT},
    {0,    N_FS4, BGM_PM},            {N_E3, N_B4,  BGM_HOLD|BGM_HAT},
    {0,    N_G4,  BGM_PM},            {N_C3, N_E5,  BGM_HOLD|BGM_HAT},
    {0,    N_C5,  BGM_PM},            {N_G3, N_D5,  BGM_HOLD|BGM_HAT},
    {0,    N_B4,  BGM_PM},            {N_D3, N_A4,  BGM_HOLD|BGM_HAT},
    {0,    N_C5,  BGM_PM},            {N_G3, N_B4,  BGM_HOLD},
    {0,    N_G4,  BGM_HOLD},          {0,    0,     0},
};

/* 18. Drachenflug: Treibender heroischer Hoehlenflug-Synth in E-Moll (16 Steps) */
static const BgmStep k_bgm_dragon[] = {
    {N_E3, N_E5,  BGM_PM|BGM_KICK},   {N_E3, N_B4,  BGM_PM|BGM_HAT},
    {N_E3, N_G5,  BGM_PM|BGM_SNARE},  {N_E3, N_FS5, BGM_PM|BGM_HAT},
    {N_C3, N_E5,  BGM_PM|BGM_KICK},   {N_C3, N_G5,  BGM_PM|BGM_HAT},
    {N_C3, N_A5,  BGM_PM|BGM_SNARE},  {N_C3, N_G5,  BGM_PM|BGM_HAT},
    {N_D3, N_FS5, BGM_PM|BGM_KICK},   {N_D3, N_A5,  BGM_PM|BGM_HAT},
    {N_D3, N_G5,  BGM_PM|BGM_SNARE},  {N_D3, N_FS5, BGM_PM|BGM_HAT},
    {N_B3, N_E5,  BGM_PM|BGM_KICK},   {N_B3, N_DS5, BGM_PM|BGM_KICK},
    {N_E3, N_E5,  BGM_HOLD|BGM_SNARE},{0,    N_B4,  BGM_PM|BGM_HAT},
};

/* 19. Bleigiessen / Orakel-Guss: Festlich-mystischer Neujahrswalzer in A-Moll (16 Steps) */
static const BgmStep k_bgm_lead[] = {
    {N_A3, N_E5,  BGM_HOLD},          {0,    N_A5,  BGM_PM|BGM_HAT},
    {0,    N_C5,  BGM_PM},            {N_F3, N_A4,  BGM_HOLD|BGM_HAT},
    {0,    N_C5,  BGM_PM},            {N_C3, N_G5,  BGM_HOLD|BGM_HAT},
    {0,    N_E5,  BGM_PM},            {N_G3, N_D5,  BGM_HOLD|BGM_HAT},
    {0,    N_B4,  BGM_PM},            {N_F3, N_C5,  BGM_HOLD|BGM_HAT},
    {0,    N_F5,  BGM_PM},            {N_E3, N_E5,  BGM_HOLD|BGM_HAT},
    {0,    N_GS5, BGM_PM},            {N_A3, N_A5,  BGM_HOLD|BGM_KICK},
    {0,    N_E5,  BGM_HOLD},          {0,    0,     0},
};

/* 20. Lindwurm / Ouroboros: Hypnotischer D-Phrygischer Schlangen-Loop (16 Steps) */
static const BgmStep k_bgm_wyrm[] = {
    {N_D3, N_D5,  BGM_PM|BGM_KICK},   {N_D3, N_DS5, BGM_HOLD|BGM_HAT},
    {0,    N_F5,  BGM_PM},            {N_DS3,N_D5,  BGM_PM|BGM_SNARE},
    {N_D3, N_A5,  BGM_PM|BGM_KICK},   {0,    N_G5,  BGM_HOLD|BGM_HAT},
    {N_F3, N_F5,  BGM_PM},            {N_DS3,N_DS5, BGM_HOLD|BGM_SNARE},
    {N_D3, N_D5,  BGM_PM|BGM_KICK},   {N_A3, N_F5,  BGM_PM|BGM_HAT},
    {N_D3, N_G5,  BGM_HOLD},          {N_C3, N_E5,  BGM_PM|BGM_SNARE},
    {N_DS3,N_DS5, BGM_PM|BGM_KICK},   {N_D3, N_D5,  BGM_HOLD|BGM_HAT},
    {N_A3, N_CS5, BGM_PM|BGM_SNARE},  {N_D3, N_D5,  BGM_HOLD|BGM_HAT},
};

/* 21. Aether-Theremin: Spharischer Ambient-Loop (wird im Instrument-Modus per exclusive pausiert) */
static const BgmStep k_bgm_theremin[] = {
    {N_A3, N_E5,  BGM_HOLD},          {0,    0,     0},
    {0,    N_A5,  BGM_HOLD},          {0,    0,     0},
    {N_F3, N_C5,  BGM_HOLD},          {0,    0,     0},
    {N_G3, N_B4,  BGM_HOLD},          {0,    0,     0},
};

typedef struct {
    const BgmStep *steps;
    int len;
    int step_ms;
} BgmTrackDef;

static const BgmTrackDef k_bgm_tracks[APP_BGM_COUNT] = {
    {k_bgm_seq,      (int)(sizeof(k_bgm_seq) / sizeof(k_bgm_seq[0])),           188},
    {k_bgm_dungeon,  (int)(sizeof(k_bgm_dungeon) / sizeof(k_bgm_dungeon[0])),   195},
    {k_bgm_dice,     (int)(sizeof(k_bgm_dice) / sizeof(k_bgm_dice[0])),         220},
    {k_bgm_magic8,   (int)(sizeof(k_bgm_magic8) / sizeof(k_bgm_magic8[0])),     250},
    {k_bgm_maze,     (int)(sizeof(k_bgm_maze) / sizeof(k_bgm_maze[0])),         215},
    {k_bgm_lockpick, (int)(sizeof(k_bgm_lockpick) / sizeof(k_bgm_lockpick[0])), 185},
    {k_bgm_kaiser,   (int)(sizeof(k_bgm_kaiser) / sizeof(k_bgm_kaiser[0])),     210},
    {k_bgm_puck,     (int)(sizeof(k_bgm_puck) / sizeof(k_bgm_puck[0])),         160},
    {k_bgm_duel,     (int)(sizeof(k_bgm_duel) / sizeof(k_bgm_duel[0])),         165},
    {k_bgm_goblins,  (int)(sizeof(k_bgm_goblins) / sizeof(k_bgm_goblins[0])),   175},
    {k_bgm_tiltpong, (int)(sizeof(k_bgm_tiltpong) / sizeof(k_bgm_tiltpong[0])), 160},
    {k_bgm_forge,    (int)(sizeof(k_bgm_forge) / sizeof(k_bgm_forge[0])),       215},
    {k_bgm_alchemy,  (int)(sizeof(k_bgm_alchemy) / sizeof(k_bgm_alchemy[0])),   230},
    {k_bgm_archery,  (int)(sizeof(k_bgm_archery) / sizeof(k_bgm_archery[0])),   240},
    {k_bgm_dodger,   (int)(sizeof(k_bgm_dodger) / sizeof(k_bgm_dodger[0])),     145},
    {k_bgm_echo,     (int)(sizeof(k_bgm_echo) / sizeof(k_bgm_echo[0])),         235},
    {k_bgm_orb,      (int)(sizeof(k_bgm_orb) / sizeof(k_bgm_orb[0])),           155},
    {k_bgm_runeorbs, (int)(sizeof(k_bgm_runeorbs) / sizeof(k_bgm_runeorbs[0])), 225},
    {k_bgm_dragon,   (int)(sizeof(k_bgm_dragon) / sizeof(k_bgm_dragon[0])),     165},
    {k_bgm_lead,     (int)(sizeof(k_bgm_lead) / sizeof(k_bgm_lead[0])),         240},
    {k_bgm_wyrm,     (int)(sizeof(k_bgm_wyrm) / sizeof(k_bgm_wyrm[0])),         175},
    {k_bgm_theremin, (int)(sizeof(k_bgm_theremin) / sizeof(k_bgm_theremin[0])), 260},
};

static float s_bgm_g1_ph = 0.0f;
static float s_bgm_g2_ph = 0.0f;
static float s_bgm_lead_ph = 0.0f;

static void audio_wake(void) {
#ifndef __EMSCRIPTEN__
    if (s_q) {
        AppSfx nop = APP_SFX_NONE;
        (void)xQueueSend(s_q, &nop, 0);
    }
#endif
}

#ifndef __EMSCRIPTEN__
static int vol_to_hw(int pct) {
    if (pct <= 0) {
        return 0;
    }
    if (pct > 100) {
        pct = 100;
    }
    return 36 + (pct * 62) / 100;
}

static void apply_vol_and_unmute(void) {
    if (!s_spk) {
        return;
    }
    if (s_vol_dirty) {
        s_vol_dirty = 0;
        (void)esp_codec_dev_set_out_vol(s_spk, vol_to_hw(s_vol));
    }
    if (s_muted) {
        (void)esp_codec_dev_set_out_mute(s_spk, false);
        s_muted = 0;
    }
}
#endif

static void save_audio_nvs(void) {
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        (void)nvs_set_u8(h, NVS_KEY, (uint8_t)s_enabled);
        (void)nvs_set_u8(h, NVS_KEY_VOL, (uint8_t)s_vol);
        (void)nvs_set_u8(h, NVS_KEY_BGM, (uint8_t)s_music_enabled);
        (void)nvs_commit(h);
        nvs_close(h);
    }
}

static float next_noise(void) {
    s_noise_seed = s_noise_seed * 1664525u + 1013904223u;
    int16_t v = (int16_t)(s_noise_seed >> 16);
    return (float)v / 32768.0f;
}

#ifndef __EMSCRIPTEN__
static void write_silence_ms(int ms) {
    if (!s_spk || ms <= 0) {
        return;
    }
    int16_t zeros[AUDIO_CHUNK];
    memset(zeros, 0, sizeof(zeros));
    int left = (AUDIO_SR * ms) / 1000;
    while (left > 0) {
        int n = (left > AUDIO_CHUNK) ? AUDIO_CHUNK : left;
        (void)esp_codec_dev_write(s_spk, zeros, n * (int)sizeof(int16_t));
        left -= n;
    }
}
#endif

static void sfx_add(SfxVoice *v, float f0, float f1, int ms, float amp, WaveKind wave, float decay) {
    if (!v || v->count >= 8 || ms <= 0) {
        return;
    }
    SfxStep *st = &v->steps[v->count++];
    st->f0 = f0;
    st->f1 = f1;
    st->ms = ms;
    st->amp = amp;
    st->wave = wave;
    st->decay = decay;
}

static void load_sfx_into_voice(SfxVoice *v, AppSfx sfx) {
    memset(v, 0, sizeof(*v));
    switch (sfx) {
    case APP_SFX_CLICK:
        sfx_add(v, 920.0f, 620.0f, 20, 0.28f, WAVE_SINE, 5.5f);
        break;

    case APP_SFX_DICE_ROLL:
        sfx_add(v, 460.0f, 290.0f, 28, 0.36f, WAVE_NOISE, 6.0f);
        sfx_add(v, 0.0f, 0.0f, 22, 0.0f, WAVE_SINE, 1.0f);
        sfx_add(v, 580.0f, 360.0f, 26, 0.38f, WAVE_NOISE, 6.0f);
        sfx_add(v, 0.0f, 0.0f, 20, 0.0f, WAVE_SINE, 1.0f);
        sfx_add(v, 510.0f, 320.0f, 26, 0.35f, WAVE_NOISE, 6.0f);
        sfx_add(v, 0.0f, 0.0f, 24, 0.0f, WAVE_SINE, 1.0f);
        sfx_add(v, 640.0f, 410.0f, 30, 0.40f, WAVE_NOISE, 5.5f);
        break;

    case APP_SFX_NAT20:
        sfx_add(v, 523.25f, 523.25f, 70, 0.45f, WAVE_WARM_SQ, 2.2f);
        sfx_add(v, 659.25f, 659.25f, 70, 0.48f, WAVE_WARM_SQ, 2.2f);
        sfx_add(v, 783.99f, 783.99f, 75, 0.50f, WAVE_WARM_SQ, 2.0f);
        sfx_add(v, 1046.50f, 1046.50f, 175, 0.52f, WAVE_BELL, 3.2f);
        break;

    case APP_SFX_NAT1:
        sfx_add(v, 246.94f, 220.00f, 110, 0.45f, WAVE_TRI, 2.4f);
        sfx_add(v, 207.65f, 164.81f, 190, 0.48f, WAVE_TRI, 3.0f);
        break;

    case APP_SFX_M8_REVEAL:
        sfx_add(v, 440.00f, 440.00f, 95, 0.38f, WAVE_BELL, 3.0f);
        sfx_add(v, 659.25f, 659.25f, 105, 0.40f, WAVE_BELL, 3.0f);
        sfx_add(v, 880.00f, 880.00f, 180, 0.42f, WAVE_BELL, 3.4f);
        break;

    case APP_SFX_M8_LEGENDARY:
        sfx_add(v, 587.33f, 587.33f, 75, 0.42f, WAVE_BELL, 2.4f);
        sfx_add(v, 739.99f, 739.99f, 75, 0.45f, WAVE_BELL, 2.4f);
        sfx_add(v, 880.00f, 880.00f, 80, 0.48f, WAVE_BELL, 2.4f);
        sfx_add(v, 1174.66f, 1174.66f, 200, 0.50f, WAVE_BELL, 3.2f);
        break;

    case APP_SFX_HIT:
        sfx_add(v, 260.0f, 95.0f, 95, 0.55f, WAVE_NOISE, 4.8f);
        break;

    case APP_SFX_CRIT:
        sfx_add(v, 320.0f, 110.0f, 80, 0.55f, WAVE_NOISE, 4.2f);
        sfx_add(v, 880.0f, 1174.66f, 120, 0.48f, WAVE_WARM_SQ, 3.0f);
        break;

    case APP_SFX_BLOCK:
        sfx_add(v, 540.0f, 420.0f, 110, 0.46f, WAVE_BELL, 4.8f);
        break;

    case APP_SFX_POTION:
        sfx_add(v, 523.25f, 659.25f, 65, 0.36f, WAVE_SINE, 2.5f);
        sfx_add(v, 659.25f, 783.99f, 65, 0.38f, WAVE_SINE, 2.5f);
        sfx_add(v, 783.99f, 1046.50f, 105, 0.42f, WAVE_BELL, 3.2f);
        break;

    case APP_SFX_COINS:
        sfx_add(v, 987.77f, 987.77f, 55, 0.40f, WAVE_BELL, 4.0f);
        sfx_add(v, 1318.51f, 1318.51f, 130, 0.44f, WAVE_BELL, 3.6f);
        break;

    case APP_SFX_LEVEL_UP:
        sfx_add(v, 440.00f, 440.00f, 70, 0.44f, WAVE_WARM_SQ, 2.0f);
        sfx_add(v, 554.37f, 554.37f, 70, 0.46f, WAVE_WARM_SQ, 2.0f);
        sfx_add(v, 659.25f, 659.25f, 75, 0.48f, WAVE_WARM_SQ, 2.0f);
        sfx_add(v, 880.00f, 880.00f, 200, 0.52f, WAVE_BELL, 3.0f);
        break;

    case APP_SFX_GAME_OVER:
        sfx_add(v, 392.00f, 369.99f, 130, 0.44f, WAVE_TRI, 2.2f);
        sfx_add(v, 349.23f, 329.63f, 130, 0.44f, WAVE_TRI, 2.2f);
        sfx_add(v, 293.66f, 220.00f, 230, 0.46f, WAVE_TRI, 2.8f);
        break;

    case APP_SFX_WALL_BUMP:
        sfx_add(v, 310.0f, 145.0f, 20, 0.28f, WAVE_NOISE, 7.0f);
        break;

    case APP_SFX_TRAP:
        sfx_add(v, 230.0f, 68.0f, 110, 0.48f, WAVE_SINE, 3.2f);
        sfx_add(v, 150.0f, 75.0f, 75, 0.40f, WAVE_NOISE, 5.2f);
        break;

    case APP_SFX_PORTAL:
        sfx_add(v, 659.25f, 659.25f, 65, 0.38f, WAVE_BELL, 2.6f);
        sfx_add(v, 830.61f, 830.61f, 65, 0.40f, WAVE_BELL, 2.6f);
        sfx_add(v, 987.77f, 987.77f, 75, 0.44f, WAVE_BELL, 2.4f);
        sfx_add(v, 1318.51f, 1318.51f, 190, 0.48f, WAVE_BELL, 3.2f);
        break;

    case APP_SFX_LOCK_PIN:
        sfx_add(v, 1180.0f, 740.0f, 38, 0.52f, WAVE_NOISE, 4.8f);
        sfx_add(v, 1568.0f, 1760.0f, 95, 0.58f, WAVE_BELL, 3.0f);
        break;

    case APP_SFX_LOCK_BREAK:
        sfx_add(v, 340.0f, 110.0f, 55, 0.48f, WAVE_NOISE, 5.5f);
        sfx_add(v, 195.0f, 92.0f, 115, 0.44f, WAVE_TRI, 3.6f);
        break;

    case APP_SFX_LOCK_OPEN:
        sfx_add(v, 523.25f, 523.25f, 55, 0.36f, WAVE_BELL, 3.0f);
        sfx_add(v, 659.25f, 659.25f, 65, 0.40f, WAVE_BELL, 2.8f);
        sfx_add(v, 783.99f, 783.99f, 75, 0.44f, WAVE_BELL, 2.6f);
        sfx_add(v, 1046.50f, 1046.50f, 200, 0.50f, WAVE_BELL, 3.2f);
        break;

    case APP_SFX_KAISER_FANFARE:
        sfx_add(v, 392.00f, 392.00f, 70, 0.42f, WAVE_WARM_SQ, 2.4f);
        sfx_add(v, 0.0f, 0.0f, 18, 0.0f, WAVE_SINE, 1.0f);
        sfx_add(v, 392.00f, 392.00f, 65, 0.44f, WAVE_WARM_SQ, 2.4f);
        sfx_add(v, 587.33f, 587.33f, 95, 0.46f, WAVE_WARM_SQ, 2.0f);
        sfx_add(v, 783.99f, 783.99f, 220, 0.50f, WAVE_BELL, 2.8f);
        break;

    case APP_SFX_KAISER_BAD:
        sfx_add(v, 165.0f, 110.0f, 160, 0.46f, WAVE_TRI, 2.6f);
        sfx_add(v, 110.0f, 78.0f, 120, 0.38f, WAVE_NOISE, 4.2f);
        break;

    case APP_SFX_PUCK_HIT:
        sfx_add(v, 740.0f, 310.0f, 22, 0.42f, WAVE_NOISE, 7.5f);
        sfx_add(v, 520.0f, 380.0f, 18, 0.34f, WAVE_TRI, 6.5f);
        break;

    case APP_SFX_PUCK_GOAL:
        sfx_add(v, 523.25f, 523.25f, 70, 0.42f, WAVE_WARM_SQ, 2.2f);
        sfx_add(v, 659.25f, 659.25f, 75, 0.46f, WAVE_WARM_SQ, 2.0f);
        sfx_add(v, 1046.50f, 1046.50f, 180, 0.50f, WAVE_BELL, 3.0f);
        break;

    case APP_SFX_SWORD_CLANG:
        sfx_add(v, 1680.0f, 1120.0f, 60, 0.44f, WAVE_BELL, 4.5f);
        sfx_add(v, 2240.0f, 1500.0f, 70, 0.36f, WAVE_BELL, 4.8f);
        sfx_add(v, 920.0f, 480.0f, 35, 0.24f, WAVE_NOISE, 6.5f);
        break;

    case APP_SFX_GOBLIN_BUILD:
        sfx_add(v, 420.0f, 260.0f, 24, 0.36f, WAVE_TRI, 6.5f);
        sfx_add(v, 320.0f, 190.0f, 20, 0.28f, WAVE_NOISE, 7.0f);
        break;

    case APP_SFX_GOBLIN_SAVE:
        sfx_add(v, 783.99f, 783.99f, 55, 0.38f, WAVE_BELL, 3.4f);
        sfx_add(v, 1174.66f, 1174.66f, 120, 0.44f, WAVE_BELL, 3.2f);
        break;

    case APP_SFX_ANVIL:
        sfx_add(v, 1480.0f, 1320.0f, 95, 0.48f, WAVE_BELL, 3.8f);
        sfx_add(v, 2220.0f, 1980.0f, 120, 0.32f, WAVE_BELL, 4.2f);
        break;

    case APP_SFX_BUBBLE:
        sfx_add(v, 360.0f, 780.0f, 45, 0.30f, WAVE_SINE, 4.0f);
        break;

    case APP_SFX_BOW_SHOT:
        sfx_add(v, 520.0f, 180.0f, 60, 0.42f, WAVE_NOISE, 5.2f);
        sfx_add(v, 280.0f, 140.0f, 40, 0.28f, WAVE_TRI, 5.5f);
        break;

    case APP_SFX_ARROW_HIT:
        sfx_add(v, 340.0f, 120.0f, 38, 0.46f, WAVE_NOISE, 6.2f);
        sfx_add(v, 220.0f, 110.0f, 28, 0.34f, WAVE_TRI, 6.5f);
        break;

    case APP_SFX_RUNE_1:
        sfx_add(v, 523.25f, 523.25f, 260, 0.46f, WAVE_BELL, 2.1f);
        break;
    case APP_SFX_RUNE_2:
        sfx_add(v, 587.33f, 587.33f, 260, 0.46f, WAVE_BELL, 2.1f);
        break;
    case APP_SFX_RUNE_3:
        sfx_add(v, 659.25f, 659.25f, 260, 0.46f, WAVE_BELL, 2.1f);
        break;
    case APP_SFX_RUNE_4:
        sfx_add(v, 783.99f, 783.99f, 260, 0.46f, WAVE_BELL, 2.1f);
        break;
    case APP_SFX_RUNE_5:
        sfx_add(v, 880.00f, 880.00f, 260, 0.46f, WAVE_BELL, 2.1f);
        break;
    case APP_SFX_RUNE_6:
        sfx_add(v, 1046.50f, 1046.50f, 260, 0.46f, WAVE_BELL, 2.1f);
        break;

    case APP_SFX_ORB_TICK:
        sfx_add(v, 1320.0f, 880.0f, 28, 0.44f, WAVE_BELL, 6.0f);
        break;

    case APP_SFX_ORB_BOOM:
        sfx_add(v, 240.0f, 55.0f, 180, 0.62f, WAVE_NOISE, 2.8f);
        sfx_add(v, 160.0f, 48.0f, 220, 0.52f, WAVE_TRI, 2.5f);
        break;

    case APP_SFX_WING_FLAP:
        sfx_add(v, 320.0f, 520.0f, 55, 0.30f, WAVE_NOISE, 5.0f);
        sfx_add(v, 190.0f, 280.0f, 45, 0.22f, WAVE_TRI, 5.5f);
        break;

    case APP_SFX_LEAD_SIZZLE:
        sfx_add(v, 2800.0f, 1100.0f, 180, 0.58f, WAVE_NOISE, 1.6f);
        sfx_add(v, 1600.0f, 700.0f, 240, 0.46f, WAVE_NOISE, 2.2f);
        sfx_add(v, 900.0f, 380.0f, 240, 0.34f, WAVE_NOISE, 3.2f);
        break;

    case APP_SFX_WYRM_EAT:
        sfx_add(v, 380.0f, 760.0f, 48, 0.36f, WAVE_SINE, 3.8f);
        sfx_add(v, 783.99f, 1046.50f, 85, 0.42f, WAVE_BELL, 3.4f);
        break;

    case APP_SFX_THEREMIN_LOCK:
        sfx_add(v, 659.25f, 659.25f, 55, 0.34f, WAVE_BELL, 3.2f);
        sfx_add(v, 880.00f, 880.00f, 65, 0.38f, WAVE_BELL, 2.8f);
        sfx_add(v, 1318.51f, 1318.51f, 140, 0.42f, WAVE_BELL, 2.2f);
        break;

    default:
        break;
    }

    if (v->count > 0) {
        v->cur = 0;
        v->sample_idx = 0;
        v->total_samples = (AUDIO_SR * v->steps[0].ms) / 1000;
        if (v->total_samples < 1) {
            v->total_samples = 1;
        }
        v->ph = 0.0f;
        v->ph2 = 0.0f;
        v->active = 1;
    }
}

static void start_sfx(AppSfx sfx) {
    if (sfx == APP_SFX_NONE) {
        return;
    }
    int slot = -1;
    if (!s_sfx_v[0].active) {
        slot = 0;
    } else if (!s_sfx_v[1].active) {
        slot = 1;
    } else {
        slot = s_sfx_rr;
        s_sfx_rr ^= 1;
    }
    load_sfx_into_voice(&s_sfx_v[slot], sfx);
}

static float step_sfx_voice(SfxVoice *v) {
    if (!v || !v->active || v->cur >= v->count) {
        if (v) {
            v->active = 0;
        }
        return 0.0f;
    }

    const SfxStep *st = &v->steps[v->cur];
    const int idx = v->sample_idx;
    const int total = v->total_samples;
    float out = 0.0f;

    if (st->amp > 0.0f) {
        int attack = (AUDIO_SR * ((st->wave == WAVE_BELL) ? 6 : 3)) / 1000;
        if (attack < 1) {
            attack = 1;
        }
        float t = (float)idx / (float)total;
        float freq = st->f0 + (st->f1 - st->f0) * t;
        v->ph += AUDIO_TWO_PI * freq / (float)AUDIO_SR;
        if (v->ph >= AUDIO_TWO_PI) {
            v->ph -= AUDIO_TWO_PI;
        }

        float env = expf(-st->decay * t);
        if (idx < attack) {
            env *= (float)idx / (float)attack;
        }
        int rem = total - idx;
        if (rem < attack) {
            env *= (float)rem / (float)attack;
        }

        float s = 0.0f;
        switch (st->wave) {
        case WAVE_SINE:
            s = sinf(v->ph);
            break;
        case WAVE_TRI: {
            float p = v->ph / AUDIO_TWO_PI;
            s = 4.0f * fabsf(p - 0.5f) - 1.0f;
            break;
        }
        case WAVE_WARM_SQ:
            s = 0.72f * sinf(v->ph) + 0.28f * sinf(3.0f * v->ph);
            break;
        case WAVE_BELL:
            v->ph2 += AUDIO_TWO_PI * (freq * 2.756f) / (float)AUDIO_SR;
            if (v->ph2 >= AUDIO_TWO_PI) {
                v->ph2 -= AUDIO_TWO_PI;
            }
            s = 0.70f * sinf(v->ph) + 0.30f * sinf(v->ph2) * expf(-3.5f * t);
            break;
        case WAVE_NOISE:
            s = 0.65f * next_noise() + 0.35f * sinf(v->ph);
            break;
        }
        out = s * env * st->amp;
    }

    v->sample_idx++;
    if (v->sample_idx >= v->total_samples) {
        v->cur++;
        if (v->cur >= v->count) {
            v->active = 0;
        } else {
            v->sample_idx = 0;
            v->total_samples = (AUDIO_SR * v->steps[v->cur].ms) / 1000;
            if (v->total_samples < 1) {
                v->total_samples = 1;
            }
            v->ph = 0.0f;
            v->ph2 = 0.0f;
        }
    }
    return out;
}

static float step_bgm_sample(void) {
    int ti = s_bgm_track;
    if (ti < 0 || ti >= APP_BGM_COUNT) {
        ti = APP_BGM_MENU;
    }
    const BgmTrackDef *tr = &k_bgm_tracks[ti];

    if (s_bgm_reset) {
        s_bgm_reset = 0;
        s_bgm_step = 0;
        s_bgm_sample_idx = 0;
        s_bgm_step_total = 0;
        s_bgm_drum_ph = 0.0f;
    }
    if (s_bgm_step < 0 || s_bgm_step >= tr->len) {
        s_bgm_step = 0;
    }
    if (s_bgm_step_total <= 0) {
        s_bgm_step_total = (AUDIO_SR * tr->step_ms) / 1000;
        if (s_bgm_step_total < 1) {
            s_bgm_step_total = 1;
        }
        s_bgm_sample_idx = 0;
        s_bgm_drum_ph = 0.0f;
    }

    const BgmStep *st = &tr->steps[s_bgm_step];
    const int idx = s_bgm_sample_idx;
    const int total = s_bgm_step_total;
    const int attack = (AUDIO_SR * 3) / 1000;
    const int pm = (st->flags & BGM_PM) ? 1 : 0;
    const int hold = (st->flags & BGM_HOLD) ? 1 : 0;
    const uint8_t drum = (uint8_t)(st->flags & BGM_DRUM_MASK);

    const float f_root = (float)st->bass_hz;
    const float f_fifth = f_root * 1.4983f;
    const float f_lead = (float)st->lead_hz;
    const int gate_end = pm ? ((total * 62) / 100) : (hold ? total : ((total * 92) / 100));
    const int kick_len = (AUDIO_SR * 35) / 1000;
    const int snare_len = (AUDIO_SR * 30) / 1000;
    const int hat_len = (AUDIO_SR * 12) / 1000;
    float t = (float)idx / (float)total;

    /* Voice 1: Verzerrter Power-Chord (Saw/Square-Mix + Quinte + Soft-Clip) */
    float g = 0.0f;
    if (f_root > 0.0f && idx < gate_end) {
        s_bgm_g1_ph += AUDIO_TWO_PI * f_root / (float)AUDIO_SR;
        if (s_bgm_g1_ph >= AUDIO_TWO_PI) {
            s_bgm_g1_ph -= AUDIO_TWO_PI;
        }
        s_bgm_g2_ph += AUDIO_TWO_PI * f_fifth / (float)AUDIO_SR;
        if (s_bgm_g2_ph >= AUDIO_TWO_PI) {
            s_bgm_g2_ph -= AUDIO_TWO_PI;
        }
        float saw1 = (s_bgm_g1_ph / 3.14159265f) - 1.0f;
        float sq1 = (s_bgm_g1_ph < 3.14159265f) ? 1.0f : -1.0f;
        float sq2 = (s_bgm_g2_ph < 3.14159265f) ? 1.0f : -1.0f;
        float raw = (0.48f * saw1 + 0.52f * sq1) * 0.72f + sq2 * 0.36f;
        float drv = raw * 1.9f;
        float dist = drv / (1.0f + 0.7f * fabsf(drv));

        float g_env = pm ? expf(-4.6f * t) : (hold ? expf(-1.1f * t) : expf(-2.0f * t));
        if (idx < attack) {
            g_env *= (float)idx / (float)attack;
        }
        int g_rel = gate_end - idx;
        if (g_rel < attack) {
            g_env *= (float)g_rel / (float)attack;
        }
        g = dist * g_env * 0.62f;
    }

    /* Voice 2: Dungeon-Synth Lead (25% Puls / Warm-Square) */
    float lead = 0.0f;
    if (f_lead > 0.0f) {
        s_bgm_lead_ph += AUDIO_TWO_PI * f_lead / (float)AUDIO_SR;
        if (s_bgm_lead_ph >= AUDIO_TWO_PI) {
            s_bgm_lead_ph -= AUDIO_TWO_PI;
        }
        float pulse = (s_bgm_lead_ph < (AUDIO_TWO_PI * 0.25f)) ? 1.0f : -0.65f;
        float l_sig = 0.60f * pulse + 0.40f * sinf(s_bgm_lead_ph);
        float l_env = hold ? expf(-0.9f * t) : expf(-1.7f * t);
        if (idx < attack) {
            l_env *= (float)idx / (float)attack;
        }
        int l_rel = total - idx;
        if (l_rel < attack * 2) {
            l_env *= (float)l_rel / (float)(attack * 2);
        }
        lead = l_sig * l_env * 0.46f;
    }

    /* Voice 3: Schlagzeug (Kick / Snare / Hi-Hat) */
    float dr = 0.0f;
    if (drum == BGM_KICK && idx < kick_len) {
        float dt = (float)idx / (float)kick_len;
        float kf = 180.0f - 115.0f * dt;
        s_bgm_drum_ph += AUDIO_TWO_PI * kf / (float)AUDIO_SR;
        if (s_bgm_drum_ph >= AUDIO_TWO_PI) {
            s_bgm_drum_ph -= AUDIO_TWO_PI;
        }
        dr = sinf(s_bgm_drum_ph) * expf(-4.5f * dt) * 0.58f;
    } else if (drum == BGM_SNARE && idx < snare_len) {
        float dt = (float)idx / (float)snare_len;
        s_bgm_drum_ph += AUDIO_TWO_PI * 210.0f / (float)AUDIO_SR;
        if (s_bgm_drum_ph >= AUDIO_TWO_PI) {
            s_bgm_drum_ph -= AUDIO_TWO_PI;
        }
        dr = (0.72f * next_noise() + 0.28f * sinf(s_bgm_drum_ph)) * expf(-5.2f * dt) * 0.36f;
    } else if (drum == BGM_HAT && idx < hat_len) {
        float dt = (float)idx / (float)hat_len;
        dr = next_noise() * expf(-7.0f * dt) * 0.16f;
    }

    s_bgm_sample_idx++;
    if (s_bgm_sample_idx >= s_bgm_step_total) {
        s_bgm_step = (s_bgm_step + 1) % tr->len;
        s_bgm_sample_idx = 0;
        s_bgm_step_total = (AUDIO_SR * tr->step_ms) / 1000;
        if (s_bgm_step_total < 1) {
            s_bgm_step_total = 1;
        }
        s_bgm_drum_ph = 0.0f;
    }

    return g + lead + dr;
}

static float step_synth_sample(void) {
    float tgt_amp = s_synth_active ? s_synth_amp_tgt : 0.0f;
    float tgt_freq = s_synth_freq_tgt;
    if (tgt_freq < 80.0f) {
        tgt_freq = 80.0f;
    } else if (tgt_freq > 2400.0f) {
        tgt_freq = 2400.0f;
    }
    if (s_synth_active && s_synth_amp_cur < 0.002f) {
        /* Beim frischen Anschlag aus Stille direkt auf Zielfrequenz einrasten */
        s_synth_freq_cur = tgt_freq;
    } else {
        s_synth_freq_cur += (tgt_freq - s_synth_freq_cur) * 0.0055f;
    }

    float amp_coeff = (tgt_amp > s_synth_amp_cur) ? 0.0050f : 0.0032f;
    s_synth_amp_cur += (tgt_amp - s_synth_amp_cur) * amp_coeff;
    if (!s_synth_active && s_synth_amp_cur < 0.0005f) {
        s_synth_amp_cur = 0.0f;
        return 0.0f;
    }

    float tgt_timbre = s_synth_timbre_tgt;
    if (tgt_timbre < 0.0f) tgt_timbre = 0.0f;
    else if (tgt_timbre > 1.0f) tgt_timbre = 1.0f;
    s_synth_timbre_cur += (tgt_timbre - s_synth_timbre_cur) * 0.0030f;

    float tgt_vib = s_synth_vib_tgt;
    if (tgt_vib < 0.0f) tgt_vib = 0.0f;
    else if (tgt_vib > 1.0f) tgt_vib = 1.0f;
    s_synth_vib_cur += (tgt_vib - s_synth_vib_cur) * 0.0030f;

    /* 5.6 Hz Theremin-Vibrato-LFO */
    s_synth_lfo_ph += AUDIO_TWO_PI * 5.6f / (float)AUDIO_SR;
    if (s_synth_lfo_ph >= AUDIO_TWO_PI) {
        s_synth_lfo_ph -= AUDIO_TWO_PI;
    }
    float vib = sinf(s_synth_lfo_ph) * (0.026f * s_synth_vib_cur);
    float f = s_synth_freq_cur * (1.0f + vib);

    s_synth_ph += AUDIO_TWO_PI * f / (float)AUDIO_SR;
    if (s_synth_ph >= AUDIO_TWO_PI) {
        s_synth_ph -= AUDIO_TWO_PI;
    }

    float tm = s_synth_timbre_cur;
    float s = 0.0f;
    switch (s_synth_wave) {
    case APP_SYNTH_WAVE_CRYSTAL: {
        float mod = (0.30f + 0.85f * tm) * sinf(2.0f * s_synth_ph);
        s = 0.68f * sinf(s_synth_ph + mod)
          + 0.22f * sinf(2.0f * s_synth_ph)
          + 0.12f * tm * sinf(3.0f * s_synth_ph);
        break;
    }
    case APP_SYNTH_WAVE_ORGAN:
        s = 0.54f * sinf(s_synth_ph)
          + (0.24f + 0.18f * tm) * sinf(2.0f * s_synth_ph)
          + (0.12f + 0.16f * tm) * sinf(3.0f * s_synth_ph)
          + (0.06f + 0.14f * tm) * sinf(4.0f * s_synth_ph);
        break;
    case APP_SYNTH_WAVE_SYNTH: {
        s_synth_ph2 += AUDIO_TWO_PI * (f * 1.0045f) / (float)AUDIO_SR;
        if (s_synth_ph2 >= AUDIO_TWO_PI) {
            s_synth_ph2 -= AUDIO_TWO_PI;
        }
        float p1 = s_synth_ph / AUDIO_TWO_PI;
        float p2 = s_synth_ph2 / AUDIO_TWO_PI;
        float tri1 = 4.0f * fabsf(p1 - 0.5f) - 1.0f;
        float saw2 = 2.0f * p2 - 1.0f;
        float raw = (1.0f - 0.55f * tm) * tri1 + (0.45f + 0.55f * tm) * saw2 * 0.72f;
        s = raw / (1.0f + 0.45f * fabsf(raw));
        break;
    }
    case APP_SYNTH_WAVE_CLASSIC:
    default: {
        /* Warmes Roehren-Theremin: reiner Sinus + sanfte 2./3. Harmonische */
        float raw = sinf(s_synth_ph)
                  + (0.10f + 0.24f * tm) * sinf(2.0f * s_synth_ph)
                  + (0.03f + 0.13f * tm) * sinf(3.0f * s_synth_ph);
        s = raw / (1.0f + 0.22f * fabsf(raw));
        break;
    }
    }
    return s * s_synth_amp_cur * 0.62f;
}

static float step_cue_sample(void) {
    if (s_cue_req) {
        s_cue_req = 0;
        s_cue_freq = s_cue_req_freq;
        s_cue_amp = s_cue_req_amp;
        s_cue_total = (s_cue_req_samples > 1) ? s_cue_req_samples : 1;
        s_cue_idx = 0;
        s_cue_ph = 0.0f;
        s_cue_ph2 = 0.0f;
        s_cue_active = 1;
    }
    if (!s_cue_active) {
        return 0.0f;
    }
    int attack = (AUDIO_SR * 8) / 1000;
    if (attack < 1) attack = 1;
    float t = (float)s_cue_idx / (float)s_cue_total;
    float env = expf(-2.6f * t);
    if (s_cue_idx < attack) {
        env *= (float)s_cue_idx / (float)attack;
    }
    int rem = s_cue_total - s_cue_idx;
    if (rem < attack) {
        env *= (float)rem / (float)attack;
    }
    s_cue_ph += AUDIO_TWO_PI * s_cue_freq / (float)AUDIO_SR;
    if (s_cue_ph >= AUDIO_TWO_PI) s_cue_ph -= AUDIO_TWO_PI;
    s_cue_ph2 += AUDIO_TWO_PI * (s_cue_freq * 2.0f) / (float)AUDIO_SR;
    if (s_cue_ph2 >= AUDIO_TWO_PI) s_cue_ph2 -= AUDIO_TWO_PI;

    float s = (0.78f * sinf(s_cue_ph) + 0.22f * sinf(s_cue_ph2) * expf(-3.2f * t)) * env * s_cue_amp;
    s_cue_idx++;
    if (s_cue_idx >= s_cue_total) {
        s_cue_active = 0;
    }
    return s;
}

#ifdef __EMSCRIPTEN__
EMSCRIPTEN_KEEPALIVE void pocket_web_audio_fill(float *out, int frames) {
    int snd_on = (s_enabled && s_vol > 0) ? 1 : 0;
    if (!snd_on) {
        s_sfx_v[0].active = 0;
        s_sfx_v[1].active = 0;
        s_synth_amp_cur = 0.0f;
        s_cue_active = 0;
        s_cue_req = 0;
        for (int i = 0; i < frames; i++) {
            out[i] = 0.0f;
        }
        return;
    }
    int bgm_on = (s_bgm_wanted && s_music_enabled && !s_synth_exclusive) ? 1 : 0;
    int sfx_busy = (s_sfx_v[0].active || s_sfx_v[1].active) ? 1 : 0;
    float duck_tgt = bgm_on ? (sfx_busy ? (s_bgm_target_duck * 0.42f) : s_bgm_target_duck) : 0.0f;
    float vol_scale = (float)s_vol / 100.0f;

    for (int i = 0; i < frames; i++) {
        s_bgm_duck += (duck_tgt - s_bgm_duck) * 0.0025f;
        float bgm_s = (bgm_on || s_bgm_duck > 0.002f) ? step_bgm_sample() : 0.0f;
        float sfx_s = step_sfx_voice(&s_sfx_v[0]) + step_sfx_voice(&s_sfx_v[1]);
        float syn_s = step_synth_sample() + step_cue_sample();
        float mix = bgm_s * s_bgm_duck * 0.34f + sfx_s + syn_s;
        float soft = mix / (1.0f + 0.35f * fabsf(mix));
        out[i] = soft * vol_scale * 0.85f;
    }
}

void app_audio_init(void) {
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        uint8_t v = 1;
        if (nvs_get_u8(h, NVS_KEY, &v) == ESP_OK) {
            s_enabled = v ? 1 : 0;
        }
        uint8_t vol = AUDIO_VOL_DEF;
        if (nvs_get_u8(h, NVS_KEY_VOL, &vol) == ESP_OK && vol <= 100) {
            s_vol = (int)vol;
        }
        uint8_t bgm = 1;
        if (nvs_get_u8(h, NVS_KEY_BGM, &bgm) == ESP_OK) {
            s_music_enabled = bgm ? 1 : 0;
        }
        nvs_close(h);
    }
    ESP_LOGI(TAG, "Web Audio bereit (@ %d Hz, Vol %d%%, Ton=%s, Musik=%s)",
             AUDIO_SR, s_vol, s_enabled ? "AN" : "AUS", s_music_enabled ? "AN" : "AUS");
}

void app_audio_play(AppSfx sfx) {
    if (!s_enabled || s_vol <= 0 || sfx == APP_SFX_NONE) {
        return;
    }
    start_sfx(sfx);
}
#else
static void audio_task(void *arg) {
    (void)arg;
    int16_t buf[AUDIO_CHUNK];
    int idle_chunks = 0;

    for (;;) {
        if (!s_spk) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        int snd_on = (s_enabled && s_vol > 0) ? 1 : 0;
        if (!snd_on) {
            s_sfx_v[0].active = 0;
            s_sfx_v[1].active = 0;
            s_synth_amp_cur = 0.0f;
            s_cue_active = 0;
            s_cue_req = 0;
        }

        int bgm_on = (s_bgm_wanted && s_music_enabled && !s_synth_exclusive && snd_on) ? 1 : 0;
        int syn_busy = (snd_on && (s_synth_active || s_synth_amp_cur > 0.0005f ||
                                   s_cue_active || s_cue_req)) ? 1 : 0;
        int busy = (bgm_on || s_bgm_duck > 0.002f ||
                    s_sfx_v[0].active || s_sfx_v[1].active || syn_busy) ? 1 : 0;

        if (!busy) {
            if (!s_muted) {
                if (idle_chunks < AUDIO_IDLE_MUTE_CH) {
                    /* Nachlauf mit Stille: verhindert I2C-Mute/Unmute-Stottern zwischen Toenen */
                    AppSfx sfx = APP_SFX_NONE;
                    if (xQueueReceive(s_q, &sfx, 0) == pdTRUE) {
                        if (s_enabled && s_vol > 0 && sfx != APP_SFX_NONE) {
                            start_sfx(sfx);
                            idle_chunks = 0;
                            continue;
                        }
                    }
                    memset(buf, 0, sizeof(buf));
                    (void)esp_codec_dev_write(s_spk, buf, AUDIO_CHUNK * (int)sizeof(int16_t));
                    idle_chunks++;
                    continue;
                }
                write_silence_ms(16);
                (void)esp_codec_dev_set_out_mute(s_spk, true);
                s_muted = 1;
                idle_chunks = 0;
            }
            AppSfx sfx = APP_SFX_NONE;
            if (xQueueReceive(s_q, &sfx, portMAX_DELAY) == pdTRUE) {
                if (s_enabled && s_vol > 0 && sfx != APP_SFX_NONE) {
                    start_sfx(sfx);
                    idle_chunks = 0;
                }
            }
            continue;
        }

        idle_chunks = 0;

        /* Alle wartenden SFX sofort nicht-blockierend in die 2 Stimmen starten */
        AppSfx sfx = APP_SFX_NONE;
        while (xQueueReceive(s_q, &sfx, 0) == pdTRUE) {
            if (s_enabled && s_vol > 0 && sfx != APP_SFX_NONE) {
                start_sfx(sfx);
            }
        }

        snd_on = (s_enabled && s_vol > 0) ? 1 : 0;
        bgm_on = (s_bgm_wanted && s_music_enabled && !s_synth_exclusive && snd_on) ? 1 : 0;
        int sfx_busy = (s_sfx_v[0].active || s_sfx_v[1].active) ? 1 : 0;
        float duck_tgt = bgm_on ? (sfx_busy ? (s_bgm_target_duck * 0.42f) : s_bgm_target_duck) : 0.0f;

        apply_vol_and_unmute();

        for (int i = 0; i < AUDIO_CHUNK; i++) {
            s_bgm_duck += (duck_tgt - s_bgm_duck) * 0.0025f;
            float bgm_s = (bgm_on || s_bgm_duck > 0.002f) ? step_bgm_sample() : 0.0f;
            float sfx_s = snd_on ? (step_sfx_voice(&s_sfx_v[0]) + step_sfx_voice(&s_sfx_v[1])) : 0.0f;
            float syn_s = snd_on ? (step_synth_sample() + step_cue_sample()) : 0.0f;
            float mix = bgm_s * s_bgm_duck * 0.34f + sfx_s + syn_s;
            float soft = mix / (1.0f + 0.35f * fabsf(mix));
            float out = soft * 28000.0f;
            if (out > 31500.0f) {
                out = 31500.0f;
            } else if (out < -31500.0f) {
                out = -31500.0f;
            }
            buf[i] = (int16_t)out;
        }
        (void)esp_codec_dev_write(s_spk, buf, AUDIO_CHUNK * (int)sizeof(int16_t));
    }
}

void app_audio_init(void) {
    /* Gespeicherten Tonstatus & Lautstaerke aus NVS laden */
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        uint8_t v = 1;
        if (nvs_get_u8(h, NVS_KEY, &v) == ESP_OK) {
            s_enabled = v ? 1 : 0;
        }
        uint8_t vol = AUDIO_VOL_DEF;
        if (nvs_get_u8(h, NVS_KEY_VOL, &vol) == ESP_OK && vol <= 100) {
            s_vol = (int)vol;
        }
        uint8_t bgm = 1;
        if (nvs_get_u8(h, NVS_KEY_BGM, &bgm) == ESP_OK) {
            s_music_enabled = bgm ? 1 : 0;
        }
        nvs_close(h);
    }

    s_spk = bsp_audio_codec_speaker_init();
    if (!s_spk) {
        ESP_LOGW(TAG, "ES8311 Lautsprecher-Codec nicht verfuegbar");
        return;
    }

    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel = 1,
        .sample_rate = AUDIO_SR,
    };
    if (esp_codec_dev_open(s_spk, &fs) != ESP_OK) {
        ESP_LOGW(TAG, "esp_codec_dev_open fehlgeschlagen");
        s_spk = NULL;
        return;
    }
    (void)esp_codec_dev_set_out_vol(s_spk, vol_to_hw(s_vol));
    s_vol_dirty = 0;
    (void)esp_codec_dev_set_out_mute(s_spk, true);
    s_muted = 1;

    s_q = xQueueCreate(12, sizeof(AppSfx));
    if (s_q) {
        xTaskCreatePinnedToCore(audio_task, "app_sfx", 4096, NULL, 6, NULL, 1);
    }
    ESP_LOGI(TAG, "Audio bereit (ES8311 @ %d Hz, Vol %d%%, Ton=%s, Musik=%s)",
             AUDIO_SR, s_vol, s_enabled ? "AN" : "AUS", s_music_enabled ? "AN" : "AUS");
}

void app_audio_play(AppSfx sfx) {
    if (!s_enabled || s_vol <= 0 || !s_q || !s_spk || sfx == APP_SFX_NONE) {
        return;
    }
    (void)xQueueSend(s_q, &sfx, 0);
}
#endif

int app_audio_is_enabled(void) {
    return (s_enabled && s_vol > 0) ? 1 : 0;
}

void app_audio_set_enabled(int on) {
    s_enabled = on ? 1 : 0;
    if (s_enabled && s_vol <= 0) {
        s_vol = AUDIO_VOL_DEF;
        s_vol_dirty = 1;
    }
    save_audio_nvs();
    if (s_enabled && s_vol > 0) {
        audio_wake();
    }
    ESP_LOGI(TAG, "Ton %s (Vol %d%%)", s_enabled ? "AN" : "AUS", s_vol);
}

int app_audio_toggle(void) {
    app_audio_set_enabled(!(s_enabled && s_vol > 0));
    if (s_enabled && s_vol > 0) {
        app_audio_play(APP_SFX_CLICK);
    }
    return app_audio_is_enabled();
}

int app_audio_get_volume(void) {
    return s_vol;
}

void app_audio_set_volume(int pct) {
    if (pct < 0) {
        pct = 0;
    } else if (pct > 100) {
        pct = 100;
    }
    s_vol = pct;
    s_vol_dirty = 1;
    s_enabled = (pct > 0) ? 1 : 0;
    save_audio_nvs();
    if (s_enabled && s_vol > 0) {
        audio_wake();
    }
    ESP_LOGI(TAG, "Lautstaerke gesetzt: %d%% (Ton=%s)", s_vol, s_enabled ? "AN" : "AUS");
}

int app_audio_volume_step(int delta_pct) {
    int next;
    if (delta_pct > 0 && !s_enabled) {
        next = (s_vol > 0) ? s_vol : 20;
    } else if (delta_pct < 0 && !s_enabled) {
        next = 0;
    } else {
        next = s_vol + delta_pct;
    }
    if (next < 0) {
        next = 0;
    } else if (next > 100) {
        next = 100;
    }
    /* Auf 20%-Stufen einrasten */
    next = ((next + 10) / 20) * 20;
    if (next > 100) {
        next = 100;
    }
    app_audio_set_volume(next);
    if (next > 0) {
        app_audio_play(APP_SFX_CLICK);
    }
    return next;
}

int app_audio_is_music_enabled(void) {
    return s_music_enabled ? 1 : 0;
}

void app_audio_set_music_enabled(int on) {
    s_music_enabled = on ? 1 : 0;
    save_audio_nvs();
    if (s_music_enabled && s_bgm_wanted) {
        s_bgm_duck = 0.0f;
        audio_wake();
    }
    ESP_LOGI(TAG, "Musik %s", s_music_enabled ? "AN" : "AUS");
}

int app_audio_toggle_music(void) {
    app_audio_set_music_enabled(!s_music_enabled);
    app_audio_play(APP_SFX_CLICK);
    return app_audio_is_music_enabled();
}

void app_audio_set_music(int on) {
    int want = on ? 1 : 0;
    if (want && !s_bgm_wanted) {
        s_bgm_duck = 0.0f;
        s_bgm_reset = 1;
        s_bgm_wanted = 1;
        audio_wake();
    } else if (!want) {
        s_bgm_wanted = 0;
    }
}

void app_audio_set_music_track(AppBgmTrack track) {
    int ti = (int)track;
    if (ti < 0 || ti >= APP_BGM_COUNT) {
        ti = APP_BGM_MENU;
    }
    if (s_bgm_track != ti) {
        s_bgm_track = ti;
        s_bgm_reset = 1;
        s_bgm_duck = 0.0f;
        if (s_bgm_wanted && s_music_enabled) {
            audio_wake();
        }
    }
}

int app_audio_is_music_active(void) {
    return (s_bgm_wanted && s_music_enabled && s_enabled && s_vol > 0) ? 1 : 0;
}

void app_audio_set_music_duck(int pct) {
    if (pct < 0) {
        pct = 0;
    } else if (pct > 100) {
        pct = 100;
    }
    s_bgm_target_duck = (float)pct / 100.0f;
}

void app_audio_synth_set_exclusive(int on) {
    int want = on ? 1 : 0;
    s_synth_exclusive = want;
    if (!want && s_bgm_wanted && s_music_enabled && s_enabled && s_vol > 0) {
        s_bgm_duck = 0.0f;
        audio_wake();
    }
}

void app_audio_synth_set(int active, float freq_hz, float amp, float timbre,
                         float vib_depth, AppSynthWave wave) {
    if (freq_hz < 80.0f) {
        freq_hz = 80.0f;
    } else if (freq_hz > 2400.0f) {
        freq_hz = 2400.0f;
    }
    if (amp < 0.0f) {
        amp = 0.0f;
    } else if (amp > 1.0f) {
        amp = 1.0f;
    }
    if (timbre < 0.0f) {
        timbre = 0.0f;
    } else if (timbre > 1.0f) {
        timbre = 1.0f;
    }
    if (vib_depth < 0.0f) {
        vib_depth = 0.0f;
    } else if (vib_depth > 1.0f) {
        vib_depth = 1.0f;
    }
    int wi = (int)wave;
    if (wi < 0 || wi >= APP_SYNTH_WAVE_COUNT) {
        wi = APP_SYNTH_WAVE_CLASSIC;
    }

    int prev = s_synth_active;
    s_synth_freq_tgt = freq_hz;
    s_synth_amp_tgt = amp;
    s_synth_timbre_tgt = timbre;
    s_synth_vib_tgt = vib_depth;
    s_synth_wave = wi;
    s_synth_active = (active && amp > 0.001f) ? 1 : 0;

    if (s_synth_active && !prev && s_enabled && s_vol > 0) {
        audio_wake();
    }
}

void app_audio_synth_play_cue(float freq_hz, int ms, float amp) {
    if (!s_enabled || s_vol <= 0 || ms <= 0 || amp <= 0.001f) {
        return;
    }
    if (freq_hz < 80.0f) freq_hz = 80.0f;
    if (freq_hz > 2400.0f) freq_hz = 2400.0f;
    if (amp > 0.65f) amp = 0.65f;
    int samples = (AUDIO_SR * ms) / 1000;
    if (samples < 1) samples = 1;
    s_cue_req_freq = freq_hz;
    s_cue_req_amp = amp;
    s_cue_req_samples = samples;
    s_cue_req = 1;
    audio_wake();
}

void app_audio_synth_stop(void) {
    s_synth_active = 0;
    s_synth_amp_tgt = 0.0f;
    s_cue_req = 0;
}
