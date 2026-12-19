#ifndef SIBOS_PIXEL_H
#define SIBOS_PIXEL_H

#pragma once

#include <stdint.h>

/* Native resolution of the transparent source artwork. */
#define SIBOS_PIXEL_SOURCE_WIDTH  64U
#define SIBOS_PIXEL_SOURCE_HEIGHT 64U
#define SIBOS_PIXEL_SCALE         1U

#define SIBOS_PIXEL_WIDTH  (SIBOS_PIXEL_SOURCE_WIDTH * SIBOS_PIXEL_SCALE)
#define SIBOS_PIXEL_HEIGHT (SIBOS_PIXEL_SOURCE_HEIGHT * SIBOS_PIXEL_SCALE)

/* The native renderers use an opaque pixel map pre-composited over this color. */
#define SIBOS_PIXEL_BACKGROUND_RGB888 UINT32_C(0x121F2E)

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Opaque ARGB8888 splash pixels, pre-composited from the transparent PNG.
 *
 * Source alpha and anti-aliased edges are retained in the PNG asset. This map
 * is pre-composited over the fixed splash background for fast native rendering.
 */
extern const uint32_t sibos_pixel_map[SIBOS_PIXEL_WIDTH * SIBOS_PIXEL_HEIGHT];

#ifdef __cplusplus
}
#endif

#endif /* SIBOS_PIXEL_H */
