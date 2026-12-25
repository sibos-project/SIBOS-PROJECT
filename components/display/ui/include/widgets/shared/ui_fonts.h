#pragma once

#include <stdint.h>
#include "custom_fonts.h"

#if defined(CONFIG_LVGL_UI_USE_BUILTIN_MONTSERRAT) && CONFIG_LVGL_UI_USE_BUILTIN_MONTSERRAT

/*
 * The first-generation presets intentionally use LVGL's built-in Montserrat
 * as a typography baseline. Keep the custom icon/symbol and terminal font
 * APIs in custom_fonts.h available to the rest of the UI.
 *
 * LVGL does not provide every small size used by the UI (notably 7 and 9 px),
 * so map those to the nearest enabled Montserrat size. The built-in family
 * has one weight; all UI_FONT_* weight variants therefore share this face.
 */
static inline const lv_font_t *ui_font_get_builtin_montserrat(uint8_t size_px)
{
    switch (size_px) {
    case 0:
    case 7:
    case 8:
        return &lv_font_montserrat_8;
    case 9:
    case 10:
        return &lv_font_montserrat_10;
    case 11:
    case 12:
        return &lv_font_montserrat_12;
    case 13:
    case 14:
        return &lv_font_montserrat_14;
    case 15:
    case 16:
        return &lv_font_montserrat_16;
    case 17:
    case 18:
    case 19:
    case 20:
        return &lv_font_montserrat_20;
    case 21:
    case 22:
        return &lv_font_montserrat_22;
    default:
        return &lv_font_montserrat_24;
    }
}

#define UI_FONT_REGULAR(size_px)  ui_font_get_builtin_montserrat((uint8_t)(size_px))
#define UI_FONT_MEDIUM(size_px)   ui_font_get_builtin_montserrat((uint8_t)(size_px))
#define UI_FONT_SEMIBOLD(size_px) ui_font_get_builtin_montserrat((uint8_t)(size_px))
#define UI_FONT_BOLD(size_px)    ui_font_get_builtin_montserrat((uint8_t)(size_px))

#else

/* Shared Inter typography for the optimized and test UI profiles. */
#define UI_FONT_REGULAR(size_px)  custom_font_get((size_px), CUSTOM_FONT_WEIGHT_REGULAR)
#define UI_FONT_MEDIUM(size_px)   custom_font_get((size_px), CUSTOM_FONT_WEIGHT_MEDIUM)
#define UI_FONT_SEMIBOLD(size_px) custom_font_get((size_px), CUSTOM_FONT_WEIGHT_SEMIBOLD)
#define UI_FONT_BOLD(size_px)     custom_font_get((size_px), CUSTOM_FONT_WEIGHT_BOLD)

#endif
