#ifndef LV_CONF_H
#define LV_CONF_H

#include <stdint.h>

/* Farben & Display passend zu Waveshare 1.75" AMOLED (RGB565) */
#define LV_COLOR_DEPTH            16
#define LV_COLOR_16_SWAP          0

/* Standard-C Speicher & Strings (entspricht CONFIG_LV_USE_CLIB_*=y) */
#define LV_USE_STDLIB_MALLOC      LV_STDLIB_CLIB
#define LV_USE_STDLIB_STRING      LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF     LV_STDLIB_CLIB

#define LV_DEF_REFR_PERIOD        16
#define LV_DPI_DEF                130
#define LV_USE_OS                 LV_OS_NONE

/* Software-Renderer & Farbformate */
#define LV_USE_DRAW_SW            1
#define LV_DRAW_SW_SUPPORT_RGB565    1
#define LV_DRAW_SW_SUPPORT_RGB565A8  1
#define LV_DRAW_SW_SUPPORT_ARGB8888  1
#define LV_DRAW_SW_SUPPORT_A8        1
#define LV_DRAW_SW_SUPPORT_I1        0
#define LV_DRAW_SW_SUPPORT_L8        0
#define LV_DRAW_SW_SUPPORT_AL88      0
#define LV_DRAW_SW_SUPPORT_RGB888    0
#define LV_DRAW_SW_SUPPORT_XRGB8888  0
#define LV_DRAW_SW_COMPLEX           1

/* Schriften wie in device/sdkconfig.defaults */
#define LV_FONT_MONTSERRAT_14     1
#define LV_FONT_MONTSERRAT_16     1
#define LV_FONT_MONTSERRAT_20     1
#define LV_FONT_MONTSERRAT_32     1
#define LV_FONT_DEFAULT           &lv_font_montserrat_14
#define LV_USE_FONT_COMPRESSED    1

/* Widgets & Theme */
#define LV_USE_ANIMIMG            0
#define LV_USE_ARC                1
#define LV_USE_BAR                1
#define LV_USE_BUTTON             1
#define LV_USE_BUTTONMATRIX       0
#define LV_USE_CALENDAR           0
#define LV_USE_CANVAS             0
#define LV_USE_CHART              0
#define LV_USE_CHECKBOX           0
#define LV_USE_DROPDOWN           0
#define LV_USE_IMAGE              1
#define LV_USE_IMAGEBUTTON        0
#define LV_USE_KEYBOARD           0
#define LV_USE_LABEL              1
#define LV_USE_LED                0
#define LV_USE_LINE               1
#define LV_USE_LIST               0
#define LV_USE_MENU               0
#define LV_USE_MSGBOX             0
#define LV_USE_ROLLER             0
#define LV_USE_SCALE              0
#define LV_USE_SLIDER             0
#define LV_USE_SPAN               0
#define LV_USE_SPINBOX            0
#define LV_USE_SPINNER            0
#define LV_USE_SWITCH             0
#define LV_USE_TABLE              0
#define LV_USE_TABVIEW            0
#define LV_USE_TEXTAREA           0
#define LV_USE_TILEVIEW           0
#define LV_USE_WIN                0

#define LV_USE_THEME_DEFAULT      1
#define LV_THEME_DEFAULT_DARK     1
#define LV_USE_THEME_SIMPLE       0
#define LV_USE_THEME_MONO         0

#define LV_USE_LOG                0
#define LV_USE_ASSERT_NULL        0
#define LV_USE_ASSERT_MALLOC      0
#define LV_USE_ASSERT_STYLE       0
#define LV_USE_ASSERT_MEM_INTEGRITY 0
#define LV_USE_ASSERT_OBJ         0

#define LV_USE_OBJ_NAME           0
#define LV_USE_OBSERVER           0
#define LV_USE_SYSMON             0
#define LV_USE_SNAPSHOT           0
#define LV_USE_IMGFONT            0
#define LV_USE_LODEPNG            0
#define LV_USE_LIBPNG             0
#define LV_USE_BMP                0
#define LV_USE_TJPGD              0
#define LV_USE_LIBJPEG_TURBO      0
#define LV_USE_GIF                0
#define LV_USE_QRCODE             0
#define LV_USE_BARCODE            0
#define LV_USE_FREETYPE           0
#define LV_USE_TINY_TTF           0
#define LV_USE_RLOTTIE            0
#define LV_USE_THORVG_INTERNAL    0
#define LV_USE_THORVG_EXTERNAL    0
#define LV_USE_LZ4_INTERNAL       0
#define LV_USE_LZ4_EXTERNAL       0
#define LV_USE_FFMPEG             0
#define LV_USE_DEMO_WIDGETS       0
#define LV_BUILD_EXAMPLES         0

#endif /* LV_CONF_H */
