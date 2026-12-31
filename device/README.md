# Pocket D20 — ESP32-S3 Device Firmware

ESP-IDF v5.5 Firmware für das **Waveshare ESP32-S3-Touch-AMOLED-1.75** (rundes 466×466 AMOLED-Display, **180°-Hardware-Rotation** `MADCTL=0xC0` inkl. angepasster Touch- & IMU-Achsen) mit Swipe-Karussell-Launcher, Swipe-Down-Einstellungen inkl. Spiel-Pause, 3D-IMU-Nullpunkt-Kalibrierung, globaler Akku-Anzeige, Auto-Dim & echtem ESP32-S3 Light Sleep (Touch-Wake), DE/EN-Sprachumschaltung, Software-Mixing-Audio (ES8311, 20 BGM-Loops & 40 SFX) und **19 Spielen**.

## Modulstruktur (`device/main/`)

| Dateien | Aufgabe |
| --- | --- |
| `main.c` | Board-Start (`bsp_display_start()`, `MADCTL=0xC0`), NVS, Seitentasten (`BOOT` / `PWR`) & USB-Konsole |
| `ui.c`, `app_host.h` | **Launcher (`POCKET D20`)**, `AppDesc`-Host, großes 3-Karten-Swipe-Karussell (`304×200`), goldene Einstellungs-Kachel, Akku-Pill, kontextabhängiger Einzelspiel-Reset, 1-/3-Min. Dim/Light-Sleep (Touch-IRQ `GPIO11`), `< Menue`-Button & `BOOT`-Longpress |
| `pmic_axp2101.h/.c` | **AXP2101** I2C-PMIC-Treiber (`0x34`) für Akkustand (%), Spannung (mV), Ladestatus & USB-Erkennung |
| `app_lang.h/.c` | Globale Sprachverwaltung (**DE / EN**) mit NVS-Speicherung (`pocket_cfg/lang`) |
| `app_audio.h/.c` | **ES8311** + I2S1 Audio-Treiber, FreeRTOS-Task (`app_sfx` auf Core 1) mit Software-Mixing (BGM + 2 parallele SFX-Stimmen), 20 BGM-Loops, 40 SFX, Mute/Musik-Toggle & Lautstärke (`pocket_cfg/snd`, `pocket_cfg/bgm`, `pocket_cfg/vol`) |
| `highscores.h/.c` | Persistente **Top-5-Ranglisten** in NVS mit touchfreundlichem 4-stelligen Buchstaben-Rad (`A–Z`, `0–9`, `.`, Leerzeichen) |
| `imu_qmi8658.h/.c` | **QMI8658** I2C-6-Achsen-IMU (`0x6B`, ±8 g, 250 Hz) mit 180°-Achs-Mapping (`gx = -ay`, `gy = -ax`) & **3D-Rodrigues-Nullpunkt-Kalibrierung** (`ImuTiltZero`) |
| `dungeon.h/.c`, `dungeon_app.h/.c` | **Dungeon D20**: Rundenbasierter W20-Dungeon-Crawler, Ausrüstungs-Sprites, Bosse & Reset-Dialog |
| `dice_app.h/.c` | **Würfel-Beutel / Dice Bag**: W4–W100, 1×–4× Würfel, Animation, Nat-20/Nat-1-Highlights & Verlauf |
| `magic8_app.h/.c`, `magic8_art.h/.c`, `magic8_answers.h` | **Magic 8-Ball**: Schüttel-/Flip-Steuerung, 3 Modi, 156 DE/EN-Antworten, On-Demand-zlib-Entpacken in PSRAM |
| `maze_app.h/.c` | **Katakomben-Labyrinth / Catacomb Maze**: 6 prozedurale RPG-Level, QMI8658-Neigung, `Zero`-Kalibrierung, Fallen, Gold, Level-Countdown, Restzeit-Punkte & Highscore (`pocket_maze`) |
| `lockpick_app.h/.c` | **Schlossknacker / Lockpick Ring**: 25 Level, 3–5 konzentrische Ringe, volle Touch-Breite, Pin-Einrast-SFX, Zeitbonus & Top-5 (`pocket_lock`) |
| `kaiser_app.h/.c` | **Pocket Kaiser**: Rundenbasierte Reichsverwaltung, 1-%-Steuern, Alterung & Sterblichkeit ab 21, In-Game-Reset & Top-5 (`pocket_kaiser`) |
| `shufflepuck_app.h/.c` | **Tavernen-Puck / Tavern Puck**: Tavernen-Airhockey mit Finger-Offset, fairer KI & Siegesserie (`pocket_puck`) |
| `insult_duel_app.h/.c` | **Schwert-Spott / Sword Quip**: Beleidigungs-Schwertduell gegen 3 Tavernen-Gegner mit 12 DE/EN-Spruchpaaren (`pocket_duel`) |
| `lemmings_app.h/.c` | **Mini-Goblins**: 1-Bildschirm-Puzzle mit 3 Leveln (*Brücke, Graben, Stopper, Schirm*, `pocket_goblin`) |
| `tilt_pong_app.h/.c` | **Schild-Duell / Shield Duel**: Ritter-Schildkampf per Neigung inkl. `Zero`-Kalibrierung & fairer KI (`pocket_tpong`) |
| `forge_app.h/.c` | **Glutschmiede / Ember Forge**: 15-stufiges Amboss-Timing-Spiel & Top-5 (`pocket_forge`) |
| `alchemy_app.h/.c` | **Alchemie-Kessel / Alchemy Cauldron**: Nachtschatten-Gift, Drachensäure & Quecksilber abmessen, Tippen wechselt Zutat, Häkchen & Auto-Brauen (`pocket_alch`) |
| `archery_app.h/.c` | **Bogen-Turnier / Archery Duel**: Runde Zielscheibe mit unruhigem Fadenkreuz, 2D-Wind & 5 Pfeilen (`pocket_arch`) |
| `dodger_app.h/.c` | **Feuerflucht / Ember Dodge**: Feuerball-Survival-Arena mit Goldmünzen & Top-5 (`pocket_dodge`) |
| `rune_echo_app.h/.c` | **Runen-Echo / Rune Echo**: Solo-Top-5 & Pass-and-Play (2–6 Spieler) mit 6 leuchtenden Runen & Pentatonik-Tönen (`pocket_echo`) |
| `unstable_orb_app.h/.c` | **Instabiler Kristall / Unstable Orb**: Heiße Kartoffel (2–6 Spieler) mit 4 Blitz-Mini-Aufgaben & Countdown-Explosion (`VERLIERER!`/`LOSER!`) |
| `rune_orbs_app.h/.c` | **Silberkugeln / Silver Orbs**: 15-stufiges Kugel-Geschicklichkeitsspiel (Seifenblasen-Deckel), Gefahren-Rand ab L8 (`-3 s`) & Lava-KO ab L12 (`pocket_orbs`) |
| `dragon_flight_app.h/.c` | **Drachenflug / Dragon Flight**: Sanfter Hold-to-Rise-Höhlenflug mit Felssäulen, Goldmünzen & Top-5 (`pocket_dragon`) |
| `lead_pouring_app.h/.c` | **Bleigießen / Oracle Cast**: 4-Phasen-Silvester-Orakel (Schmelzen, Nach-unten-Kippen & Gießen, Zisch-Dampf & 18 Metallfiguren mit DE/EN-Deutung) |
| `settings_app.h/.c` | **Einstellungen / Settings**: Swipe-Down-Overlay auf `lv_layer_top()` (pausiert Spiele) für Sprache, Musik, Ton/SFX, Lautstärke & Helligkeit (`pocket_cfg`) |
| `art.h/.c`, `embed/*.img` | Eingebettete Fantasy-Sprites (Rassen, Rüstungen, Waffen, Helme, Schilde, Biome, Monster, FX) |
| `embed_m8/*.imgz` | 26 zlib-komprimierte Magic-8-Ball-Grafiken (~355 KB im Flash, erzeugt mit `scripts/pack-magic8-art.py`) |

## Wichtige LVGL-/Hardware-Konventionen
- Alle Touch-Buttons liegen auf dem Root-Screen und nutzen ausschließlich `LV_EVENT_PRESSED` (kein `LV_EVENT_CLICKED`).
- Das Panel läuft in 180°-Hardware-Rotation (`MADCTL=0xC0`); Touch-Koordinaten und QMI8658-Achsen (`gx = -ay`, `gy = -ax`) sind entsprechend ausgerichtet.
- Auf RGB565A8-Sprites im runden `clip_corner`-Container werden niemals `lv_image_set_rotation` oder `lv_image_set_scale` aufgerufen.
- Partitionstabelle (`device/partitions.csv`): `factory` = 6 MB, `storage` = 9 MB.

## Build & Flash

ESP-IDF v5.5.x, Target `esp32s3`:

```bash
cd device
. $IDF_PATH/export.sh
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

Windows PowerShell (mit ESP-IDF v5.5.2):

```powershell
$env:PATH = "C:\Users\stone\.espressif\tools\idf-python\3.11.2;" + $env:PATH
. C:\Users\stone\esp\v5.5.2\esp-idf\export.ps1
cd device
idf.py build
idf.py -p COM4 flash
```

Werks-Backup wiederherstellen (falls benötigt): `./scripts/restore-flash.sh backups/20260920-144530/full-flash.bin`.
