#!/usr/bin/env bash
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-/tmp/pd20_web_sim}"
OUT_DIR="${OUT_DIR:-$REPO_ROOT/docs/sim}"
LVGL_DIR="${LVGL_DIR:-$REPO_ROOT/device/managed_components/lvgl__lvgl}"

mkdir -p "$BUILD_DIR" "$OUT_DIR"

if [ ! -f "$LVGL_DIR/lvgl.h" ]; then
    LVGL_DIR="$BUILD_DIR/lvgl"
    if [ ! -f "$LVGL_DIR/lvgl.h" ]; then
        echo "Cloning LVGL v9.6.1 into $LVGL_DIR ..."
        git clone --depth 1 --branch v9.6.1 https://github.com/lvgl/lvgl.git "$LVGL_DIR"
    fi
fi

echo "Generating embedded assets C file ..."
python3 "$REPO_ROOT/web_sim/gen_assets.py" "$REPO_ROOT" "$BUILD_DIR/web_assets.c"

echo "Collecting LVGL core + sw draw + font sources ..."
mapfile -t LVGL_SRCS < <(find "$LVGL_DIR/src" -name '*.c' \
    ! -path '*/demos/*' \
    ! -path '*/examples/*' \
    ! -path '*/drivers/*' \
    ! -path '*/libs/freetype/*' \
    ! -path '*/libs/lodepng/*' \
    ! -path '*/libs/libpng/*' \
    ! -path '*/libs/libjpeg_turbo/*' \
    ! -path '*/libs/tjpgd/*' \
    ! -path '*/libs/bmp/*' \
    ! -path '*/libs/gif/*' \
    ! -path '*/libs/qrcode/*' \
    ! -path '*/libs/barcode/*' \
    ! -path '*/libs/rlottie/*' \
    ! -path '*/libs/thorvg/*' \
    ! -path '*/libs/lz4/*' \
    ! -path '*/libs/ffmpeg/*' \
    ! -path '*/libs/tiny_ttf/*' \
    ! -path '*/draw/nxp/*' \
    ! -path '*/draw/renesas/*' \
    ! -path '*/draw/vg_lite/*' \
    ! -path '*/draw/sdl/*' \
    ! -path '*/draw/opengles/*' \
    ! -path '*/draw/dma2d/*' \
    ! -path '*/draw/espressif/*' \
    ! -path '*/draw/nema_gfx/*' \
    ! -path '*/osal/lv_freertos.c' \
    ! -path '*/osal/lv_pthread.c' \
    ! -path '*/osal/lv_rtthread.c' \
    ! -path '*/osal/lv_cmsis_rtos2.c' \
    ! -path '*/osal/lv_windows.c' \
    ! -path '*/osal/lv_mqx.c' \
    ! -path '*/stdlib/builtin/*' \
    ! -path '*/stdlib/micropython/*' \
    ! -path '*/stdlib/rtthread/*' \
    | sort)

APP_SRCS=(
    "$REPO_ROOT/device/main/app_lang.c"
    "$REPO_ROOT/device/main/app_audio.c"
    "$REPO_ROOT/device/main/highscores.c"
    "$REPO_ROOT/device/main/ui.c"
    "$REPO_ROOT/device/main/dungeon.c"
    "$REPO_ROOT/device/main/dungeon_app.c"
    "$REPO_ROOT/device/main/dice_app.c"
    "$REPO_ROOT/device/main/maze_app.c"
    "$REPO_ROOT/device/main/lockpick_app.c"
    "$REPO_ROOT/device/main/kaiser_app.c"
    "$REPO_ROOT/device/main/shufflepuck_app.c"
    "$REPO_ROOT/device/main/insult_duel_app.c"
    "$REPO_ROOT/device/main/lemmings_app.c"
    "$REPO_ROOT/device/main/tilt_pong_app.c"
    "$REPO_ROOT/device/main/forge_app.c"
    "$REPO_ROOT/device/main/alchemy_app.c"
    "$REPO_ROOT/device/main/archery_app.c"
    "$REPO_ROOT/device/main/dodger_app.c"
    "$REPO_ROOT/device/main/rune_echo_app.c"
    "$REPO_ROOT/device/main/unstable_orb_app.c"
    "$REPO_ROOT/device/main/rune_orbs_app.c"
    "$REPO_ROOT/device/main/dragon_flight_app.c"
    "$REPO_ROOT/device/main/lead_pouring_app.c"
    "$REPO_ROOT/device/main/lindwurm_app.c"
    "$REPO_ROOT/device/main/theremin_app.c"
    "$REPO_ROOT/device/main/settings_app.c"
    "$REPO_ROOT/device/main/magic8_art.c"
    "$REPO_ROOT/device/main/magic8_app.c"
    "$REPO_ROOT/device/main/art.c"
)

WEB_SRCS=(
    "$REPO_ROOT/web_sim/web_main.c"
    "$REPO_ROOT/web_sim/web_nvs.c"
    "$REPO_ROOT/web_sim/web_imu.c"
    "$REPO_ROOT/web_sim/web_pmic.c"
    "$BUILD_DIR/web_assets.c"
)

echo "Compiling ${#LVGL_SRCS[@]} LVGL + ${#APP_SRCS[@]} app + ${#WEB_SRCS[@]} web files with emcc ..."

CFLAGS=(
    -O2
    -DLV_CONF_INCLUDE_SIMPLE=1
    -I"$REPO_ROOT/web_sim"
    -I"$REPO_ROOT/web_sim/shims"
    -I"$REPO_ROOT/app/include"
    -I"$REPO_ROOT/device/main"
    -I"$LVGL_DIR"
    -sUSE_ZLIB=1
    -Wno-unused-function
    -Wno-missing-field-initializers
    -Wno-#warnings
)

# Compile in parallel object cache for fast CI builds
OBJ_DIR="$BUILD_DIR/obj"
mkdir -p "$OBJ_DIR"

compile_one() {
    local src="$1"
    local base
    base="$(echo "$src" | tr '/.' '__')"
    emcc "${CFLAGS[@]}" -c "$src" -o "$OBJ_DIR/${base}.o"
}
export -f compile_one
export OBJ_DIR
export CFLAGS_STR="${CFLAGS[*]}"

# Simple parallel compile via xargs
JOBS="$(nproc 2>/dev/null || echo 4)"
printf '%s\n' "${LVGL_SRCS[@]}" "${APP_SRCS[@]}" "${WEB_SRCS[@]}" | \
    xargs -P "$JOBS" -I{} bash -c 'src="{}"; base="$(echo "$src" | tr "/." "__")"; emcc $CFLAGS_STR -c "$src" -o "$OBJ_DIR/${base}.o"'

echo "Linking pocket-d20.js + pocket-d20.wasm ..."
emcc -O2 -sUSE_ZLIB=1 \
    "$OBJ_DIR"/*.o \
    -o "$OUT_DIR/pocket-d20.js" \
    -sMODULARIZE=1 \
    -sEXPORT_NAME=PocketD20Sim \
    -sALLOW_MEMORY_GROWTH=1 \
    -sINITIAL_MEMORY=33554432 \
    -sSTACK_SIZE=2097152 \
    -sEXPORTED_FUNCTIONS='["_main","_malloc","_free","_pocket_web_pointer","_pocket_web_side_key","_pocket_web_set_boot_held","_pocket_web_set_imu","_pocket_web_shake","_pocket_web_audio_fill","_pocket_web_hs_begin","_pocket_web_hs_add","_pocket_web_hs_commit"]' \
    -sEXPORTED_RUNTIME_METHODS='["HEAPU8","HEAPF32","UTF8ToString","setValue","stringToUTF8","lengthBytesUTF8"]'

ls -lh "$OUT_DIR/pocket-d20.js" "$OUT_DIR/pocket-d20.wasm"
