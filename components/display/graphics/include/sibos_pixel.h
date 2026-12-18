#ifndef SIBOS_PIXEL_H
#define SIBOS_PIXEL_H

#pragma once

#include <stdint.h>

/* Original converter dimensions and compile-time nearest-neighbour scale. */
#define SIBOS_PIXEL_SOURCE_WIDTH  33U
#define SIBOS_PIXEL_SOURCE_HEIGHT 33U
#define SIBOS_PIXEL_SCALE         2U

#define SIBOS_PIXEL_WIDTH  (SIBOS_PIXEL_SOURCE_WIDTH * SIBOS_PIXEL_SCALE)
#define SIBOS_PIXEL_HEIGHT (SIBOS_PIXEL_SOURCE_HEIGHT * SIBOS_PIXEL_SCALE)

#define SIBOS_PIXEL_BACKGROUND_RGB888 UINT32_C(0x121F2E)

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Pre-scaled raw ARGB8888 logo pixels for the native splash renderers.
 *
 * The LVGL converter's RGB565 payload is used without its LVGL descriptor.
 * Source-PNG alpha is restored and pre-composited over the splash background.
 * Nearest-neighbour scaling is performed at build/source-generation time.
 */
extern const uint32_t sibos_pixel_map[SIBOS_PIXEL_WIDTH * SIBOS_PIXEL_HEIGHT];

#ifdef __cplusplus
}
#endif

#endif /* SIBOS_PIXEL_H */
