#ifndef PA_KINETIC_ASSETS_H
#define PA_KINETIC_ASSETS_H

// Kinetic Accent artwork (scripts/gen_kinetic_assets.py): zlib-compressed RGB565 backgrounds and small alpha-mask
// overlays with their tints.
#include <lvgl.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum PaBackground { PA_BG_STANDBY, PA_BG_BREW_IDLE, PA_BG_BREW_ACTIVE, PA_BG_STEAM, PA_BG_WATER, PA_BG_FLUSH };
#define PA_KINETIC_BACKGROUND_COUNT 6

typedef struct {
    const uint8_t *data; // zlib stream
    uint32_t size;       // compressed bytes
    uint32_t pixelBytes; // 480 x 480 x 2
} PaCompressedImage;

extern const PaCompressedImage PA_KINETIC_BACKGROUNDS[PA_KINETIC_BACKGROUND_COUNT];
extern const lv_img_dsc_t pa_kinetic_overlay_brew;
extern const lv_img_dsc_t pa_kinetic_overlay_steam;
extern const lv_img_dsc_t pa_kinetic_overlay_water;
extern const lv_img_dsc_t pa_kinetic_overlay_flush;
extern const uint32_t pa_kinetic_overlay_brew_tint; // 0xRRGGBB
extern const uint32_t pa_kinetic_overlay_steam_tint;
extern const uint32_t pa_kinetic_overlay_water_tint;
extern const uint32_t pa_kinetic_overlay_flush_tint;

#ifdef __cplusplus
}
#endif

#endif // PA_KINETIC_ASSETS_H
