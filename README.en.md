# Pocket D20

[Deutsch](README.md) | **English**

A playable **fantasy & tabletop suite** for the **Waveshare ESP32-S3-Touch-AMOLED-1.75** (round 466×466 AMOLED touch display) built on ESP-IDF v5.5 and LVGL 9.

## Web Flasher (Flash directly in your browser)

You can install the ready-to-run firmware over USB-C directly from your browser without installing ESP-IDF (**Chrome, Edge, Brave, or Opera** via ESP Web Tools):

**[https://stonerrock.github.io/Pocket-D20/](https://stonerrock.github.io/Pocket-D20/)**

On the same page you can also try all 21 games before flashing via the **true 1:1 WebAssembly browser preview** (including touch/swipe, virtual tilt pad / arrow keys / phone tilt sensor, Web Audio & **global online high scores** powered by Cloudflare Workers + D1 with local `localStorage` fallback).

The static page files, merged ESP32-S3 firmware (`pocket-d20-merged.bin`, **v1.8.0**), and WebAssembly simulator live in [`docs/`](docs/) (`docs/index.html`, `docs/manifest.json`, `docs/firmware/pocket-d20-merged.bin`, `docs/sim/`).

The firmware boots into an extensible **swipe carousel (`POCKET D20`)** with **large app cards**, a **swipe-down Settings overlay with game pause** (DE/EN, music, sound, volume & display brightness), **3D IMU zero calibration** for any holding angle, **synthesized audio with real-time theremin synth, 22 original background music loops & 42 SFX** (via the built-in ES8311 speaker), an **AXP2101 battery indicator**, **real ESP32-S3 light sleep (3 min, touch-only wake)**, **contextual per-game save reset**, and **21 games**:

1. **Dungeon D20** – Turn-based D&D d20 dungeon crawler
2. **Dice Bag / Würfel-Beutel** – Polyhedral tabletop dice roller (d4 to d100) with animation, highlights, and history
3. **Magic 8-Ball** – Shake oracle powered by the motion sensor with 156 bilingual answers
4. **Catacomb Maze / Katakomben-Labyrinth** – RPG tilt maze (6 levels) with coins, traps, potions, per-level countdown, time-bonus points & high score
5. **Lockpick Ring / Schlossknacker** – 25-level treasure-chest timing minigame with 3–5 pins, full-width touch, pin-click SFX, time bonus & Top-5 leaderboard
6. **Pocket Kaiser** – Turn-based kingdom strategy with 1% tax steps, aging & mortality from age 21, in-game reset & Top-5 leaderboard
7. **Tavern Puck / Tavernen-Puck** – Tavern air-hockey on a tavern table with thumb-offset paddle and fair AI
8. **Sword Quip / Schwert-Spott** – Insult sword duel against 3 tavern rivals with 12 original DE/EN comeback pairs
9. **Mini Goblins / Mini-Goblins** – Single-screen puzzle with 3 levels (*Bridge, Dig, Stop, Glider*)
10. **Shield Duel / Schild-Duell** – Knight shield duel controlled by tilt with zero calibration
11. **Ember Forge / Glutschmiede** – 15-level anvil timing game (Iron Dagger to Mythic Runeblade) with Top-5 leaderboard
12. **Alchemy Cauldron / Alchemie-Kessel** – Tilt to pour exact Nightshade Venom, Dragon Acid & Quicksilver (tap switches vial, checkmarks & auto-brew) with Top-5 leaderboard
13. **Archery Duel / Bogen-Turnier** – Round target with unsteady tilt crosshair, 2D wind (5 arrows) & Top-5 leaderboard
14. **Ember Dodge / Feuerflucht** – Circular fireball survival arena with coins & Top-5 leaderboard
15. **Rune Echo / Runen-Echo** – Solo high score & Pass-and-Play (2–6 players) with 6 glowing runes & unique synth tones
16. **Unstable Orb / Instabiler Kristall** – Pass-and-Play hot potato (2–6 players) with 4 quick mini-tasks & hidden fuse
17. **Silver Orbs / Silberkugeln** – 15-level marble balance dexterity game (bubble-lid style) with glowing hazard rim from L8, pillars, countdown & Top-5 leaderboard
18. **Dragon Flight / Drachenflug** – Hold-to-rise cavern flyer with scrolling rock pillars, gold coins & Top-5 leaderboard
19. **Oracle Cast / Bleigießen** – Interactive New Year metal-pouring oracle (melt, pour, sizzle & 18 shiny figures with DE/EN fortunes)
20. **Ouroboros / Lindwurm** – Round RPG snake with Touch or Tilt control, gold coins, bonus rubies, stone pillars & Top-5 leaderboard
21. **Aether Theremin / Äther-Theremin** – Real-time theremin game & synth with touch (pitch/volume), tilt (pitch bend, vibrato, timbre & hands-free Air mode), 4 waveforms, Resonance Hunt & Top-5 leaderboard

---

## Apps & Features Overview

### Main Menu (Swipe Carousel)
- **Modular app-host system** ([app_host.h](device/main/app_host.h), [ui.c](device/main/ui.c)) – new apps can be added with a single entry in `k_apps[]`. Pure **swipe navigation** (left/right) across a uniform 3-card carousel with large **`304×200` cards**, dot indicators, and **two-tap launching** (**1st tap** = gold highlight, **2nd tap** = launch).
- **Global battery indicator (AXP2101)** ([pmic_axp2101.h](device/main/pmic_axp2101.h), [pmic_axp2101.c](device/main/pmic_axp2101.c)) – compact pill with charge bar, percentage, charging indicator (`+`), or `USB` when no battery is connected; visible in the launcher and top-right inside every app.
- **Auto-dim & real ESP32-S3 light sleep** – after **1 minute** of inactivity the AMOLED dims proportionally to the configured brightness (~20%, min. 8%) and music ducks smoothly to ~28%; after **3 minutes** music stops and the ESP32-S3 enters **light sleep** (RAM and game state remain intact). **Wakes purely by touching the screen** (CST9217 touch IRQ `GPIO11`), with no hidden buttons required.
- **Swipe-down Settings & contextual reset** – language (`pocket_cfg/lang`), music toggle (`pocket_cfg/bgm`), sound/SFX & volume (`pocket_cfg/snd`, `pocket_cfg/vol`), and **display brightness** (`pocket_cfg/bright`, `20–100%`) open anytime via **swiping down from the top** as an overlay (`lv_layer_top()`), cleanly pausing any running game. In the main menu the **`Reset`** button (with confirmation modal *Yes / No*) appears only for apps with saved data and erases only that single app's save/high score.
- **Navigation**: Touch input (`LV_EVENT_PRESSED`) plus side buttons (`BOOT` / `PWR`). Return to the main menu from any app via the **`< Menu` / `< Menue`** button at the top or by **holding the `BOOT` button (~800 ms)**.
- **Persistent Top-5 leaderboards** ([highscores.h](device/main/highscores.h), [highscores.c](device/main/highscores.c)) – shared NVS module with a touch-friendly **4-letter name wheel** (`A–Z`, `0–9`, `.`, and space) used by all 16 high-score games (Catacomb Maze, Lockpick Ring, Pocket Kaiser, Tavern Puck, Sword Quip, Mini Goblins, Shield Duel, Ember Forge, Alchemy Cauldron, Archery Duel, Ember Dodge, Rune Echo, Silver Orbs, Dragon Flight, Ouroboros & Aether Theremin).

### 1. Dungeon D20 (`dungeon.h/.c`, `dungeon_app.h/.c`)
- **Character creation**: 4 races (*Human, Orc, Elf, Undead*) × 4 classes (*Warrior, Ranger, Mage, Rogue*) with race/class bonuses, live stat preview (`HP / AC / +ATK`), and paper-doll preview.
- **Dungeon structure**: Rotating biomes (*Greenroad, Ironpit, Moonwood, Barrow, Ashfen*), 5 rooms per floor (combat, treasure chest with d20 roll & trap risk, campfire, room 5 = boss).
- **Turn-based d20 combat**: Transparent `d20 + ATK vs. AC` rolls, Nat 20 crit, Nat 1 fumble, enemy intents (*Attack / Heavy Strike / Heal*), 4 actions (*Attack, Block with +5 AC & cooldown reduction, class special ability, Healing Potion as a bonus action*).
- **Visible gear & progression**: Upgrades for armor (cloth → leather → mail → plate), weapons (stick → hatchet → spear → rune blade), helmets (cap → coif → iron helm), and shields (round shield → tower shield) render live on the hero sprite.
- **Run management**: Active runs stay in RAM when returning to the launcher; start over any time with the **`Reset` / `Neu`** button (with confirmation dialog `New Run? Yes / No`).
- **Sound effects**: Combat & loot SFX (hit, crit, Nat 1, block, potion/campfire, coins/treasure, level up, game over).

### 2. Dice Bag / Würfel-Beutel (`dice_app.h/.c`)
- **Dice types**: `d4`, `d6`, `d8`, `d10`, `d12`, `d20`, `d100` (German `W4`–`W100`) and **1× to 4× dice** at once.
- **Feedback**: Short animated roll (~480 ms) with dice rattle SFX, large 32-px total, and individual roll breakdown for multi-dice throws.
- **D&D d20 highlights**: **Nat 20** in **gold** (with spark FX & fanfare), **Nat 1** in **red** (with fumble sound), and a compact **history** of the last 4 rolls.
- **Side buttons**: `PWR` rolls, short `BOOT` cycles the die type.

### 3. Magic 8-Ball (`magic8_app.h/.c`, `magic8_art.h/.c`, `magic8_answers.h`, `imu_qmi8658.h/.c`)
Adapted from **Magic 8 Ball** (original: *Razvan Costache*, original repo [`rcostache230/magic-8-ball`](https://github.com/rcostache230/magic-8-ball)).
- **Motion controls (QMI8658 IMU)**: Shake, hard shake (easter eggs), face-down flip (flip over & back up), and tilt parallax with spring physics for the floating "8" — also triggerable by tap or `PWR`.
- **3 modes**: **Oracle** (with Common, Rare, Legendary incl. gold sparks, glitch effect, and secret easter eggs), **Classic** (the 20 traditional Magic 8-Ball answers), and **Roast** (with custom Roast artwork).
- **156 bilingual answers (DE / EN)**: Tied directly to the global NVS language (plus a quick `DE`/`EN` toggle at the bottom).
- **Animations & effects**: 5 rarity triangles, 16-frame tumbling die, rising bubbles, golden Legendary sparks, and mystical chime / Legendary arpeggio on reveal.
- **Compact internal flash assets**: All 26 high-res original graphics are stored zlib-compressed (~355 KB) in internal 16 MB flash (`device/main/embed_m8/*.imgz`), decompressed on demand into PSRAM when opening the app, and freed on exit.

### 4. Catacomb Maze / Katakomben-Labyrinth (`maze_app.h/.c`)
- **Dark catacomb look**: Procedurally rendered round 340×340 stone arena in PSRAM with rune rings, 3D-beveled stone walls, gold gatepost rivets, drop shadows, and a glowing crystal hero orb.
- **6 handcrafted levels**: *Rune Courtyard*, *Hall of Blades*, *Vault Labyrinth*, *Abyss Spiral*, *Warden's Crypt*, and *Sanctum of Light* — all traps have generous wall clearance and every level (including all coins & potions) is verified safely solvable.
- **Controls & RPG mechanics**: Smooth 50 Hz tilt control via the **QMI8658** IMU including **`Zero` / `Null` calibration**, 3 hearts, gold coins (`+25 pts`), healing potions (`+50 pts` at full hearts), spike/abyss traps, pulsing portal (`100 × level + 10 × remaining seconds`), fair **per-level countdown** (`35–75 s`, red at `≤ 10 s`, game over at `0:00`), and NVS persistence (`pocket_maze`) for high score (`best_score`), best time, and gold.
- **Sound effects**: Subtle stone clack on wall bounce, deep "plop"/damage sound on traps, coin chime, potion sound, game over, and magical portal chime.

### 5. Lockpick Ring / Schlossknacker (`lockpick_app.h/.c`)
- **Treasure-chest look**: Dark iron/bronze vault with up to **5 concentric lock rings** (native LVGL 9 arcs, smooth 50 Hz / 20 ms), golden sweet-spot arc, rotating marker, and central keyhole medallion with hit/break/open flash.
- **Multi-stage timing gameplay & time bonus**: **25 levels** with full-width touch — tap anywhere on the lock (or press `PWR`) as the marker crosses the golden sweet spot. Each locked pin gives crisp metallic click/ping feedback. Each pin and chest alternates direction & sweet-spot position, speeds up, and narrows the target zone. Faster unlocks award **time-bonus points** per chest (`base + time bonus`).
- **Lockpicks & Top-5 leaderboard**: 3 lockpicks per chest; misses break a lockpick (0 = lock jammed / game over). Top-5 runs open a **4-letter name wheel** (`A–Z`/`0–9`), persisted in NVS (`pocket_lock`) and viewable via **`Top 5`**.

### 6. Pocket Kaiser (`kaiser_app.h/.c`)
- **Turn-based kingdom strategy**: Year, ruler age, title (*Citizen → Knight → Baron → Count → Duke → King → Emperor*), gold, grain, population, land, mills, markets, and soldiers across 3 tabs (*Trade / Realm / Rank*).
- **Fine tax & mortality**: Taxes in **`±1%` steps** (`5–30%`), starting age **20**, annual mortality risk starting at **age 21** (fever, hunting accident, poison, plague, or old age/heart failure at 45+, capped at 65), random events, and NVS persistence (`pocket_kaiser`) including a **Top-5 leaderboard with 4-letter name wheel**.

### 7. Tavern Puck / Tavernen-Puck (`shufflepuck_app.h/.c`)
- **Tavern air-hockey**: Dark wooden table with rune markings, 50 Hz physics, fair AI, first to 5 goals wins. Your paddle floats **28 px above your fingertip** so your thumb never obscures it. Wins & streak saved in NVS (`pocket_puck`).

### 8. Sword Quip / Schwert-Spott (`insult_duel_app.h/.c`)
- **Insult sword duel**: Face 3 tavern rivals (*Rustbeard*, *Captain Bladebane*, *Baron von Quip*). Pick the matching comeback from 3 buttons across 12 original bilingual fantasy/pirate quip pairs (first to 3 hits wins, NVS `pocket_duel`).

### 9. Mini Goblins / Mini-Goblins (`lemmings_app.h/.c`)
- **Single-screen puzzle**: 3 compact levels (*The Chasm*, *Deep Shaft*, *Catacombs*) on a `14×8` block grid. Guide goblins from the portal to the treasure chest using **Bridge, Dig, Stop & Glider** tools (with generous tap radius & smart bridge/dig placement, NVS `pocket_goblin`).

### 10. Shield Duel / Schild-Duell (`tilt_pong_app.h/.c`)
- **Tilt pong**: Knight shield duel controlled via the **QMI8658 tilt sensor** (with `Zero` calibration), fair AI opponent, first to 5 goals wins, and NVS win streak (`pocket_tpong`).

### 11. Ember Forge / Glutschmiede (`forge_app.h/.c`)
- **15-level anvil timing**: Forge weapons from Iron Dagger to Mythic Runeblade with faster sparks, narrower gold zones, anvil SFX, and a **Top-5 leaderboard** (`pocket_forge`).

### 12. Alchemy Cauldron / Alchemie-Kessel (`alchemy_app.h/.c`)
- **Tilt potion brewing**: Measure **Nightshade Venom** (green), **Dragon Acid** (red), and **Quicksilver** (violet/blue) precisely (tap switches to the next unfinished vial, overfilling explodes!). Finished vials display a **checkmark badge**; once all 3 are done, the cauldron **brews automatically** (`pocket_alch`, **Top-5 leaderboard**).

### 13. Archery Duel / Bogen-Turnier (`archery_app.h/.c`)
- **Target & 2D wind**: Aim with the **QMI8658 tilt sensor** (with hand sway, arm fatigue & spring inertia), compensate for **2D wind**, and shoot 5 arrows per round at the tight 10-point center (`pocket_arch`, **Top-5 leaderboard**).

### 14. Ember Dodge / Feuerflucht (`dodger_app.h/.c`)
- **Survival arena**: Tilt to dodge accelerating fireballs in the circular arena and collect gold coins for the **Top-5 leaderboard** (`pocket_dodge`).

### 15. Rune Echo / Runen-Echo (`rune_echo_app.h/.c`)
- **Solo & Pass-and-Play (2–6 players)**: 6 glowing runes arranged in a ring with distinct pentatonic synth tones (`APP_SFX_RUNE_1..6`). **Solo mode** tracks the longest chain in the **Top-5 leaderboard** (`pocket_echo`). **Pass-and-Play mode** lets each player repeat the chain and add +1 rune until one winner remains.

### 16. Unstable Orb / Instabiler Kristall (`unstable_orb_app.h/.c`)
- **Hot Potato (2–6 players)**: A pulsing crystal ticks faster toward a random hidden explosion. Complete quick mini-tasks (**tap 3×**, **shake**, **tilt**, or **tap the gold rune**) to pass it on — exploding costs 1 heart (start: 2 hearts).

### 17. Silver Orbs / Silberkugeln (`rune_orbs_app.h/.c`)
- **15-level marble balance dexterity**: Tilt 1 to 7 glowing orbs simultaneously into round recesses — with orb-to-orb physics, gentle capture, and pop-out on heavy tilt. Levels **8–11** apply `-3 s` on rim touch, levels **12–15** feature a lethal lava rim! (`+15 pts/s` time bonus & **Top-5 leaderboard** in `pocket_orbs`).

### 18. Dragon Flight / Drachenflug (`dragon_flight_app.h/.c`)
- **Hold-to-rise cavern flyer**: Hold to rise with wing-flap SFX & fire tail, release to descend. Scrolling rock pillars (`+10 pts`), gleaming gold coins (`+15 pts`), rising speed & **Top-5 leaderboard** (`pocket_dragon`).

### 19. Oracle Cast / Bleigießen (`lead_pouring_app.h/.c`)
- **4-phase New Year oracle**: Melt metal over a flickering candle → **tilt down & pour** → realistic **sizzle SFX & rising steam** → one of **18 shiny metallic figures** with a playful DE/EN fortune and instant *“Cast Again”* button.

### 20. Ouroboros / Lindwurm (`lindwurm_app.h/.c`)
- **Round RPG snake**: Guide a glowing emerald wyrm via **Touch** (smooth steering toward your finger) or **Tilt** (with 3D zero calibration) around a circular stone arena. Eat gold coins (`+10 pts`) and blinking ruby gems (`+35 pts`), avoid the glowing rim, your own tail, and stone pillars appearing at lengths 10/18/26. Includes a **Top-5 leaderboard** (`pocket_wyrm`).

### 21. Aether Theremin / Äther-Theremin (`theremin_app.h/.c`)
- **Real-time theremin game & instrument**: Produce continuous theremin tones (2 octaves `C4–C6`) via **Touch** (X = pitch, Y = volume) and **Tilt** (left/right = pitch bend & vibrato, forward/back = timbre/overtones).
- **2 modes & 4 waveforms**: In **Game Mode (Resonance Hunt)**, catch drifting target tones with audible reference cues, combo multipliers (`x1–x5`), violet **2× Tilt-Bonus orbs**, and a **Top-5 leaderboard** (`pocket_therem`). In **Free Play**, switch between **Glissando**, **Pentatonic**, and hands-free **Air mode** (played purely by tilting) plus 4 waveforms (*Aether, Crystal, Organ, Synth*).

### Swipe-Down Settings (`settings_app.h/.c`)
- **Overlay on `lv_layer_top()`**: Swipe down from the top inside the launcher or mid-game (pauses timers, countdowns & physics until closed); controls language (`EN / DE`), music (`ON / OFF`), sound/SFX (`ON / OFF`), volume (`0–100%` in 20% steps), and **display brightness (`20–100%`)**, persisted in NVS (`pocket_cfg`).

### Synthesized Audio & Music System (`app_audio.h/.c`)
- Uses the built-in **ES8311 DAC** and **NS4150B amplifier** via `bsp_audio_codec_speaker_init()` (I2S1, 22050 Hz, 16-bit mono) in a dedicated FreeRTOS task (`app_sfx`, priority 6) pinned to **Core 1** with **real-time software mixing** (BGM + 2 parallel SFX voices + continuous real-time theremin synthesizer).
- **42 sound effects**, **22 original, royalty-free chiptune/synth loops**, and **4 real-time theremin waveforms** — heavy-metal/dungeon-synth in the launcher plus a distinct loop per game (toggleable independently via **`Music: ON/OFF`** in Settings, ~28% ducking when dimmed, muted during light sleep).

---

## Hardware (Waveshare ESP32-S3-Touch-AMOLED-1.75)

| Component | Chip / Bus | Usage in Pocket D20 |
| --- | --- | --- |
| MCU | ESP32-S3R8, 240 MHz, 16 MB Flash, 8 MB Octal PSRAM | Firmware, LVGL 9, PSRAM asset unpacking |
| Display | CO5300 QSPI AMOLED, 466×466 round | Launcher, sprites, procedural arenas, animations |
| Touch | CST9217 (I2C, `0x5A`) | All touch buttons (`LV_EVENT_PRESSED`) |
| Motion | QMI8658 6-axis IMU (I2C, `0x6B`) | Magic 8-Ball, Catacomb Maze, Shield Duel, Alchemy Cauldron, Archery Duel, Ember Dodge, Unstable Orb, Silver Orbs, Oracle Cast, Ouroboros & Aether Theremin (3D zero for any holding angle) |
| Audio | ES8311 Codec (I2S1 + I2C) + NS4150B Amp (`GPIO46`) | 42 SFX + 22 chiptune BGM loops + real-time theremin synth (Core 1) |
| Buttons | `BOOT` (`GPIO0`), `PWR` (TCA9554 P4) | Quick controls & hold `BOOT` = main menu |
| Power | AXP2101 PMIC (I2C, `0x34`) | Live battery level, charging state & USB detection |
| RTC / SD | PCF85063, microSD (1-bit SDMMC) | Present on board |

Partition table ([device/partitions.csv](device/partitions.csv)): `factory` = **6 MB**, `storage` (SPIFFS) = **9 MB**, `nvs` = 24 KB.

---

## Build & Flash (ESP-IDF v5.5.x)

See [`device/README.md`](device/README.md) for firmware module details.

### Windows (PowerShell with local ESP-IDF v5.5.2)
```powershell
# If a newer system Python is on PATH, prepend IDF Python:
$env:PATH = "C:\Users\stone\.espressif\tools\idf-python\3.11.2;" + $env:PATH
. C:\Users\stone\esp\v5.5.2\esp-idf\export.ps1
cd device
idf.py build
idf.py -p COM4 flash
```

### Linux / macOS
```bash
cd device
. $IDF_PATH/export.sh
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

## Origins & Upstream Projects

- **ProgressQuest-Esp32 / Tami** (*noperai42-eng*, MIT): Provides the original hardware/BSP foundation, fantasy sprites (`device/main/embed/*.img`), factory flash backup (`backups/20260920-144530/full-flash.bin`), and the historical idle-RPG desktop simulator in `app/` and `host/` (`Makefile` targets `make test`, `make sim`, `make gfx`). The ESP32-S3 device itself now runs **Pocket D20** as described above.
- **Magic 8 Ball** (original: **Razvan Costache**, original repo [`rcostache230/magic-8-ball`](https://github.com/rcostache230/magic-8-ball)): Basis for the Magic 8-Ball app, QMI8658 orientation & shake logic, and answer texts (**MIT License**), as well as the 26 original graphics in `device/main/embed_m8/*.imgz` (**CC BY-NC-SA 4.0**, non-commercial).

---

## Licenses & Credits

- **Project code**: [MIT License](LICENSE) — Copyright (c) 2026 noperai42-eng (upstream *ProgressQuest-Esp32 / Tami* base) and extensions in this repository.
- **Third-party, upstream & assets**: Full license and copyright notices — especially for **Magic 8 Ball** (code: MIT; graphic assets in `device/main/embed_m8/*.imgz`: **CC BY-NC-SA 4.0**, Copyright (c) 2026 Razvan Costache), **Waveshare BSP**, **LVGL**, **ESP-IDF / Espressif components**, and the historical **Progress Quest / pq-cli** references — are listed in [`NOTICE`](NOTICE).
