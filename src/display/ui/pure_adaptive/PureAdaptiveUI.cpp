#include "PureAdaptiveUI.h"

#include "kinetic_assets.h"
#include "pa_icons.h"
#include <WiFi.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <display/core/Controller.h>
#include <display/core/ProfileManager.h>
#include <display/core/constants.h>
#include <display/core/process/BrewProcess.h>
#include <display/core/process/Process.h>
#include <display/plugins/BLEScalePlugin.h>
#include <display/plugins/SmartDosePlugin.h>
#include <esp_heap_caps.h>
#include <version.h>
#ifdef GAGGIMATE_SIM
#include <zlib.h>
#else
#include <esp32s3/rom/miniz.h>
#endif

LV_FONT_DECLARE(pa_font_12)
LV_FONT_DECLARE(pa_font_16)
LV_FONT_DECLARE(pa_font_16b)
LV_FONT_DECLARE(pa_font_18)
LV_FONT_DECLARE(pa_font_20)
LV_FONT_DECLARE(pa_font_20b)
LV_FONT_DECLARE(pa_font_26)
LV_FONT_DECLARE(pa_font_30)
LV_FONT_DECLARE(pa_font_34)
LV_FONT_DECLARE(pa_font_57)
LV_FONT_DECLARE(pa_font_64)
LV_FONT_DECLARE(pa_font_96)
LV_FONT_DECLARE(pa_font_123)

LV_IMG_DECLARE(pa_mask_menu_brew)
LV_IMG_DECLARE(pa_mask_menu_steam)
LV_IMG_DECLARE(pa_mask_menu_water)
LV_IMG_DECLARE(pa_mask_menu_flush)
LV_IMG_DECLARE(pa_mask_nav_power)
LV_IMG_DECLARE(pa_mask_nav_info)
LV_IMG_DECLARE(pa_mask_drop)
LV_IMG_DECLARE(pa_mask_flush_bars)
LV_IMG_DECLARE(pa_mask_flush_head)

using Tone = PureAdaptiveUI::Tone;
using Palette = PureAdaptiveUI::Palette;

namespace {

// The panels are RGB565. Truncating each channel (as lv_color_hex does) tints dark greys and muted hues green,
// because green keeps one bit more; round instead and keep green in proportion to red and blue.
lv_color_t c565(uint32_t hex) {
    const float r = (hex >> 16) & 0xFF, g = (hex >> 8) & 0xFF, b = hex & 0xFF;
    const int r5 = static_cast<int>(lroundf(r / 255.0f * 31.0f)), b5 = static_cast<int>(lroundf(b / 255.0f * 31.0f));
    int g6 = static_cast<int>(lroundf(g / 255.0f * 63.0f));
    if (r > 0.0f && b > 0.0f)
        g6 = static_cast<int>(lroundf((r5 * 63.0f / 31.0f * g / r + b5 * 63.0f / 31.0f * g / b) / 2.0f));
    return lv_color_make(static_cast<uint8_t>(LV_MIN(r5, 31) << 3), static_cast<uint8_t>(LV_CLAMP(0, g6, 63) << 2),
                         static_cast<uint8_t>(LV_MIN(b5, 31) << 3));
}

// ── Design tokens (design-tokens.json, version 4.6) ───────────────────────────
const lv_color_t C_BG = c565(0x000000);
const lv_color_t C_SURFACE = c565(0x1C1C1E);
const lv_color_t C_SURFACE_DIM = c565(0x151518);
const lv_color_t C_DIVIDER = c565(0x262629);
const lv_color_t C_ROW_LABEL = c565(0xD1D1D6);
const lv_color_t C_BUTTON_TEXT = c565(0x101014);
const lv_color_t C_FLUSH_GLYPH = c565(0x201D25);
const lv_color_t C_WARNING = c565(0xD8B06A);
const lv_color_t C_NEUTRAL = c565(0x929298);
const lv_color_t C_CLOCK = c565(0xE6E0DA);
const lv_color_t C_DATE = c565(0xA9A39E);
const lv_color_t C_CLOCK_DIM = c565(0xA8A39F);
const lv_color_t C_DATE_DIM = c565(0x85817D);

// Indexed by PureAdaptiveUI::Tone: Brew, Steam, Water, Flush, Neutral, Critical.
const Palette PALETTES[] = {
    {c565(0xB8A79A), c565(0xC5B6AA), c565(0x8E8178), c565(0xEEE8E4), c565(0x201B18)},
    {c565(0x96AEBE), c565(0xB1C4D0), c565(0x788C99), c565(0xDEE8EF), c565(0x161D22)},
    {c565(0x9DAFA8), c565(0xB1C0B8), c565(0x798D83), c565(0xE0E9E4), c565(0x171F1B)},
    {c565(0xAAA5B4), c565(0xBDB7C6), c565(0x898392), c565(0xE5E1EA), c565(0x1E1B23)},
    {c565(0x929298), c565(0xC7C7CC), c565(0x6E6E73), c565(0xF5F5F7), c565(0x1C1C1E)},
    {c565(0xD97C7C), c565(0xE39A9A), c565(0xA86262), c565(0xF2DDDD), c565(0x241717)},
};
// Kinetic Accent 5.0 (assets/kinetic_accent/design-tokens.json): main = token "strong" (labels, halo), strong = token
// "accent", hero = token "hero", surface = a dark tint of the accent for capsules and tiles. Neutral and Critical as 4.6.
const Palette KINETIC_PALETTES[] = {
    {c565(0xE6B28A), c565(0xB47A57), c565(0x8A5C42), c565(0xF5E5D6), c565(0x2A1B12)},
    {c565(0xA9D6EA), c565(0x6FA8C9), c565(0x4F7A93), c565(0xE3F3FA), c565(0x122029)},
    {c565(0xA9DED1), c565(0x76B6A7), c565(0x55867A), c565(0xE0F5EF), c565(0x12231F)},
    {c565(0xD7C2D8), c565(0xAC9AAA), c565(0x7E7080), c565(0xF0E7F1), c565(0x221C23)},
    {c565(0x929298), c565(0xC7C7CC), c565(0x6E6E73), c565(0xF5F5F7), c565(0x1C1C1E)},
    {c565(0xD97C7C), c565(0xE39A9A), c565(0xA86262), c565(0xF2DDDD), c565(0x241717)},
};
const Palette *activePalettes = PALETTES; // one UI instance; chosen once in the constructor
const Palette &palette(Tone tone) { return activePalettes[static_cast<int>(tone)]; }

#define SYM_CHECK "\xEF\x80\x8C"
#define SYM_PLAY "\xEF\x81\x8B"
#define SYM_STOP "\xEF\x81\x8D"
#define DOT "\xE2\x80\xA2"
#define MIDDOT "\xC2\xB7"
#define DEG "\xC2\xB0"
#define CHEVRON_R "\xE2\x80\xBA"
#define CHEVRON_L "\xE2\x80\xB9"
#define MINUS_SIGN "\xE2\x88\x92"
#define ELLIPSIS "\xE2\x80\xA6"

constexpr unsigned long RENDER_RUNNING_MS = 100;
constexpr unsigned long RENDER_IDLE_MS = 250;
constexpr unsigned long RENDER_STANDBY_MS = 1000;
constexpr unsigned long TARE_FEEDBACK_MS = 4000;
constexpr unsigned long FLUSH_COMPLETE_MS = 30000;

// Motion (design-tokens.json motion_ms)
constexpr uint32_t MS_MENU = 260;
constexpr uint32_t MS_QUICK = 260;
constexpr uint32_t MS_PROFILES = 240;
constexpr uint32_t MS_MODE = 300;
constexpr uint32_t MS_WAKE = 350;
constexpr uint32_t MS_BUTTON = 220;
constexpr uint32_t MS_HALO_FADE = 400;
constexpr uint32_t MS_STEAM_BREATHE = 3200;
constexpr uint32_t MS_WATER_WAVE = 2500;
constexpr uint32_t MS_FLUSH_SPRAY = 1100;
constexpr uint32_t MS_COMPLETION = 1400;
constexpr uint32_t MOTION_TICK_MS = 33;

// Dynamic Halo (design-tokens.json halo)
// Ring centred on radius 160: layers widest first, composited over black. Pure Adaptive is the quiet 4.7 ring (a thin
// core in a faint haze); a style with a tip glow adds a soft glow and a brighter cap at the leading end.
constexpr PaHaloStyle HALO_PURE = {4, {14.0f, 8.0f, 4.0f, 2.2f}, {0.025f, 0.07f, 0.15f, 0.9f}, {0.0f, 0.55f, 1.0f}, 0.0f, 0.0f};
// Kinetic Accent: a richer glow and a brighter accent, drawn with real alpha over the artwork, plus the tip glow.
constexpr PaHaloStyle HALO_KINETIC = {4, {16.0f, 9.0f, 5.0f, 3.0f}, {0.06f, 0.12f, 0.24f, 1.0f}, {0.0f, 0.7f, 1.0f}, 7.0f, 0.4f};
constexpr float HALO_RADIUS = 160.0f;
constexpr float HALO_BAND = 9.0f;            // half the drawn band incl. tip glow and margin
constexpr float HALO_FOLLOW_MS = 400.0f;     // time constant of the progress follow
constexpr uint32_t HALO_BREATH_TICK_MS = 66; // breathing needs no more than ~15 frames per second
constexpr uint32_t SPRITE_TICK_MS = 83;      // Kinetic decorative motion: ~12 frames per second (MOTION.md)
constexpr lv_coord_t BG_SIZE = 480;          // the artwork is 480 x 480 RGB565

// Rendering statistics from LVGL's monitor callback (UI task writes, the web task reads a snapshot).
constexpr int FRAME_RING = 128;
std::atomic<uint16_t> frameMs[FRAME_RING];
std::atomic<uint32_t> frameCount{0};
std::atomic<uint32_t> framePxTotal{0};
std::atomic<uint32_t> frameMsMax{0};
std::atomic<uint32_t> refreshesLastSecond{0};
uint32_t secondStart = 0, refreshesThisSecond = 0;

// ── Fonts with tabular digits ─────────────────────────────────────────────────
// Inter's digits differ in width; live values must not jitter, so every digit advances like the widest one.
struct TabularFont {
    lv_font_t font;
    const lv_font_t *base;
    uint16_t digitWidth;
};

bool tabularGlyphDsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter, uint32_t next) {
    const auto *tab = reinterpret_cast<const TabularFont *>(font);
    if (!tab->base->get_glyph_dsc(tab->base, dsc, letter, next))
        return false;
    if (letter >= '0' && letter <= '9' && dsc->adv_w < tab->digitWidth) {
        dsc->ofs_x += (tab->digitWidth - dsc->adv_w) / 2;
        dsc->adv_w = tab->digitWidth;
    }
    return true;
}

const uint8_t *tabularGlyphBitmap(const lv_font_t *font, uint32_t letter) {
    const auto *tab = reinterpret_cast<const TabularFont *>(font);
    return tab->base->get_glyph_bitmap(tab->base, letter);
}

enum FontId { F12, F16, F16B, F18, F20, F20B, F26, F30, F34, F57, F64, F96, F123, FONT_COUNT };
TabularFont tabularFonts[FONT_COUNT];
bool fontsReady = false;

void initFonts() {
    if (fontsReady)
        return;
    const lv_font_t *bases[FONT_COUNT] = {&pa_font_12,  &pa_font_16, &pa_font_16b, &pa_font_18, &pa_font_20,
                                          &pa_font_20b, &pa_font_26, &pa_font_30,  &pa_font_34, &pa_font_57,
                                          &pa_font_64,  &pa_font_96, &pa_font_123};
    for (int i = 0; i < FONT_COUNT; i++) {
        TabularFont &tab = tabularFonts[i];
        tab.font = *bases[i];
        tab.font.get_glyph_dsc = tabularGlyphDsc;
        tab.font.get_glyph_bitmap = tabularGlyphBitmap;
        tab.font.fallback = nullptr;
        tab.base = bases[i];
        tab.digitWidth = 0;
        for (uint32_t digit = '0'; digit <= '9'; digit++) {
            lv_font_glyph_dsc_t dsc;
            if (bases[i]->get_glyph_dsc(bases[i], &dsc, digit, 0))
                tab.digitWidth = LV_MAX(tab.digitWidth, dsc.adv_w);
        }
    }
    fontsReady = true;
}

const lv_font_t *font(FontId id) { return &tabularFonts[id].font; }

// ── Small helpers ─────────────────────────────────────────────────────────────
void setText(lv_obj_t *label, const char *text) {
    const char *current = lv_label_get_text(label);
    if (current == nullptr || strcmp(current, text) != 0)
        lv_label_set_text(label, text);
}

void setTextColor(lv_obj_t *obj, lv_color_t color) {
    if (lv_obj_get_style_text_color(obj, LV_PART_MAIN).full != color.full)
        lv_obj_set_style_text_color(obj, color, LV_PART_MAIN);
}

void setBgColor(lv_obj_t *obj, lv_color_t color) {
    if (lv_obj_get_style_bg_color(obj, LV_PART_MAIN).full != color.full)
        lv_obj_set_style_bg_color(obj, color, LV_PART_MAIN);
}

void setVisible(lv_obj_t *obj, bool visible) {
    if (obj == nullptr)
        return;
    if (visible && lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN))
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else if (!visible && !lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN))
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

// Gestures start on whatever child is touched; let them reach the screen, and never scroll instead.
void prepareTree(lv_obj_t *obj) {
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    if (!lv_obj_has_flag(obj, LV_OBJ_FLAG_USER_1))
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE); // decoration must not swallow taps meant for what is below
    if (lv_obj_get_parent(obj) != nullptr)
        lv_obj_add_flag(obj, LV_OBJ_FLAG_GESTURE_BUBBLE);
    const uint32_t count = lv_obj_get_child_cnt(obj);
    for (uint32_t i = 0; i < count; i++)
        prepareTree(lv_obj_get_child(obj, i));
}

String firstLine(const String &text) {
    const int newline = text.indexOf('\n');
    return newline < 0 ? text : text.substring(0, newline);
}

float clamp01(float value) { return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value); }

// cubic-bezier(.22, 1, .36, 1): fast start, long soft settle, no overshoot.
float easeOut(float t) {
    if (t <= 0.0f)
        return 0.0f;
    if (t >= 1.0f)
        return 1.0f;
    const float x1 = 0.22f, y1 = 1.0f, x2 = 0.36f, y2 = 1.0f;
    float u = t;
    for (int i = 0; i < 6; i++) { // Newton on x(u) = t
        const float iu = 1.0f - u;
        const float x = 3 * iu * iu * u * x1 + 3 * iu * u * u * x2 + u * u * u - t;
        const float dx = 3 * iu * iu * x1 + 6 * iu * u * (x2 - x1) + 3 * u * u * (1.0f - x2);
        if (fabsf(dx) < 1e-5f)
            break;
        u = LV_CLAMP(0.0f, u - x / dx, 1.0f);
    }
    const float iu = 1.0f - u;
    return 3 * iu * iu * u * y1 + 3 * iu * u * u * y2 + u * u * u;
}

// ── Actions bound to widgets (stored in the widget's user data) ───────────────
enum Action : intptr_t {
    A_NONE,
    A_PRIMARY,
    A_TARGET,
    A_PROFILE,
    A_LINK,
    A_MINUS,
    A_PLUS,
    A_HOME,
    A_WAKE,
    A_WATER_ACTION,
    A_WATER_TARGET,
    A_FLUSH_BUTTON,
    A_MENU_BREW,
    A_MENU_STEAM,
    A_MENU_WATER,
    A_MENU_FLUSH,
    A_MENU_STANDBY,
    A_MENU_INFO,
    A_PROFILE_PREV,
    A_PROFILE_NEXT,
    A_PROFILE_SELECT,
    A_QS_TEMPERATURE,
    A_QS_TARGET,
    A_QS_FLUSH,
    A_QS_TARE,
};

// Icons drawn from the supplied SVG geometry (pa_icons.h); user data points at the icon and its tint.
struct IconInfo {
    const PaIcon *icon;
    lv_color_t color;
};
IconInfo iconInfos[8];
int iconInfoCount = 0;

const void *iconInfo(const PaIcon *icon, lv_color_t color) {
    IconInfo &info = iconInfos[iconInfoCount++];
    info.icon = icon;
    info.color = color;
    return &info;
}

PureAdaptiveUI *instance = nullptr; // LVGL animation callbacks carry only the animated object

// Show/hide decision for the shared standard page, rebuilt every render.
struct Wanted {
    bool target, targetHit, divider, profile, columns, rightColumn, stepper, stepperButtons, adjust, action, link, home;
};
Wanted wanted;

} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// Lifecycle
// ═════════════════════════════════════════════════════════════════════════════

PureAdaptiveUI::PureAdaptiveUI(Controller *controller, Driver *driver, PluginManager *pluginManager, bool kinetic)
    : controller(controller), panelDriver(driver), pluginManager(pluginManager), kinetic(kinetic) {
    instance = this;
    activePalettes = kinetic ? KINETIC_PALETTES : PALETTES;
    kineticAnimated = kinetic && controller->getSettings().isKineticAnimated();
    if (lv_disp_t *disp = lv_disp_get_default())
        disp->driver->monitor_cb = monitorCb;
    initFonts();
    const lv_coord_t width = lv_disp_get_hor_res(nullptr);
    const lv_coord_t height = lv_disp_get_ver_res(nullptr);
    centerX = width / 2;
    centerY = height / 2;
    scale = static_cast<float>(LV_MIN(width, height)) / 360.0f;
    nativeMasks = width == 480 && height == 480;
    welcomeActive = !controller->getSettings().isSetupDone();
    reducedMotion = controller->getSettings().isPureAdaptiveReducedMotion();
    haloLevel = controller->getSettings().getPureAdaptiveHalo();
    buildUi();
    lv_scr_load(screen);
    lv_task_handler();
    setBrightness(controller->getSettings().getMainBrightness());
}

void PureAdaptiveUI::init() {
    profileManager = controller->getProfileManager();
    auto dirty = [this](Event const &) { rerender = true; };
    pluginManager->on("controller:mode:change", dirty);
    pluginManager->on("controller:process:start", dirty);
    pluginManager->on("controller:process:end", dirty);
    pluginManager->on("controller:brew:start", [this](Event const &) {
        brewConfirmVisible = false;
        rerender = true;
    });
    pluginManager->on("controller:brew:clear", dirty);
    pluginManager->on("controller:brew:confirm", [this](Event const &) {
        brewConfirmVisible = true;
        rerender = true;
    });
    pluginManager->on("controller:brew:confirm:cancel", [this](Event const &) {
        brewConfirmVisible = false;
        rerender = true;
    });
    pluginManager->on("controller:bluetooth:connect", dirty);
    pluginManager->on("controller:bluetooth:disconnect", dirty);
    pluginManager->on("controller:error", dirty);
    pluginManager->on("controller:protocol:mismatch", dirty);
    pluginManager->on("controller:autotune:start", dirty);
    pluginManager->on("controller:autotune:result", dirty);
    pluginManager->on("controller:wifi:connect", [this](Event const &event) {
        apActive = event.getInt("AP") != 0;
        rerender = true;
    });
    pluginManager->on("ota:update:start", [this](Event const &) {
        otaActive = true;
        otaProgress = -1;
        rerender = true;
    });
    pluginManager->on("ota:update:progress", [this](Event const &event) {
        otaProgress = event.getInt("progress");
        rerender = true;
    });
    pluginManager->on("ota:update:end", [this](Event const &) {
        otaActive = false;
        rerender = true;
    });
    pluginManager->on("settings:changed", dirty);
    pluginManager->on("controller:targetVolume:change", dirty);
    pluginManager->on("controller:targetDuration:change", dirty);
    pluginManager->on("boiler:targetTemperature:change", dirty);
    pluginManager->on("boiler:targetSteamTemperature:change", dirty);
    pluginManager->on("boiler:steamHeater:activate", dirty);
    pluginManager->on("boiler:steamHeater:deactivate", dirty);
    pluginManager->on("controller:volumetric-measurement:active:change",
                      [this](Event const &event) { lastWeight = event.getFloat("value"); });
    pluginManager->on("profiles:profile:select", [this](Event const &) {
        reloadProfiles();
        rerender = true;
    });
    pluginManager->on("profiles:profile:favorite", [this](Event const &) { reloadProfiles(); });
    pluginManager->on("profiles:profile:unfavorite", [this](Event const &) { reloadProfiles(); });
    pluginManager->on("profiles:profile:save", [this](Event const &) { reloadProfiles(); });

    initialized = true;
    xTaskCreatePinnedToCore(loopTask, "PureUI::loop", configMINIMAL_STACK_SIZE * 6, this, 1, &taskHandle, 1);
    xTaskCreatePinnedToCore(profileLoopTask, "PureUI::prof", configMINIMAL_STACK_SIZE * 6, this, 1, &profileTaskHandle, 0);
}

void PureAdaptiveUI::loopTask(void *arg) {
    auto *ui = static_cast<PureAdaptiveUI *>(arg);
    while (true) {
        ui->loop();
        vTaskDelay(10 / portTICK_PERIOD_MS);
    }
}

void PureAdaptiveUI::profileLoopTask(void *arg) {
    auto *ui = static_cast<PureAdaptiveUI *>(arg);
    while (true) {
        ui->loopProfiles();
        vTaskDelay(25 / portTICK_PERIOD_MS);
    }
}

bool PureAdaptiveUI::isTaskHealthy() const {
    if (taskHandle == nullptr || profileTaskHandle == nullptr)
        return true; // not started yet (or the simulator, which drives the loops itself)
    return is_task_healthy(eTaskGetState(taskHandle)) && is_task_healthy(eTaskGetState(profileTaskHandle));
}

void PureAdaptiveUI::setBrightness(int brightness) {
    if (panelDriver != nullptr)
        panelDriver->setBrightness(brightness);
}

void PureAdaptiveUI::setBrewConfirmVisible(bool visible) {
    brewConfirmVisible = visible;
    rerender = true;
}

// True while the touch panel is pressed.
static bool pointerPressed() {
    for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev != nullptr; indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER && indev->proc.state == LV_INDEV_STATE_PRESSED)
            return true;
    }
    return false;
}

void PureAdaptiveUI::loop() {
    if (!initialized) {
        lv_task_handler();
        return;
    }
    // Hold-to-flush from the touch screen ends when the finger lifts, exactly like the Stock UI (GM-201).
    if (touchFlushHeld) {
        if (!controller->isActive()) {
            touchFlushHeld = false;
        } else if (!pointerPressed()) {
            touchFlushHeld = false;
            controller->onFlushRelease();
        }
    }
    trackProcesses();

    const unsigned long now = ::millis();
    const unsigned long interval = controller->isActive()  ? RENDER_RUNNING_MS
                                   : view == View::Standby ? RENDER_STANDBY_MS
                                                           : RENDER_IDLE_MS;
    if (rerender || now - lastRender >= interval) {
        rerender = false;
        lastRender = now;
        reducedMotion = controller->getSettings().isPureAdaptiveReducedMotion();
        haloLevel = controller->getSettings().getPureAdaptiveHalo();
        kineticAnimated = kinetic && controller->getSettings().isKineticAnimated();
        render();
    }
    lv_task_handler();
}

void PureAdaptiveUI::loopProfiles() {
    if (profileManager == nullptr || !profilesDirty)
        return;
    profilesDirty = false;
    // Same set as the Stock carousel: the selected profile first, then the favourites.
    std::vector<String> ids;
    ids.emplace_back(controller->getSettings().getSelectedProfile());
    for (const auto &id : profileManager->getFavoritedProfiles()) {
        if (std::find(ids.begin(), ids.end(), id) == ids.end())
            ids.emplace_back(id);
    }
    std::vector<ProfileCard> cards;
    cards.reserve(ids.size());
    for (const auto &id : ids) {
        Profile profile{};
        if (!profileManager->loadProfile(id, profile))
            continue;
        ProfileCard card;
        card.id = id;
        card.label = profile.label;
        card.temperature = profile.temperature;
        card.volume = profile.getTotalVolume();
        card.duration = profile.getTotalDuration();
        card.volumetric = profile.isVolumetric();
        cards.emplace_back(std::move(card));
    }
    std::lock_guard<std::mutex> guard(profilesMutex);
    profiles = std::move(cards);
    profilesGeneration++;
    rerender = true;
}

// Follows the running brew or flush so the UI can report how it ended: the controller clears a flush at once
// and does not stamp the end of a shot that was stopped by hand.
void PureAdaptiveUI::trackProcesses() {
    std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
    Process *process = controller->getProcess();
    const unsigned long now = ::millis();
    if (process != nullptr && process->getType() == MODE_BREW && process->isActive()) {
        auto *bp = static_cast<BrewProcess *>(process);
        const float elapsed = bp->processStarted > 0 && now >= bp->processStarted ? (now - bp->processStarted) / 1000.0f : 0.0f;
        if (bp->isUtility()) {
            if (bp->processStarted != trackedFlush) {
                trackedFlush = bp->processStarted;
                flushStoppedByUi = false;
                flushDuration = controller->getSettings().getFlushDuration();
                flushStarted = bp->processStarted;
                flushTotalMs = bp->getTotalDuration();
                flushCompleteUntil = 0;
            }
            flushElapsed = elapsed;
        } else {
            if (bp->processStarted != trackedShot) {
                trackedShot = bp->processStarted;
                shotEnded = shotAborted = shotWeighed = false;
                peakPressure = 0.0f;
                shotWeight = -1.0f;
                shotRate = 0.0f;
                rateRefMs = 0;
            }
            shotElapsed = elapsed;
            if (bp->target == ProcessTarget::VOLUMETRIC || controller->isVolumetricAvailable()) {
                shotWeighed = true;
                shotWeight = static_cast<float>(bp->currentVolume);
                // Weight rate over about a second (scale readings come in bursts).
                if (rateRefMs == 0) {
                    rateRefMs = now;
                    rateRefWeight = shotWeight;
                } else if (now - rateRefMs >= 1000) {
                    shotRate = LV_MAX(0.0f, (shotWeight - rateRefWeight) * 1000.0f / (now - rateRefMs));
                    rateRefMs = now;
                    rateRefWeight = shotWeight;
                }
            }
            if (controller->getSystemInfo().capabilities.pressure)
                peakPressure = LV_MAX(peakPressure, controller->getCurrentPressure());
        }
        return;
    }
    if (trackedFlush != 0) {
        // Success only when a timed flush ran its configured duration and nobody stopped it from the screen.
        const bool success = !flushStoppedByUi && flushDuration > 0 && flushElapsed >= flushDuration - 0.3f;
        trackedFlush = 0;
        if (success) {
            flushCompleteUntil = now + FLUSH_COMPLETE_MS;
            pulseHalo();
        }
        rerender = true;
    }
    if (trackedShot != 0 && !shotEnded) {
        shotEnded = true;
        Process *last = controller->getLastProcess();
        if (last != nullptr && last->getType() == MODE_BREW && static_cast<BrewProcess *>(last)->processStarted == trackedShot) {
            auto *bp = static_cast<BrewProcess *>(last);
            // A shot stopped by hand is still in its running phase; one that finished on its own is not.
            shotAborted = bp->isActive();
            if (!shotAborted && bp->finished > bp->processStarted)
                shotElapsed = (bp->finished - bp->processStarted) / 1000.0f;
            if (shotWeighed)
                shotWeight = static_cast<float>(bp->currentVolume);
            if (!shotAborted)
                pulseHalo();
        } else {
            shotAborted = true;
        }
        rerender = true;
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// Geometry
// ═════════════════════════════════════════════════════════════════════════════

lv_coord_t PureAdaptiveUI::X(float x) const { return centerX + static_cast<lv_coord_t>(lroundf((x - 180.0f) * scale)); }
lv_coord_t PureAdaptiveUI::Y(float y) const { return centerY + static_cast<lv_coord_t>(lroundf((y - 180.0f) * scale)); }
lv_coord_t PureAdaptiveUI::L(float v) const { return static_cast<lv_coord_t>(lroundf(v * scale)); }

// Places a label so its text baseline sits on the reference baseline.
void PureAdaptiveUI::placeText(lv_obj_t *label, float x, float baseline, float width, lv_text_align_t align) {
    const lv_font_t *f = lv_obj_get_style_text_font(label, LV_PART_MAIN);
    const lv_coord_t ascent = f->line_height - f->base_line;
    const lv_coord_t w = L(width);
    lv_obj_set_width(label, w);
    lv_obj_set_style_text_align(label, align, LV_PART_MAIN);
    const lv_coord_t left = align == LV_TEXT_ALIGN_CENTER ? X(x) - w / 2 : align == LV_TEXT_ALIGN_RIGHT ? X(x) - w : X(x);
    lv_obj_set_pos(label, left, Y(baseline) - ascent);
}

// Live numbers: sized to their text and centred on the reference x, so a changing value redraws only its digits
// rather than a fixed-width box (the shot timer changes ten times a second).
void PureAdaptiveUI::placeLive(lv_obj_t *label, float x, float baseline) {
    const lv_font_t *f = lv_obj_get_style_text_font(label, LV_PART_MAIN);
    lv_obj_set_width(label, LV_SIZE_CONTENT);
    lv_obj_align(label, LV_ALIGN_TOP_MID, X(x) - centerX, Y(baseline) - (f->line_height - f->base_line));
}

// ═════════════════════════════════════════════════════════════════════════════
// Building
// ═════════════════════════════════════════════════════════════════════════════

lv_obj_t *PureAdaptiveUI::makePage(bool opaque) {
    lv_obj_t *page = lv_obj_create(screen);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
    if (opaque) { // overlays slide over the page below and must hide it
        lv_obj_set_style_bg_color(page, C_BG, LV_PART_MAIN);
        // Kinetic: a dark scrim over the current artwork instead of plain black (the page below is hidden once the
        // slide settles, so only the artwork shows through).
        lv_obj_set_style_bg_opa(page, kinetic ? LV_OPA_80 : LV_OPA_COVER, LV_PART_MAIN);
    }
    lv_obj_add_flag(page, LV_OBJ_FLAG_HIDDEN);
    return page;
}

lv_obj_t *PureAdaptiveUI::makeLabel(lv_obj_t *parent, const lv_font_t *f) {
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, f, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, palette(Tone::Brew).main, LV_PART_MAIN);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_label_set_text(label, "");
    return label;
}

lv_obj_t *PureAdaptiveUI::makeHit(lv_obj_t *parent, float x, float y, float w, float h) {
    lv_obj_t *hit = lv_obj_create(parent);
    lv_obj_remove_style_all(hit);
    lv_obj_set_pos(hit, X(x), Y(y));
    lv_obj_set_size(hit, L(w), L(h));
    lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_USER_1);
    lv_obj_add_event_cb(hit, eventCb, LV_EVENT_ALL, this);
    return hit;
}

lv_obj_t *PureAdaptiveUI::makePill(lv_obj_t *parent, float x, float y, float w, float h, float r) {
    lv_obj_t *pill = makeHit(parent, x, y, w, h);
    lv_obj_set_style_radius(pill, L(r), LV_PART_MAIN);
    lv_obj_set_style_bg_color(pill, C_SURFACE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(pill, LV_OPA_70, LV_PART_MAIN | LV_STATE_PRESSED);
    return pill;
}

lv_obj_t *PureAdaptiveUI::makeHome(lv_obj_t *parent, lv_obj_t **bar) {
    // Starts below the area of a secondary link (y 294-320).
    lv_obj_t *hit = makeHit(parent, 120, 318, 120, 28);
    lv_obj_set_user_data(hit, reinterpret_cast<void *>(A_HOME));
    lv_obj_t *b = lv_obj_create(hit);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, X(157) - X(120), Y(326) - Y(318));
    lv_obj_set_size(b, L(46), LV_MAX(L(4), 4));
    lv_obj_set_style_radius(b, L(2), LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, palette(Tone::Brew).main, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
    if (bar != nullptr)
        *bar = b;
    return hit;
}

// cx/cy in the parent's pixels; size is the icon's side in reference units (the SVG grid is 32).
lv_obj_t *PureAdaptiveUI::makeIcon(lv_obj_t *parent, const void *info, float cx, float cy, float size) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    const lv_coord_t side = L(size);
    lv_obj_set_size(obj, side, side);
    lv_obj_set_pos(obj, static_cast<lv_coord_t>(cx) - side / 2, static_cast<lv_coord_t>(cy) - side / 2);
    lv_obj_set_user_data(obj, const_cast<void *>(info));
    lv_obj_add_event_cb(obj, iconDrawCb, LV_EVENT_DRAW_MAIN, this);
    return obj;
}

// An 8-bit alpha mask (pa_masks.c, rendered at 4x and box-filtered) tinted through img_recolor; cx/cy in parent pixels.
lv_obj_t *PureAdaptiveUI::makeMaskIcon(lv_obj_t *parent, const lv_img_dsc_t *mask, lv_color_t color, lv_coord_t cx,
                                       lv_coord_t cy) {
    lv_obj_t *img = lv_img_create(parent);
    lv_img_set_src(img, mask);
    lv_obj_set_pos(img, cx - mask->header.w / 2, cy - mask->header.h / 2);
    lv_obj_set_style_img_recolor(img, color, LV_PART_MAIN);
    lv_obj_set_style_img_recolor_opa(img, LV_OPA_COVER, LV_PART_MAIN);
    return img;
}

static void drawMask(lv_draw_ctx_t *ctx, const lv_img_dsc_t *mask, lv_coord_t x, lv_coord_t y, lv_color_t color, lv_opa_t opa) {
    lv_draw_img_dsc_t dsc;
    lv_draw_img_dsc_init(&dsc);
    dsc.recolor = color;
    dsc.recolor_opa = LV_OPA_COVER;
    dsc.opa = opa;
    const lv_area_t area = {x, y, static_cast<lv_coord_t>(x + mask->header.w - 1),
                            static_cast<lv_coord_t>(y + mask->header.h - 1)};
    lv_draw_img(ctx, &dsc, &area, mask);
}

void PureAdaptiveUI::buildUi() {
    screen = lv_obj_create(nullptr);
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_color(screen, C_BG, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    // Clickable so a swipe that starts on empty space still has an object to report the gesture to.
    lv_obj_add_flag(screen, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_USER_1);
    lv_obj_add_event_cb(screen, gestureCb, LV_EVENT_GESTURE, this);

    // Kinetic Accent: artwork, then the decorative sprite, both behind the halo and every page and never clickable.
    if (kinetic) {
        bgImg = lv_img_create(screen);
        lv_obj_clear_flag(bgImg, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_pos(bgImg, centerX - BG_SIZE / 2, centerY - BG_SIZE / 2);
        lv_obj_add_flag(bgImg, LV_OBJ_FLAG_HIDDEN);
        spriteImg = lv_img_create(screen);
        lv_obj_clear_flag(spriteImg, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(spriteImg, LV_OBJ_FLAG_HIDDEN);
        // The artwork is made for 480 x 480; other panels keep the Kinetic colours on black.
        bgUnavailable = !nativeMasks;
        if (bgUnavailable)
            ESP_LOGW("PureAdaptiveUI", "Kinetic Accent backgrounds need a 480x480 panel; using the static colours only");
    }

    // The halo sits behind every page and never takes input.
    haloObj = lv_obj_create(screen);
    lv_obj_remove_style_all(haloObj);
    lv_obj_set_size(haloObj, LV_PCT(100), LV_PCT(100));
    lv_obj_add_event_cb(haloObj, haloDrawCb, LV_EVENT_DRAW_MAIN, this);
    haloColor = palette(Tone::Brew).main;
    haloStyle = kinetic ? &HALO_KINETIC : &HALO_PURE;

    buildStdPage();
    buildWaterPage();
    buildFlushPage();
    buildStandby();
    buildMenu();
    buildProfiles();
    buildQuickSettings();
    prepareTree(screen);
    orderBackLayers();

    motionTimer = lv_timer_create(motionTimerCb, MOTION_TICK_MS, this);
}

void PureAdaptiveUI::buildStdPage() {
    StdPage &p = pg;
    p.root = makePage(false);

    p.heading = makeLabel(p.root, font(F16B));
    lv_obj_set_style_text_letter_space(p.heading, L(2), LV_PART_MAIN);
    placeText(p.heading, 180, 51, 260, LV_TEXT_ALIGN_CENTER);
    p.status = makeLabel(p.root, font(F18));
    placeText(p.status, 180, 80, 260, LV_TEXT_ALIGN_CENTER);
    p.hero = makeLabel(p.root, font(F96));
    lv_label_set_long_mode(p.hero, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_letter_space(p.hero, -L(4), LV_PART_MAIN);
    placeLive(p.hero, 180, 153);

    p.target = makeLabel(p.root, font(F20));
    placeText(p.target, 180, 177, 270, LV_TEXT_ALIGN_CENTER);
    p.targetHit = makeHit(p.root, 90, 158, 180, 30);
    lv_obj_set_user_data(p.targetHit, reinterpret_cast<void *>(A_TARGET));

    p.divider = lv_obj_create(p.root);
    lv_obj_remove_style_all(p.divider);
    lv_obj_set_pos(p.divider, X(87), Y(192));
    lv_obj_set_size(p.divider, L(186), 1);
    lv_obj_set_style_bg_color(p.divider, C_DIVIDER, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p.divider, kinetic ? LV_OPA_30 : LV_OPA_COVER, LV_PART_MAIN); // Kinetic: tinted in setTone

    // Profile row: 14 px name with a quiet chevron, the whole row tappable (66..294 x 196..244)
    p.profile = makeLabel(p.root, font(F20));
    placeText(p.profile, 173, 225, 230, LV_TEXT_ALIGN_CENTER);
    p.profileHit = makeHit(p.root, 66, 196, 228, 48);
    lv_obj_set_user_data(p.profileHit, reinterpret_cast<void *>(A_PROFILE));

    // Metric columns (shot and completion)
    p.leftValue = makeLabel(p.root, font(F30));
    p.leftLabel = makeLabel(p.root, font(F16));
    p.rightValue = makeLabel(p.root, font(F30));
    p.rightLabel = makeLabel(p.root, font(F16));
    placeText(p.rightValue, 245, 222, 130, LV_TEXT_ALIGN_CENTER);
    placeText(p.rightLabel, 245, 239, 130, LV_TEXT_ALIGN_CENTER);

    // Steam target stepper pill (91,197 178x38 r19)
    p.stepper = lv_obj_create(p.root);
    lv_obj_remove_style_all(p.stepper);
    lv_obj_set_pos(p.stepper, X(91), Y(197));
    lv_obj_set_size(p.stepper, L(178), L(38));
    lv_obj_set_style_radius(p.stepper, L(19), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p.stepper, kinetic ? LV_OPA_80 : LV_OPA_COVER, LV_PART_MAIN);
    if (kinetic) {
        lv_obj_set_style_border_width(p.stepper, LV_MAX(L(1.0f), 1), LV_PART_MAIN);
        lv_obj_set_style_border_opa(p.stepper, LV_OPA_40, LV_PART_MAIN);
    }
    p.stepperValue = makeLabel(p.root, font(F20));
    placeText(p.stepperValue, 180, 214, 100, LV_TEXT_ALIGN_CENTER);
    p.stepperCaption = makeLabel(p.root, font(F12));
    placeText(p.stepperCaption, 180, 227, 100, LV_TEXT_ALIGN_CENTER);
    p.stepperMinus = makeHit(p.root, 91, 197, 48, 38);
    lv_obj_set_user_data(p.stepperMinus, reinterpret_cast<void *>(A_MINUS));
    lv_obj_t *sm = makeLabel(p.stepperMinus, font(F34));
    lv_label_set_text(sm, MINUS_SIGN);
    lv_obj_align(sm, LV_ALIGN_CENTER, L(-2), 0);
    p.stepperPlus = makeHit(p.root, 221, 197, 48, 38);
    lv_obj_set_user_data(p.stepperPlus, reinterpret_cast<void *>(A_PLUS));
    lv_obj_t *sp = makeLabel(p.stepperPlus, font(F34));
    lv_label_set_text(sp, "+");
    lv_obj_align(sp, LV_ALIGN_CENTER, L(2), 0);

    // Editor −/+ circles (93,201 and 229,201; 38 px)
    p.minus = makePill(p.root, 93, 201, 38, 38, 19);
    lv_obj_set_user_data(p.minus, reinterpret_cast<void *>(A_MINUS));
    lv_obj_t *minusLabel = makeLabel(p.minus, font(F34));
    lv_label_set_text(minusLabel, MINUS_SIGN);
    lv_obj_center(minusLabel);
    p.plus = makePill(p.root, 229, 201, 38, 38, 19);
    lv_obj_set_user_data(p.plus, reinterpret_cast<void *>(A_PLUS));
    lv_obj_t *plusLabel = makeLabel(p.plus, font(F34));
    lv_label_set_text(plusLabel, "+");
    lv_obj_center(plusLabel);
    p.adjustLabel = makeLabel(p.root, font(F16));
    placeText(p.adjustLabel, 180, 225, 90, LV_TEXT_ALIGN_CENTER);

    // Primary capsule: filled Start or Dark Outline Stop, same geometry
    p.action = makePill(p.root, 101, 250, 158, 42, 21);
    lv_obj_set_user_data(p.action, reinterpret_cast<void *>(A_PRIMARY));
    lv_obj_set_ext_click_area(p.action, L(6));
    lv_obj_set_style_border_width(p.action, LV_MAX(L(1.2f), 1), LV_PART_MAIN);
    p.actionLabel = makeLabel(p.action, font(F20B));
    lv_label_set_long_mode(p.actionLabel, LV_LABEL_LONG_CLIP);
    lv_obj_center(p.actionLabel);

    p.link = makeLabel(p.root, font(F16));
    placeText(p.link, 180, 312, 136, LV_TEXT_ALIGN_CENTER);
    p.linkHit = makeHit(p.root, 112, 296, 136, 24);
    lv_obj_set_user_data(p.linkHit, reinterpret_cast<void *>(A_LINK));

    p.home = makeHome(p.root, &p.homeBar);
    setTone(Tone::Brew);
}

void PureAdaptiveUI::buildWaterPage() {
    const Palette &w = palette(Tone::Water);
    waterPage = makePage(false);
    lv_obj_t *heading = makeLabel(waterPage, font(F16));
    lv_obj_set_style_text_letter_space(heading, L(2), LV_PART_MAIN);
    lv_obj_set_style_text_color(heading, w.main, LV_PART_MAIN);
    lv_label_set_text(heading, "HOT WATER");
    placeText(heading, 180, 51, 220, LV_TEXT_ALIGN_CENTER);

    // Drop outline, highlight and (while running) a symbolic wave: x 151..209, y 72..156
    waterDrop = lv_obj_create(waterPage);
    lv_obj_remove_style_all(waterDrop);
    lv_obj_set_pos(waterDrop, X(146), Y(68));
    lv_obj_set_size(waterDrop, L(68), L(92));
    lv_obj_add_event_cb(waterDrop, dropDrawCb, LV_EVENT_DRAW_MAIN, this);

    waterHero = makeLabel(waterPage, font(F64));
    lv_label_set_long_mode(waterHero, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_letter_space(waterHero, -L(2), LV_PART_MAIN);
    lv_obj_set_style_text_color(waterHero, w.hero, LV_PART_MAIN);
    placeLive(waterHero, 180, 208);
    waterSub = makeLabel(waterPage, font(F18));
    lv_obj_set_style_text_color(waterSub, w.main, LV_PART_MAIN);
    placeText(waterSub, 180, 231, 260, LV_TEXT_ALIGN_CENTER);
    waterSubHit = makeHit(waterPage, 100, 214, 160, 26);
    lv_obj_set_user_data(waterSubHit, reinterpret_cast<void *>(A_WATER_TARGET));

    waterAction = makePill(waterPage, 101, 254, 158, 42, 21);
    lv_obj_set_user_data(waterAction, reinterpret_cast<void *>(A_WATER_ACTION));
    lv_obj_set_ext_click_area(waterAction, L(6));
    lv_obj_set_style_border_width(waterAction, LV_MAX(L(1.2f), 1), LV_PART_MAIN);
    waterActionLabel = makeLabel(waterAction, font(F20B));
    lv_label_set_long_mode(waterActionLabel, LV_LABEL_LONG_CLIP);
    lv_obj_center(waterActionLabel);
    lv_obj_t *bar = nullptr;
    waterHome = makeHome(waterPage, &bar);
    lv_obj_set_style_bg_color(bar, w.main, LV_PART_MAIN);
    applyButtonMix(waterAction, 0);
}

void PureAdaptiveUI::buildFlushPage() {
    const Palette &f = palette(Tone::Flush);
    flushPage = makePage(false);
    lv_obj_t *heading = makeLabel(flushPage, font(F16));
    lv_obj_set_style_text_letter_space(heading, L(2), LV_PART_MAIN);
    lv_obj_set_style_text_color(heading, f.main, LV_PART_MAIN);
    lv_label_set_text(heading, "FLUSH");
    placeText(heading, 180, 51, 200, LV_TEXT_ALIGN_CENTER);

    // Group head and spray strokes: x 140..220, y 85..142
    flushSpray = lv_obj_create(flushPage);
    lv_obj_remove_style_all(flushSpray);
    lv_obj_set_pos(flushSpray, X(136), Y(80));
    lv_obj_set_size(flushSpray, L(88), L(66));
    lv_obj_add_event_cb(flushSpray, sprayDrawCb, LV_EVENT_DRAW_MAIN, this);

    flushHero = makeLabel(flushPage, font(F57));
    lv_label_set_long_mode(flushHero, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_letter_space(flushHero, -L(1.5f), LV_PART_MAIN);
    lv_obj_set_style_text_color(flushHero, f.hero, LV_PART_MAIN);
    placeLive(flushHero, 180, 173);
    flushSub = makeLabel(flushPage, font(F18));
    lv_obj_set_style_text_color(flushSub, f.main, LV_PART_MAIN);
    placeText(flushSub, 180, 197, 260, LV_TEXT_ALIGN_CENTER);

    // Round Start/Stop (centre 180,257, r 43), drawn so fill, ring and glyph can blend in 220 ms
    flushButton = makeHit(flushPage, 137, 214, 86, 86);
    lv_obj_set_user_data(flushButton, reinterpret_cast<void *>(A_FLUSH_BUTTON));
    lv_obj_add_event_cb(flushButton, flushButtonDrawCb, LV_EVENT_DRAW_MAIN, this);
    lv_obj_set_ext_click_area(flushButton, L(6));
    flushCaption = makeLabel(flushPage, font(F16));
    lv_obj_set_style_text_color(flushCaption, f.main, LV_PART_MAIN);
    placeText(flushCaption, 180, 313, 160, LV_TEXT_ALIGN_CENTER);
    lv_obj_t *bar = nullptr;
    flushHome = makeHome(flushPage, &bar);
    lv_obj_set_style_bg_color(bar, f.main, LV_PART_MAIN);
    // The caption ends at y 317; the indicator's touch area starts just below it.
    lv_obj_set_y(flushHome, Y(320));
    lv_obj_set_y(bar, Y(326) - Y(320));
}

void PureAdaptiveUI::buildStandby() {
    standbyPage = makePage(!kinetic); // Kinetic: the standby artwork shows through
    lv_obj_add_flag(standbyPage, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_USER_1);
    lv_obj_set_user_data(standbyPage, reinterpret_cast<void *>(A_WAKE));
    lv_obj_add_event_cb(standbyPage, eventCb, LV_EVENT_ALL, this);
    standbyDate = makeLabel(standbyPage, font(F20));
    lv_obj_set_style_text_letter_space(standbyDate, L(0.25f), LV_PART_MAIN);
    lv_obj_set_style_text_color(standbyDate, C_DATE, LV_PART_MAIN);
    placeText(standbyDate, 180, 126, 280, LV_TEXT_ALIGN_CENTER);
    standbyClock = makeLabel(standbyPage, font(F123));
    lv_label_set_long_mode(standbyClock, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_letter_space(standbyClock, -L(5), LV_PART_MAIN);
    lv_obj_set_style_text_color(standbyClock, C_CLOCK, LV_PART_MAIN);
    placeText(standbyClock, 180, 211, 320, LV_TEXT_ALIGN_CENTER);
}

void PureAdaptiveUI::buildMenu() {
    menuPage = makePage(true);
    lv_obj_t *heading = makeLabel(menuPage, font(F16B));
    lv_obj_set_style_text_letter_space(heading, L(2), LV_PART_MAIN);
    lv_obj_set_style_text_color(heading, C_NEUTRAL, LV_PART_MAIN);
    lv_label_set_text(heading, "MODES");
    placeText(heading, 180, 55, 200, LV_TEXT_ALIGN_CENTER);

    struct Card {
        float x, y;
        const char *label;
        const PaIcon *icon;
        const lv_img_dsc_t *mask;
        Tone tone;
        Action action;
    };
    const Card cards[4] = {{75, 77, "Brew", &PA_ICON_BREW, &pa_mask_menu_brew, Tone::Brew, A_MENU_BREW},
                           {187, 77, "Steam", &PA_ICON_STEAM, &pa_mask_menu_steam, Tone::Steam, A_MENU_STEAM},
                           {75, 183, "Water", &PA_ICON_WATER, &pa_mask_menu_water, Tone::Water, A_MENU_WATER},
                           {187, 183, "Flush", &PA_ICON_FLUSH, &pa_mask_menu_flush, Tone::Flush, A_MENU_FLUSH}};
    for (const Card &c : cards) {
        const Palette &pal = palette(c.tone);
        lv_obj_t *card = makePill(menuPage, c.x, c.y, 98, 95, 23);
        lv_obj_set_style_bg_color(card, pal.surface, LV_PART_MAIN);
        if (kinetic) { // mode-tinted tiles with a quiet rim
            lv_obj_set_style_border_color(card, pal.strong, LV_PART_MAIN);
            lv_obj_set_style_border_width(card, LV_MAX(L(1.0f), 1), LV_PART_MAIN);
            lv_obj_set_style_border_opa(card, LV_OPA_50, LV_PART_MAIN);
        }
        lv_obj_set_user_data(card, reinterpret_cast<void *>(c.action));
        // The SVG is drawn at scale 1.125 from (x+31, y+20): a 36-unit box centred 49 / 38 into the tile.
        if (nativeMasks)
            makeMaskIcon(card, c.mask, pal.strong, L(49), L(38));
        else
            makeIcon(card, iconInfo(c.icon, pal.strong), L(49), L(38), 36);
        lv_obj_t *label = makeLabel(card, font(F20));
        lv_obj_set_style_text_color(label, pal.strong, LV_PART_MAIN);
        lv_label_set_text(label, c.label);
        lv_obj_set_width(label, L(98));
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        const lv_font_t *f = font(F20);
        lv_obj_set_pos(label, 0, L(77) - (f->line_height - f->base_line));
    }
    lv_obj_t *standby = makeHit(menuPage, 124, 279, 52, 43);
    lv_obj_set_user_data(standby, reinterpret_cast<void *>(A_MENU_STANDBY));
    if (nativeMasks)
        makeMaskIcon(standby, &pa_mask_nav_power, C_NEUTRAL, L(26), L(21.5f));
    else
        makeIcon(standby, iconInfo(&PA_ICON_POWER, C_NEUTRAL), L(26), L(21.5f), 23);
    lv_obj_t *info = makeHit(menuPage, 184, 279, 52, 43);
    lv_obj_set_user_data(info, reinterpret_cast<void *>(A_MENU_INFO));
    if (nativeMasks)
        makeMaskIcon(info, &pa_mask_nav_info, C_NEUTRAL, L(26), L(21.5f));
    else
        makeIcon(info, iconInfo(&PA_ICON_INFO, C_NEUTRAL), L(26), L(21.5f), 23);
    lv_obj_t *bar = nullptr;
    makeHome(menuPage, &bar);
    lv_obj_set_style_bg_color(bar, C_NEUTRAL, LV_PART_MAIN);
}

void PureAdaptiveUI::buildProfiles() {
    const Palette &b = palette(Tone::Brew);
    profilesPage = makePage(true);
    lv_obj_t *heading = makeLabel(profilesPage, font(F16B));
    lv_obj_set_style_text_letter_space(heading, L(2), LV_PART_MAIN);
    lv_label_set_text(heading, "PROFILES");
    placeText(heading, 180, 57, 200, LV_TEXT_ALIGN_CENTER);

    auto card = [this](lv_obj_t *parent, float x, float y, float w, float h, float r, lv_color_t color) {
        lv_obj_t *obj = lv_obj_create(parent);
        lv_obj_remove_style_all(obj);
        lv_obj_set_pos(obj, X(x), Y(y));
        lv_obj_set_size(obj, L(w), L(h));
        lv_obj_set_style_radius(obj, L(r), LV_PART_MAIN);
        lv_obj_set_style_bg_color(obj, color, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        return obj;
    };
    profileSideLeft = card(profilesPage, -126, 98, 202, 145, 27, C_SURFACE_DIM);
    profileSideRight = card(profilesPage, 284, 98, 202, 145, 27, C_SURFACE_DIM);
    card(profilesPage, 84, 88, 192, 166, 28, C_SURFACE);
    // The card's content slides with the browse direction; the card itself stays put.
    profileCard = lv_obj_create(profilesPage);
    lv_obj_remove_style_all(profileCard);
    lv_obj_set_size(profileCard, LV_PCT(100), LV_PCT(100));

    profileTag = makeLabel(profileCard, font(F16));
    placeText(profileTag, 180, 114, 180, LV_TEXT_ALIGN_CENTER);
    profileName = makeLabel(profileCard, font(F26));
    lv_obj_set_style_text_color(profileName, b.hero, LV_PART_MAIN);
    lv_obj_set_style_text_line_space(profileName, L(20) - font(F26)->line_height, LV_PART_MAIN);
    placeText(profileName, 180, 143, 172, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_height(profileName, font(F26)->line_height + L(20));
    profileMeta = makeLabel(profileCard, font(F16));
    placeText(profileMeta, 180, 187, 180, LV_TEXT_ALIGN_CENTER);

    profileDots = makeLabel(profilesPage, font(F20));
    lv_label_set_recolor(profileDots, true);
    lv_obj_set_style_text_letter_space(profileDots, L(4), LV_PART_MAIN);
    placeText(profileDots, 180, 275, 200, LV_TEXT_ALIGN_CENTER);

    profileSelect = makePill(profilesPage, 105, 285, 150, 36, 18);
    lv_obj_set_style_bg_color(profileSelect, b.hero, LV_PART_MAIN);
    lv_obj_set_user_data(profileSelect, reinterpret_cast<void *>(A_PROFILE_SELECT));
    profileSelectLabel = makeLabel(profileSelect, font(F20B));
    lv_obj_set_style_text_color(profileSelectLabel, C_BG, LV_PART_MAIN);
    lv_obj_center(profileSelectLabel);

    profilePrev = makeHit(profilesPage, 22, 140, 50, 60);
    lv_obj_set_user_data(profilePrev, reinterpret_cast<void *>(A_PROFILE_PREV));
    lv_obj_t *prev = makeLabel(profilePrev, font(F34));
    lv_label_set_text(prev, CHEVRON_L);
    lv_obj_center(prev);
    profileNext = makeHit(profilesPage, 288, 140, 50, 60);
    lv_obj_set_user_data(profileNext, reinterpret_cast<void *>(A_PROFILE_NEXT));
    lv_obj_t *next = makeLabel(profileNext, font(F34));
    lv_label_set_text(next, CHEVRON_R);
    lv_obj_center(next);
    makeHome(profilesPage, nullptr);
}

void PureAdaptiveUI::buildQuickSettings() {
    const Palette &b = palette(Tone::Brew);
    qsPage = makePage(true);
    lv_obj_t *heading = makeLabel(qsPage, font(F16B));
    lv_obj_set_style_text_letter_space(heading, L(1.5f), LV_PART_MAIN);
    lv_label_set_text(heading, "QUICK SETTINGS");
    placeText(heading, 180, 55, 240, LV_TEXT_ALIGN_CENTER);

    const Action actions[3] = {A_QS_TEMPERATURE, A_QS_TARGET, A_NONE};
    for (int i = 0; i < 3; i++) {
        const float y = 79 + 60 * i;
        lv_obj_t *row = makePill(qsPage, 69, y, 222, 52, 19);
        lv_obj_set_user_data(row, reinterpret_cast<void *>(actions[i]));
        if (actions[i] == A_NONE) // stop mode follows the profile and scale; display only
            lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_USER_1);
        qsLabels[i] = makeLabel(qsPage, font(F18));
        lv_obj_set_style_text_color(qsLabels[i], C_ROW_LABEL, LV_PART_MAIN);
        placeText(qsLabels[i], 85, y + 31, 120, LV_TEXT_ALIGN_LEFT);
        qsValues[i] = makeLabel(qsPage, font(F20));
        lv_obj_set_style_text_color(qsValues[i], b.hero, LV_PART_MAIN);
        placeText(qsValues[i], 275, y + 31, 110, LV_TEXT_ALIGN_RIGHT);
    }
    lv_obj_t *flush = makePill(qsPage, 77, 263, 97, 45, 22);
    lv_obj_set_user_data(flush, reinterpret_cast<void *>(A_QS_FLUSH));
    lv_obj_t *flushLabel = makeLabel(flush, font(F20));
    lv_label_set_text(flushLabel, "Flush");
    lv_obj_center(flushLabel);
    qsTare = makePill(qsPage, 185, 263, 97, 45, 22);
    lv_obj_set_user_data(qsTare, reinterpret_cast<void *>(A_QS_TARE));
    qsTareLabel = makeLabel(qsTare, font(F20));
    lv_obj_set_style_text_color(qsTareLabel, b.hero, LV_PART_MAIN);
    lv_label_set_text(qsTareLabel, "Tare");
    lv_obj_center(qsTareLabel);
    makeHome(qsPage, nullptr);
}

// ═════════════════════════════════════════════════════════════════════════════
// View selection and transitions
// ═════════════════════════════════════════════════════════════════════════════

PureAdaptiveUI::View PureAdaptiveUI::computeView() {
    if (otaActive || controller->getSystemState() != SYSTEM_READY)
        return View::System;
    if (welcomeActive) {
        if (controller->getSettings().isSetupDone())
            welcomeActive = false;
        else
            return View::Welcome;
    }

    const int mode = controller->getMode();
    if (mode != lastMode) {
        const bool dualBoiler = controller->getSystemInfo().capabilities.dualBoiler;
        if (mode == MODE_STANDBY)
            dismissShotSummary();
        if (mode == MODE_STEAM)
            page = Page::Steam;
        else if (mode == MODE_WATER)
            page = Page::Water;
        else if (mode == MODE_BREW &&
                 ((lastMode == MODE_STANDBY) || (!dualBoiler && (page == Page::Steam || page == Page::Water))))
            page = Page::Brew;
        lastMode = mode;
    }

    {
        std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
        Process *process = controller->getProcess();
        if (process != nullptr && process->isActive()) {
            switch (process->getType()) {
            case MODE_BREW:
                return static_cast<BrewProcess *>(process)->isUtility() ? View::FlushRun : View::Shot;
            case MODE_STEAM:
                return View::Steam;
            case MODE_WATER:
                return View::Water;
            case MODE_GRIND:
                return View::Grind;
            default:
                break;
            }
        }
        if (brewConfirmVisible)
            return View::Confirm;
        if (mode == MODE_STANDBY)
            return View::Standby;
        if (process == nullptr)
            process = controller->getLastProcess();
        if (page == Page::Brew && process != nullptr && process->getType() == MODE_BREW &&
            !static_cast<BrewProcess *>(process)->isUtility() &&
            static_cast<BrewProcess *>(process)->processStarted != dismissedShot)
            return View::Complete;
    }

    switch (page) {
    case Page::Steam:
        return View::Steam;
    case Page::Water:
        return View::Water;
    case Page::Flush:
        return View::FlushIdle;
    case Page::Menu:
        return View::Menu;
    case Page::Profiles:
        return View::Profiles;
    case Page::QuickSettings:
        return View::QuickSettings;
    case Page::Editor:
        return View::Editor;
    case Page::Info:
        return View::Info;
    case Page::Brew:
    default:
        return View::Brew;
    }
}

lv_obj_t *PureAdaptiveUI::pageFor(View v) const {
    switch (v) {
    case View::Standby:
        return standbyPage;
    case View::Menu:
        return menuPage;
    case View::Profiles:
        return profilesPage;
    case View::QuickSettings:
        return qsPage;
    case View::Water:
        return waterPage;
    case View::FlushIdle:
    case View::FlushRun:
        return flushPage;
    case View::None:
        return nullptr;
    default:
        return pg.root;
    }
}

static Tone toneFor(PureAdaptiveUI::View v, PureAdaptiveUI::EditTarget edit) {
    using V = PureAdaptiveUI::View;
    switch (v) {
    case V::Steam:
        return Tone::Steam;
    case V::Water:
        return Tone::Water;
    case V::FlushIdle:
    case V::FlushRun:
        return Tone::Flush;
    case V::Editor:
        return edit == PureAdaptiveUI::EditTarget::WaterTemperature ? Tone::Water : Tone::Brew;
    case V::System:
    case V::Confirm:
        return Tone::Critical;
    case V::Info:
    case V::Grind:
    case V::Welcome:
    case V::Menu:
        return Tone::Neutral;
    default:
        return Tone::Brew;
    }
}

void PureAdaptiveUI::animTranslateCb(void *obj, int32_t value) {
    lv_obj_set_style_translate_y(static_cast<lv_obj_t *>(obj), static_cast<lv_coord_t>(value), LV_PART_MAIN);
}

void PureAdaptiveUI::animOpaCb(void *obj, int32_t value) {
    lv_obj_set_style_opa(static_cast<lv_obj_t *>(obj), static_cast<lv_opa_t>(value), LV_PART_MAIN);
}

int32_t PureAdaptiveUI::easeOutPath(const lv_anim_t *a) {
    const float t = a->time > 0 ? static_cast<float>(a->act_time) / a->time : 1.0f;
    return a->start_value + static_cast<int32_t>(lroundf((a->end_value - a->start_value) * easeOut(t)));
}

void PureAdaptiveUI::animDoneCb(lv_anim_t *) {
    if (instance != nullptr)
        instance->settlePages();
}

// Hides every page but the current one and clears leftover transition styles once their animations are done.
void PureAdaptiveUI::settlePages() {
    lv_obj_t *active = pageFor(view);
    lv_obj_t *pages[] = {pg.root, waterPage, flushPage, standbyPage, menuPage, profilesPage, qsPage};
    for (lv_obj_t *p : pages) {
        if (p == active)
            continue;
        if (lv_anim_get(p, animTranslateCb) != nullptr || lv_anim_get(p, animOpaCb) != nullptr)
            continue;
        setVisible(p, false);
        lv_obj_set_style_translate_y(p, 0, LV_PART_MAIN);
        lv_obj_set_style_opa(p, LV_OPA_COVER, LV_PART_MAIN);
    }
}

void PureAdaptiveUI::slide(lv_obj_t *p, lv_coord_t from, lv_coord_t to, uint32_t ms, bool) {
    lv_obj_set_style_translate_y(p, from, LV_PART_MAIN);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, p);
    lv_anim_set_exec_cb(&a, animTranslateCb);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_time(&a, ms);
    lv_anim_set_path_cb(&a, easeOutPath);
    lv_anim_set_ready_cb(&a, animDoneCb);
    lv_anim_start(&a);
}

void PureAdaptiveUI::fade(lv_obj_t *p, lv_opa_t from, lv_opa_t to, uint32_t ms, bool) {
    lv_obj_set_style_opa(p, from, LV_PART_MAIN);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, p);
    lv_anim_set_exec_cb(&a, animOpaCb);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_time(&a, ms);
    lv_anim_set_path_cb(&a, easeOutPath);
    lv_anim_set_ready_cb(&a, animDoneCb);
    lv_anim_start(&a);
}

// One transition at a time: whatever is still running is finished first, then the new one starts.
void PureAdaptiveUI::transitionTo(View next) {
    const View previous = view;
    const bool chosen = modeChosen;
    modeChosen = false;
    lv_obj_t *from = pageFor(previous);
    lv_obj_t *to = pageFor(next);
    lv_obj_t *pages[] = {pg.root, waterPage, flushPage, standbyPage, menuPage, profilesPage, qsPage};
    for (lv_obj_t *p : pages) {
        lv_anim_del(p, animTranslateCb);
        lv_anim_del(p, animOpaCb);
        lv_obj_set_style_translate_y(p, 0, LV_PART_MAIN);
        lv_obj_set_style_opa(p, LV_OPA_COVER, LV_PART_MAIN);
    }
    view = next;
    updateStandbyBrightness(next == View::Standby);
    setVisible(to, true);

    // Faults and confirmations appear at once; reduced motion skips every page movement.
    const bool instant = reducedMotion || previous == View::None || next == View::System || next == View::Confirm;
    const lv_coord_t height = lv_disp_get_ver_res(nullptr);
    if (instant) {
        settlePages();
        return;
    }
    if (to == from) {
        // Same shared page in another mode: crossfade the content in. Same mode (e.g. Brew -> shot): no movement.
        if (toneFor(previous, editTarget) != toneFor(next, editTarget))
            fade(to, LV_OPA_TRANSP, LV_OPA_COVER, MS_MODE, false);
        return;
    }
    if (next == View::Menu) {
        lv_obj_move_foreground(to);
        slide(to, height, 0, MS_MENU, false);
    } else if (previous == View::Menu && !chosen) {
        lv_obj_move_foreground(from); // closing reverses opening: the menu leaves downwards
        slide(from, 0, height, MS_MENU, true);
    } else if (next == View::QuickSettings) {
        lv_obj_move_foreground(to);
        slide(to, -height, 0, MS_QUICK, false);
    } else if (previous == View::QuickSettings && next == View::Brew) {
        lv_obj_move_foreground(from);
        slide(from, 0, -height, MS_QUICK, true);
    } else if (previous == View::Standby) {
        setVisible(from, false);
        fade(to, LV_OPA_TRANSP, LV_OPA_COVER, MS_WAKE, false);
    } else {
        // Mode change (also a mode chosen in the menu): the old page fades out while the new one fades in.
        lv_obj_move_foreground(to);
        fade(to, LV_OPA_TRANSP, LV_OPA_COVER, MS_MODE, false);
        if (from != nullptr && from != standbyPage)
            fade(from, LV_OPA_COVER, LV_OPA_TRANSP, MS_MODE, true);
    }
    orderBackLayers();
}

void PureAdaptiveUI::updateStandbyBrightness(bool inStandby) {
    const ::Settings &settings = controller->getSettings();
    if (inStandby) {
        if (standbyEnterTime == 0) {
            standbyEnterTime = ::millis();
            standbyDimmed = false;
        }
    } else if (standbyEnterTime != 0) {
        standbyEnterTime = 0;
        standbyDimmed = false;
        setBrightness(settings.getMainBrightness());
    }
}

void PureAdaptiveUI::render() {
    const View next = computeView();
    if (next != view)
        transitionTo(next);
    const Tone nextTone = toneFor(view, editTarget);
    if (nextTone != tone)
        setTone(nextTone);
    if (kinetic)
        updateKineticLayers();

    switch (view) {
    case View::Standby:
        haloOff();
        renderStandby();
        return;
    case View::Menu:
        haloOff();
        return;
    case View::Profiles:
        haloOff();
        renderProfiles();
        return;
    case View::QuickSettings:
        haloOff();
        renderQuickSettings();
        return;
    case View::Water:
        renderWater();
        return;
    case View::FlushIdle:
    case View::FlushRun:
        renderFlush(view == View::FlushRun);
        return;
    default:
        break;
    }
    wanted = Wanted{};
    switch (view) {
    case View::System:
        renderSystem();
        break;
    case View::Welcome:
        renderWelcome();
        break;
    case View::Confirm:
        renderConfirm();
        break;
    case View::Shot:
        renderShot(false);
        break;
    case View::Complete:
        renderShot(true);
        break;
    case View::Steam:
        renderSteam();
        break;
    case View::Grind:
        renderGrind();
        break;
    case View::Editor:
        renderEditor();
        break;
    case View::Info:
        renderInfo();
        break;
    case View::Brew:
    default:
        renderBrew();
        break;
    }
    applyStdVisibility();
}

void PureAdaptiveUI::applyStdVisibility() {
    const Wanted &w = wanted;
    setVisible(pg.target, w.target);
    setVisible(pg.targetHit, w.targetHit);
    setVisible(pg.divider, w.divider);
    setVisible(pg.profile, w.profile);
    setVisible(pg.profileHit, w.profile && view == View::Brew);
    setVisible(pg.leftValue, w.columns);
    setVisible(pg.leftLabel, w.columns);
    setVisible(pg.rightValue, w.rightColumn);
    setVisible(pg.rightLabel, w.rightColumn);
    setVisible(pg.stepper, w.stepper);
    setVisible(pg.stepperValue, w.stepper);
    setVisible(pg.stepperCaption, w.stepper);
    setVisible(pg.stepperMinus, w.stepperButtons);
    setVisible(pg.stepperPlus, w.stepperButtons);
    setVisible(pg.minus, w.adjust);
    setVisible(pg.plus, w.adjust);
    setVisible(pg.adjustLabel, w.adjust);
    setVisible(pg.action, w.action);
    setVisible(pg.link, w.link);
    setVisible(pg.linkHit, w.link);
    setVisible(pg.home, w.home);
}

// ═════════════════════════════════════════════════════════════════════════════
// Standard page rendering
// ═════════════════════════════════════════════════════════════════════════════

// One muted hue per mode: labels, target, status, controls and halo; numbers lighter and less saturated.
void PureAdaptiveUI::setTone(Tone next) {
    tone = next;
    const Palette &p = palette(next);
    setTextColor(pg.heading, p.main);
    setTextColor(pg.status, p.main);
    setTextColor(pg.hero, p.hero);
    setTextColor(pg.target, p.main);
    setTextColor(pg.profile, p.main);
    setTextColor(pg.leftValue, p.hero);
    setTextColor(pg.rightValue, p.hero);
    setTextColor(pg.leftLabel, p.main);
    setTextColor(pg.rightLabel, p.main);
    setBgColor(pg.stepper, p.surface);
    if (kinetic) {
        lv_obj_set_style_border_color(pg.stepper, p.main, LV_PART_MAIN);
        setBgColor(pg.divider, p.main);
    }
    setTextColor(pg.stepperValue, p.strong);
    setTextColor(pg.stepperCaption, p.main);
    setTextColor(lv_obj_get_child(pg.stepperMinus, 0), p.main);
    setTextColor(lv_obj_get_child(pg.stepperPlus, 0), p.main);
    setTextColor(lv_obj_get_child(pg.minus, 0), p.hero);
    setTextColor(lv_obj_get_child(pg.plus, 0), p.hero);
    setTextColor(pg.adjustLabel, p.main);
    setTextColor(pg.link, p.main);
    setBgColor(pg.homeBar, p.main);
    applyButtonMix(pg.action, actionMix);
}

void PureAdaptiveUI::setStatus(const char *text, lv_color_t color) {
    setText(pg.status, text);
    setTextColor(pg.status, color);
}

// Idle target line: 14 px at baseline 177. During and after a shot: 20 px at 181. Steam: 13 px caption.
void PureAdaptiveUI::setTargetStyle(bool large) {
    const lv_font_t *f = font(large ? F26 : F20);
    if (lv_obj_get_style_text_font(pg.target, LV_PART_MAIN) == f)
        return;
    lv_obj_set_style_text_font(pg.target, f, LV_PART_MAIN);
    placeText(pg.target, 180, large ? 181 : 177, 270, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_y(pg.divider, Y(large ? 195 : 192));
}

void PureAdaptiveUI::setActionGeometry(float y) {
    if (y == actionY)
        return;
    actionY = y;
    lv_obj_set_y(pg.action, Y(y));
}

void PureAdaptiveUI::setAction(const char *text, bool outline) {
    wanted.action = true;
    setText(pg.actionLabel, text);
    if (outline != actionOutline) {
        actionOutline = outline;
        animateButton(pg.action, actionMix, outline);
    }
}

void PureAdaptiveUI::setColumns(const char *leftValue, const char *leftLabel, const char *rightValue, const char *rightLabel) {
    static bool centered = false;
    static bool placed = false;
    wanted.columns = true;
    wanted.rightColumn = rightValue != nullptr;
    const bool c = rightValue == nullptr;
    if (!placed || c != centered) {
        placed = true;
        centered = c;
        placeText(pg.leftValue, c ? 180 : 113, 222, c ? 200 : 130, LV_TEXT_ALIGN_CENTER);
        placeText(pg.leftLabel, c ? 180 : 113, 239, c ? 200 : 130, LV_TEXT_ALIGN_CENTER);
    }
    setText(pg.leftValue, leftValue);
    setText(pg.leftLabel, leftLabel);
    if (rightValue != nullptr) {
        setText(pg.rightValue, rightValue);
        setText(pg.rightLabel, rightLabel);
    }
}

// Real readiness: warnings first, then the controller's temperature-stability tracking (never a fixed threshold).
void PureAdaptiveUI::setBrewStatus() {
    const WarningManager &warnings = controller->getWarnings();
    const String labels = firstLine(warnings.getLabels());
    const Palette &p = palette(Tone::Brew);
    if (warnings.hasError() && labels.length() > 0)
        setStatus(labels.c_str(), palette(Tone::Critical).main);
    else if (labels.length() > 0)
        setStatus(labels.c_str(), C_WARNING);
    else if (!warnings.isTemperatureStable())
        setStatus("Heating", p.main);
    else
        setStatus(DOT " Ready", p.main);
}

// Visual heating progress from the temperature when heating started to the target. Readiness itself comes from the
// controller, so the ring never closes before it says ready.
float PureAdaptiveUI::heatProgress(float current, float target, bool ready, float &baseline, float &baselineTarget) {
    if (ready) {
        baseline = -1.0f;
        return 1.0f;
    }
    if (baseline < 0.0f || fabsf(target - baselineTarget) >= 0.5f || current < baseline - 0.5f) {
        baseline = current;
        baselineTarget = target;
    }
    const float span = target - baseline;
    if (span < 0.5f)
        return 0.97f;
    return LV_MIN(clamp01((current - baseline) / span), 0.97f);
}

void PureAdaptiveUI::renderBrew() {
    setTargetStyle(false);
    setActionGeometry(250);
    setText(pg.heading, "BREW");
    setBrewStatus();
    char value[16], line[64];
    snprintf(value, sizeof(value), "%.1f" DEG, controller->getCurrentTemp());
    setText(pg.hero, value);
    snprintf(line, sizeof(line), "Target %.1f" DEG "C", controller->getTargetTemp());
    setText(pg.target, line);
    setTextColor(pg.target, palette(Tone::Brew).main);
    wanted.target = wanted.targetHit = wanted.divider = wanted.profile = wanted.home = true;
    const Profile &profile = profileManager->getSelectedProfile();
    snprintf(line, sizeof(line), "%s  " CHEVRON_R, profile.label.c_str());
    setText(pg.profile, line);
    setAction(SYM_PLAY "  Brew", false);

    const bool ready = controller->getWarnings().isTemperatureStable();
    const float progress =
        heatProgress(controller->getCurrentTemp(), controller->getTargetTemp(), ready, brewHeatBase, brewHeatTarget);
    setHalo(controller->getWarnings().hasError() ? Tone::Critical : Tone::Brew, progress, false);
}

void PureAdaptiveUI::renderShot(bool complete) {
    char value[24], line[64], left[24], right[24];
    const float elapsed = shotElapsed;
    const float weight = shotWeighed ? shotWeight : -1.0f;
    float weightTarget = 0.0f, timeTarget = 0.0f, brewTemperature = 0.0f;
    bool volumetric = false, calibrating = false;
    float stopLeadS = 0.0f; // how far ahead of the scale the controller stops a volumetric shot
    String phaseName;
    {
        std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
        Process *process = controller->getProcess();
        if (process == nullptr)
            process = controller->getLastProcess();
        if (process == nullptr || process->getType() != MODE_BREW)
            return;
        auto *bp = static_cast<BrewProcess *>(process);
        volumetric = bp->target == ProcessTarget::VOLUMETRIC;
        weightTarget = static_cast<float>(bp->getBrewVolume());
        stopLeadS = static_cast<float>(bp->brewDelay) / 1000.0f;
        timeTarget = bp->getTotalDuration() / 1000.0f;
        brewTemperature = bp->getTemperature();
        if (!complete && bp->phaseIndex < bp->profile.phases.size())
            phaseName = bp->currentPhase.name.length() > 0                     ? bp->currentPhase.name
                        : bp->currentPhase.phase == PhaseType::PHASE_TYPE_BREW ? String("Extraction")
                                                                               : String("Preinfusion");
        calibrating = complete && !shotAborted && controller->getSettings().isDelayAdjust() && !process->isComplete();
    }
    const bool pressure = controller->getSystemInfo().capabilities.pressure;
    const Palette &p = palette(Tone::Brew);
    setTargetStyle(true);
    setActionGeometry(263);
    setText(pg.heading, "BREW");

    if (complete) {
        // A shot stopped by hand or by a fault must not look like a successful one.
        if (shotAborted)
            setStatus("Stopped", p.muted);
        else
            setStatus(calibrating ? "Calibrating" ELLIPSIS : SYM_CHECK " Shot complete", p.main);
        if (weight >= 0.0f) {
            snprintf(value, sizeof(value), "%.1fg", weight);
            snprintf(line, sizeof(line), "%.1f s total", elapsed);
        } else {
            snprintf(value, sizeof(value), "%.1fs", elapsed);
            snprintf(line, sizeof(line), "%s", profileManager->getSelectedProfile().label.c_str());
        }
    } else {
        setStatus(phaseName.c_str(), p.main);
        snprintf(value, sizeof(value), "%.1fs", elapsed);
        if (volumetric && weight >= 0.0f)
            snprintf(line, sizeof(line), "%.1f / %.0f g", weight, weightTarget);
        else if (weight >= 0.0f)
            snprintf(line, sizeof(line), "%.1f g " MIDDOT " Target %.0f s", weight, timeTarget);
        else
            snprintf(line, sizeof(line), "Target %.0f s", timeTarget);
    }
    setText(pg.hero, value);
    setText(pg.target, line);
    setTextColor(pg.target, p.hero);
    wanted.target = wanted.divider = true;

    snprintf(left, sizeof(left), "%.1f" DEG, controller->getCurrentTemp());
    snprintf(line, sizeof(line), "Target %.1f" DEG, brewTemperature);
    if (pressure && complete && peakPressure > 0.0f) {
        snprintf(right, sizeof(right), "%.1f bar", peakPressure);
        setColumns(left, line, right, "Peak pressure");
    } else if (pressure && !complete) {
        snprintf(right, sizeof(right), "%.1f bar", controller->getCurrentPressure());
        setColumns(left, line, right, "Pressure");
    } else {
        setColumns(left, line, nullptr, nullptr);
    }

    if (complete) {
        setAction("Done", false);
        wanted.home = true;
        // Completed: closed ring (the success pulse started when the shot ended). Stopped: calm, dimmer, no pulse.
        setHalo(Tone::Brew, shotAborted ? haloGoal : 1.0f, false);
        if (shotAborted && haloLevelGoal > 0.45f) {
            haloLevelFrom = haloLevelShown;
            haloLevelGoal = 0.45f;
            haloFadeStart = ::millis();
        }
    } else {
        setAction(SYM_STOP "  Stop", true);
        // Fill by the real stop criterion; without one, a quiet indeterminate breath instead of invented progress.
        // Volumetric: aim at the weight the controller itself stops on (scale plus the flow during the brew delay,
        // capped like the controller) and lead by the follow lag, so the ring closes as the pump stops.
        if (volumetric && weightTarget > 0.0f && weight >= 0.0f) {
            const float predicted = LV_MIN(shotRate * stopLeadS, 8.0f) + shotRate * HALO_FOLLOW_MS / 1000.0f;
            setHalo(Tone::Brew, clamp01((weight + predicted) / weightTarget), false);
        } else if (!volumetric && timeTarget > 0.0f && trackedShot != 0)
            setHaloTimed(Tone::Brew, trackedShot, static_cast<unsigned long>(timeTarget * 1000.0f));
        else
            setHalo(Tone::Brew, 1.0f, true);
    }
}

void PureAdaptiveUI::renderSteam() {
    const bool dualBoiler = controller->getSystemInfo().capabilities.dualBoiler;
    bool running = false;
    {
        std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
        Process *process = controller->getProcess();
        running = process != nullptr && process->isActive() && process->getType() == MODE_STEAM;
    }
    const float current = dualBoiler ? controller->getCurrentSteamTemp() : controller->getCurrentTemp();
    const float target = dualBoiler ? controller->getTargetSteamTemp() : controller->getTargetTemp();
    const bool heaterOff = dualBoiler && !controller->isSteamHeaterActive();
    const bool ready = !heaterOff && current + 5.0f > target; // the controller's own steam-ready criterion
    const Palette &p = palette(Tone::Steam);
    char value[16], line[16];
    setTargetStyle(false);
    setActionGeometry(250);
    setText(pg.heading, "STEAM");
    if (running)
        setStatus("Steam assist active", p.main);
    else if (heaterOff)
        setStatus("Heater off", p.muted);
    else if (ready)
        setStatus("Ready to steam", p.main);
    else
        setStatus("Heating", p.main);
    snprintf(value, sizeof(value), "%.1f" DEG, current);
    setText(pg.hero, value);
    setText(pg.target, "Boiler temperature");
    setTextColor(pg.target, p.main);
    wanted.target = wanted.stepper = true;
    wanted.stepperButtons = !running; // no target changes while steam assist runs
    snprintf(line, sizeof(line), "%.0f" DEG "C", target);
    setText(pg.stepperValue, line);
    setText(pg.stepperCaption, "Target");
    wanted.home = !running;

    // Steam assist starts by itself once steam is ready (single boiler); the button only stops it or restarts it.
    if (running)
        setAction(SYM_STOP "  Stop", true);
    else if (dualBoiler)
        setAction(controller->isSteamHeaterActive() ? "Heater off" : "Heater on", false);
    else if (ready)
        setAction("Steam assist", false);

    if (heaterOff)
        setHalo(Tone::Steam, 0.0f, false);
    else if (running)
        setHalo(Tone::Steam, 1.0f, true);
    else
        setHalo(Tone::Steam, heatProgress(current, target, ready, steamHeatBase, steamHeatTarget), false);
}

void PureAdaptiveUI::renderWater() {
    const bool dualBoiler = controller->getSystemInfo().capabilities.dualBoiler;
    bool running = dualBoiler && controller->isWaterValveActive();
    {
        std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
        Process *process = controller->getProcess();
        if (process != nullptr && process->isActive() && process->getType() == MODE_WATER)
            running = true;
    }
    static unsigned long runningSince = 0;
    if (running && runningSince == 0)
        runningSince = ::millis();
    if (!running)
        runningSince = 0;
    const float elapsed = running ? (::millis() - runningSince) / 1000.0f : 0.0f;
    if (running != waterRunning) {
        waterRunning = running;
        lv_obj_invalidate(waterDrop);
    }
    char value[16], line[48];
    if (running) {
        snprintf(value, sizeof(value), "%.1fs", elapsed);
        snprintf(line, sizeof(line), "Water running " MIDDOT " %.1f" DEG "C", controller->getCurrentTemp());
    } else {
        snprintf(value, sizeof(value), "%.1f" DEG "C", controller->getCurrentTemp());
        // The target is editable where the controller supports it (single boiler, like the Stock water screen).
        if (dualBoiler)
            snprintf(line, sizeof(line), "Target %.0f" DEG "C", controller->getTargetTemp());
        else
            snprintf(line, sizeof(line), "Target %.0f" DEG "C " CHEVRON_R, controller->getTargetTemp());
    }
    setText(waterHero, value);
    setText(waterSub, line);
    setVisible(waterSubHit, !running && !dualBoiler);
    setVisible(waterHome, !running);
    setText(waterActionLabel, running ? SYM_STOP "  Stop" : "Start water");
    if (running != waterOutline) {
        waterOutline = running;
        animateButton(waterAction, waterMix, running);
    }
    static float base = -1.0f, baseTarget = 0.0f;
    const bool ready = controller->getWarnings().isTemperatureStable();
    if (running)
        setHalo(Tone::Water, 1.0f, true);
    else
        setHalo(Tone::Water, heatProgress(controller->getCurrentTemp(), controller->getTargetTemp(), ready, base, baseTarget),
                false);
}

void PureAdaptiveUI::renderFlush(bool running) {
    char value[16];
    const unsigned long now = ::millis();
    const bool complete = !running && flushCompleteUntil != 0 && now < flushCompleteUntil;
    if (!complete)
        flushCompleteUntil = 0;
    const int timed = running ? flushDuration : controller->getSettings().getFlushDuration();
    if (running) {
        snprintf(value, sizeof(value), "%.1fs", flushElapsed);
        setText(flushHero, value);
        setText(flushSub, "Flushing group head");
        setText(flushCaption, "Stop");
    } else if (complete) {
        setText(flushHero, "Complete");
        setText(flushSub, "Group head rinsed");
        setText(flushCaption, timed > 0 ? "Start flush" : "Hold to flush");
    } else {
        setText(flushHero, "Purge");
        setText(flushSub, "Group head rinse");
        setText(flushCaption, timed > 0 ? "Start flush" : "Hold to flush");
    }
    setVisible(flushHome, !running);
    if (running != flushRunning) {
        flushRunning = running;
        lv_obj_invalidate(flushSpray);
    }
    if (running != flushOutline) {
        flushOutline = running;
        animateButton(flushButton, flushMix, running);
    }
    // Progress only from the controller's own timed duration; a hold flush breathes.
    if (running && timed > 0 && flushTotalMs > 0)
        setHaloTimed(Tone::Flush, flushStarted, flushTotalMs); // closes exactly when pump and drain are done
    else if (running)
        setHalo(Tone::Flush, 1.0f, true);
    else
        setHalo(Tone::Flush, 1.0f, false);
}

void PureAdaptiveUI::renderGrind() {
    setTargetStyle(false);
    setActionGeometry(250);
    setText(pg.heading, "GRIND");
    setStatus("Grinding", palette(Tone::Neutral).main);
    setText(pg.hero, "");
    setAction(SYM_STOP "  Stop", true);
    setHalo(Tone::Neutral, 1.0f, true);
}

void PureAdaptiveUI::renderEditor() {
    char value[16];
    setTargetStyle(false);
    setActionGeometry(250);
    setStatus("Adjust target", palette(tone).main);
    if (editTarget == EditTarget::Temperature || editTarget == EditTarget::WaterTemperature) {
        setText(pg.heading, editTarget == EditTarget::Temperature ? "TEMPERATURE" : "WATER TEMPERATURE");
        snprintf(value, sizeof(value), "%.1f" DEG, controller->getTargetTemp());
        setText(pg.hero, value);
        setText(pg.adjustLabel, "1" DEG "C");
    } else {
        const Profile &profile = profileManager->getSelectedProfile();
        if (profile.isVolumetric() && controller->isVolumetricAvailable()) {
            setText(pg.heading, "TARGET YIELD");
            snprintf(value, sizeof(value), "%.0fg", profile.getTotalVolume());
            setText(pg.adjustLabel, "1 g");
        } else {
            setText(pg.heading, "TARGET TIME");
            snprintf(value, sizeof(value), "%.0fs", profile.getTotalDuration());
            setText(pg.adjustLabel, "1 s");
        }
        setText(pg.hero, value);
    }
    wanted.adjust = wanted.home = true;
    setAction("Done", false);
    if (profileDirty && editTarget != EditTarget::WaterTemperature) {
        setText(pg.link, "Save to profile " CHEVRON_R);
        wanted.link = true;
    }
    haloOff();
}

void PureAdaptiveUI::renderSystem() {
    const SystemState state = otaActive ? SYSTEM_UPDATING : controller->getSystemState();
    const String message = otaActive ? String("Updating firmware") : controller->getSystemStateMessage();
    const char *heading = "GAGGIMATE";
    const char *hero = "--";
    const Palette &crit = palette(Tone::Critical);
    const Palette &neutral = palette(Tone::Neutral);
    bool critical = false;
    char percent[8];
    switch (state) {
    case SYSTEM_UPDATING:
        heading = "UPDATING";
        if (otaProgress >= 0) {
            snprintf(percent, sizeof(percent), "%d%%", static_cast<int>(otaProgress));
            hero = percent;
        }
        break;
    case SYSTEM_AUTOTUNING:
        heading = "AUTOTUNE";
        break;
    case SYSTEM_PROTOCOL_MISMATCH:
        heading = "UPDATE REQUIRED";
        hero = "!";
        critical = true;
        break;
    case SYSTEM_ERROR:
        heading = "ERROR";
        hero = "!";
        critical = true;
        break;
    case SYSTEM_WAITING_CONTROLLER:
        heading = "WARNING";
        hero = "!";
        critical = true;
        break;
    default:
        break;
    }
    const Palette &p = critical ? crit : neutral;
    setTargetStyle(false);
    setText(pg.heading, heading);
    setTextColor(pg.heading, p.main);
    setTextColor(pg.hero, p.hero);
    setStatus(message.c_str(), p.main);
    setText(pg.hero, hero);
    if (state == SYSTEM_WAITING_CONTROLLER) {
        setText(pg.target, "Machine unavailable");
        setTextColor(pg.target, crit.main);
        wanted.target = true;
    } else if (state == SYSTEM_PROTOCOL_MISMATCH || state == SYSTEM_UPDATING) {
        const String ip = apActive ? String("4.4.4.1") : WiFi.localIP().toString();
        setText(pg.target, ("http://" + ip).c_str());
        setTextColor(pg.target, neutral.main);
        wanted.target = true;
    }
    if (critical)
        setHalo(Tone::Critical, 1.0f, false);
    else
        setHalo(Tone::Neutral, 1.0f, true);
}

void PureAdaptiveUI::renderWelcome() {
    const Palette &n = palette(Tone::Neutral);
    setTargetStyle(false);
    setActionGeometry(250);
    setText(pg.heading, "WELCOME");
    setStatus("Finish setup in the web app", n.main);
    setText(pg.hero, "");
    const String ip = apActive ? String("4.4.4.1") : WiFi.localIP().toString();
    setText(pg.target, ("http://" + ip).c_str());
    setTextColor(pg.target, n.hero);
    wanted.target = wanted.divider = true;
    if (apActive) {
        setText(pg.profile, "Wi-Fi " MIDDOT " GaggiMate");
        wanted.profile = true;
    }
    setAction("Continue", false);
    haloOff();
}

void PureAdaptiveUI::renderConfirm() {
    const Palette &crit = palette(Tone::Critical);
    setTargetStyle(false);
    setActionGeometry(250);
    setText(pg.heading, "WARNING");
    setStatus("Check before brewing", crit.main);
    setText(pg.hero, "!");
    String labels = controller->getWarnings().getLabels();
    labels.replace("\n", " " MIDDOT " ");
    setText(pg.target, labels.c_str());
    setTextColor(pg.target, crit.main);
    wanted.target = true;
    setAction("Brew anyway", false);
    setText(pg.link, CHEVRON_L " Back");
    wanted.link = true;
    setHalo(Tone::Critical, 1.0f, false);
}

void PureAdaptiveUI::renderInfo() {
    const Palette &n = palette(Tone::Neutral);
    setTargetStyle(false);
    setActionGeometry(250);
    setText(pg.heading, "INFORMATION");
    const bool wifi = !apActive && WiFi.status() == WL_CONNECTED;
    const String status = apActive ? String("Access point " MIDDOT " GaggiMate")
                          : wifi   ? "Wi-Fi " MIDDOT " " + controller->getSettings().getWifiSsid()
                                   : String("Wi-Fi disconnected");
    setStatus(status.c_str(), n.main);
    setText(pg.hero, "");
    const String ip = apActive ? String("4.4.4.1") : WiFi.localIP().toString();
    setText(pg.target, ("http://" + ip).c_str());
    setTextColor(pg.target, n.hero);
    wanted.target = wanted.divider = wanted.profile = wanted.home = true;
    setText(pg.profile,
            ("Display " + String(BUILD_GIT_VERSION) + " " MIDDOT " Controller " + controller->getSystemInfo().version).c_str());
    // Switch between the two Pure Adaptive designs right here (the display restarts into the other one).
    setText(pg.link, kinetic ? "Design: Kinetic " CHEVRON_R : "Design: Pure " CHEVRON_R);
    wanted.link = true;
    setAction("Done", false);
    haloOff();
}

// ═════════════════════════════════════════════════════════════════════════════
// Dedicated pages
// ═════════════════════════════════════════════════════════════════════════════

void PureAdaptiveUI::renderStandby() {
    const ::Settings &settings = controller->getSettings();
    struct tm now;
    char clock[8] = "--:--", date[48] = "";
    if (getLocalTime(&now, 5)) {
        static const char *const DAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
        static const char *const MONTHS[] = {"January", "February", "March",     "April",   "May",      "June",
                                             "July",    "August",   "September", "October", "November", "December"};
        if (settings.isClock24hFormat()) {
            strftime(clock, sizeof(clock), "%H:%M", &now);
            snprintf(date, sizeof(date), "%s, %d %s", DAYS[now.tm_wday], now.tm_mday, MONTHS[now.tm_mon]);
        } else {
            const int hour = now.tm_hour % 12 == 0 ? 12 : now.tm_hour % 12;
            snprintf(clock, sizeof(clock), "%d:%02d", hour, now.tm_min);
            snprintf(date, sizeof(date), "%s, %d %s " MIDDOT " %s", DAYS[now.tm_wday], now.tm_mday, MONTHS[now.tm_mon],
                     now.tm_hour < 12 ? "AM" : "PM");
        }
    }
    setText(standbyClock, clock);
    setText(standbyDate, date);
    // The existing brightness policy decides when the panel dims; the clock follows with its dim tones.
    if (!standbyDimmed && standbyEnterTime > 0 && ::millis() - standbyEnterTime >= settings.getStandbyBrightnessTimeout()) {
        standbyDimmed = true;
        setBrightness(settings.getStandbyBrightness());
    }
    setTextColor(standbyClock, standbyDimmed ? C_CLOCK_DIM : C_CLOCK);
    setTextColor(standbyDate, standbyDimmed ? C_DATE_DIM : C_DATE);
}

void PureAdaptiveUI::renderProfiles() {
    std::lock_guard<std::mutex> guard(profilesMutex);
    const Palette &b = palette(Tone::Brew);
    const int count = static_cast<int>(profiles.size());
    if (count == 0) {
        setText(profileTag, "");
        setText(profileName, "Loading" ELLIPSIS);
        setText(profileMeta, "");
        setVisible(profileSelect, false);
        return;
    }
    browseIndex = LV_CLAMP(0, browseIndex, count - 1);
    if (browseIndex == renderedBrowseIndex && profilesGeneration == renderedProfilesGeneration)
        return;
    const bool moved = renderedBrowseIndex >= 0 && browseIndex != renderedBrowseIndex;
    renderedBrowseIndex = browseIndex;
    renderedProfilesGeneration = profilesGeneration;

    const ProfileCard &card = profiles[browseIndex];
    const bool active = card.id == controller->getSettings().getSelectedProfile();
    setText(profileTag, active ? DOT " ACTIVE PROFILE" : "BREW PROFILE");
    setTextColor(profileTag, active ? b.main : b.muted);
    setText(profileName, card.label.c_str());
    // A one-line name sits between the two-line baselines (143 and 163 in the reference).
    lv_point_t size;
    lv_txt_get_size(&size, card.label.c_str(), font(F26), 0, 0, L(172), LV_TEXT_FLAG_NONE);
    const bool twoLines = size.y > font(F26)->line_height;
    lv_obj_set_y(profileName, Y(twoLines ? 143 : 153) - (font(F26)->line_height - font(F26)->base_line));
    char meta[64];
    if (card.volumetric)
        snprintf(meta, sizeof(meta), "%.0f" DEG "C " MIDDOT " %.0f g " MIDDOT " %.0f s", card.temperature, card.volume,
                 card.duration);
    else
        snprintf(meta, sizeof(meta), "%.0f" DEG "C " MIDDOT " %.0f s", card.temperature, card.duration);
    setText(profileMeta, meta);
    setTextColor(profileMeta, b.main);

    String dots;
    if (count <= 7) {
        for (int i = 0; i < count; i++)
            dots += i == browseIndex ? "#EEE8E4 " DOT "#" : "#404040 " DOT "#";
    } else {
        dots = String(browseIndex + 1) + " / " + String(count);
    }
    setText(profileDots, dots.c_str());
    setVisible(profileSideLeft, browseIndex > 0);
    setVisible(profileSideRight, browseIndex + 1 < count);
    setVisible(profilePrev, browseIndex > 0);
    setVisible(profileNext, browseIndex + 1 < count);
    setTextColor(lv_obj_get_child(profilePrev, 0), b.main);
    setTextColor(lv_obj_get_child(profileNext, 0), b.main);
    setVisible(profileSelect, true);
    setText(profileSelectLabel, active ? SYM_CHECK " Selected" : "Select");

    // Carousel: the card's content arrives from the side it was swiped towards (240 ms).
    if (moved && !reducedMotion) {
        lv_anim_del(profileCard, nullptr);
        const lv_coord_t offset = L(40) * (browseDirection >= 0 ? 1 : -1);
        lv_obj_set_style_translate_x(profileCard, offset, LV_PART_MAIN);
        lv_obj_set_style_opa(profileCard, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, profileCard);
        lv_anim_set_exec_cb(&a, [](void *obj, int32_t v) {
            lv_obj_set_style_translate_x(static_cast<lv_obj_t *>(obj), static_cast<lv_coord_t>(v), LV_PART_MAIN);
        });
        lv_anim_set_values(&a, offset, 0);
        lv_anim_set_time(&a, MS_PROFILES);
        lv_anim_set_path_cb(&a, easeOutPath);
        lv_anim_start(&a);
        lv_anim_t f;
        lv_anim_init(&f);
        lv_anim_set_var(&f, profileCard);
        lv_anim_set_exec_cb(&f, animOpaCb);
        lv_anim_set_values(&f, LV_OPA_TRANSP, LV_OPA_COVER);
        lv_anim_set_time(&f, MS_PROFILES);
        lv_anim_set_path_cb(&f, easeOutPath);
        lv_anim_start(&f);
    }
}

void PureAdaptiveUI::renderQuickSettings() {
    char value[32];
    const Profile &profile = profileManager->getSelectedProfile();
    const bool byWeight = profile.isVolumetric() && controller->isVolumetricAvailable();
    setText(qsLabels[0], "Temperature");
    snprintf(value, sizeof(value), "%.1f" DEG " " CHEVRON_R, controller->getTargetTemp());
    setText(qsValues[0], value);
    setText(qsLabels[1], byWeight ? "Target yield" : "Target time");
    if (byWeight)
        snprintf(value, sizeof(value), "%.0f g " CHEVRON_R, profile.getTotalVolume());
    else
        snprintf(value, sizeof(value), "%.0f s " CHEVRON_R, profile.getTotalDuration());
    setText(qsValues[1], value);
    setText(qsLabels[2], "Stop mode");
    setText(qsValues[2], byWeight ? "Weight" : "Time");
    const bool scale = controller->isVolumetricAvailable();
    setVisible(qsTare, scale);
    if (scale && ::millis() < tareShownUntil) {
        snprintf(value, sizeof(value), "%.1f g", static_cast<float>(lastWeight));
        setText(qsTareLabel, value);
    } else {
        setText(qsTareLabel, "Tare");
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// Dark Outline buttons: filled Start and outlined Stop blend over 220 ms; the action itself is immediate
// ═════════════════════════════════════════════════════════════════════════════

void PureAdaptiveUI::animateButton(lv_obj_t *button, uint8_t &mix, bool outline) {
    lv_anim_del(button, buttonMixCb);
    const uint8_t goal = outline ? 255 : 0;
    if (reducedMotion) {
        mix = goal;
        if (button == flushButton)
            applyFlushButtonMix();
        else
            applyButtonMix(button, mix);
        return;
    }
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, button);
    lv_anim_set_exec_cb(&a, buttonMixCb);
    lv_anim_set_values(&a, mix, goal);
    lv_anim_set_time(&a, MS_BUTTON);
    lv_anim_set_path_cb(&a, easeOutPath);
    lv_anim_start(&a);
}

void PureAdaptiveUI::buttonMixCb(void *var, int32_t value) {
    PureAdaptiveUI *ui = instance;
    auto *button = static_cast<lv_obj_t *>(var);
    const auto mix = static_cast<uint8_t>(LV_CLAMP(0, value, 255));
    if (button == ui->flushButton) {
        ui->flushMix = mix;
        ui->applyFlushButtonMix();
        return;
    }
    if (button == ui->pg.action)
        ui->actionMix = mix;
    else if (button == ui->waterAction)
        ui->waterMix = mix;
    ui->applyButtonMix(button, mix);
}

void PureAdaptiveUI::applyButtonMix(lv_obj_t *button, uint8_t mix) {
    // Alerts and neutral pages keep the warm Brew capsule, as in the reference warning and info screens.
    const Tone t = button == waterAction ? Tone::Water : (tone == Tone::Critical || tone == Tone::Neutral ? Tone::Brew : tone);
    const Palette &p = palette(t);
    if (kinetic) {
        // Start: dark mode-tinted capsule, bright rim, light label. Stop: Dark Outline (near-black, rim, accent label).
        lv_obj_set_style_bg_color(button, lv_color_mix(C_BG, p.surface, mix), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(button, LV_OPA_90, LV_PART_MAIN);
        lv_obj_set_style_border_color(button, p.main, LV_PART_MAIN);
        lv_obj_set_style_border_opa(button, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_t *label = lv_obj_get_child(button, 0);
        if (label != nullptr)
            lv_obj_set_style_text_color(label, lv_color_mix(p.main, p.hero, mix), LV_PART_MAIN);
        return;
    }
    lv_obj_set_style_bg_color(button, lv_color_mix(C_BG, p.strong, mix), LV_PART_MAIN);
    lv_obj_set_style_border_color(button, p.main, LV_PART_MAIN);
    lv_obj_set_style_border_opa(button, mix, LV_PART_MAIN);
    lv_obj_t *label = lv_obj_get_child(button, 0);
    if (label != nullptr)
        lv_obj_set_style_text_color(label, lv_color_mix(p.strong, C_BUTTON_TEXT, mix), LV_PART_MAIN);
}

void PureAdaptiveUI::applyFlushButtonMix() { lv_obj_invalidate(flushButton); }

void PureAdaptiveUI::flushButtonDrawCb(lv_event_t *e) {
    auto *ui = static_cast<PureAdaptiveUI *>(lv_event_get_user_data(e));
    lv_obj_t *obj = lv_event_get_target(e);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    const Palette &p = palette(Tone::Flush);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    const lv_coord_t cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2;
    const lv_coord_t r = ui->L(43);
    const uint8_t mix = ui->flushMix;
    const bool pressed = lv_obj_has_state(obj, LV_STATE_PRESSED);
    const lv_opa_t pageOpa = lv_obj_get_style_opa_recursive(obj, LV_PART_MAIN);
    const auto scaled = [pageOpa](int opa) { return static_cast<lv_opa_t>(opa * pageOpa / 255); };

    lv_draw_rect_dsc_t circle;
    lv_draw_rect_dsc_init(&circle);
    circle.radius = LV_RADIUS_CIRCLE;
    circle.bg_color = ui->kinetic ? lv_color_mix(C_BG, p.surface, mix) : lv_color_mix(C_BG, p.strong, mix);
    circle.bg_opa = scaled(pressed ? LV_OPA_70 : ui->kinetic ? LV_OPA_90 : LV_OPA_COVER);
    circle.border_color = p.main;
    circle.border_width = LV_MAX(ui->L(1.2f), 1);
    circle.border_opa = scaled(ui->kinetic ? LV_OPA_COVER : mix);
    const lv_area_t disc = {static_cast<lv_coord_t>(cx - r), static_cast<lv_coord_t>(cy - r), static_cast<lv_coord_t>(cx + r),
                            static_cast<lv_coord_t>(cy + r)};
    lv_draw_rect(ctx, &circle, &disc);

    // Play triangle (171,239 / 171,275 / 199,257) fades out while the square (166,243, 28 px) fades in.
    if (mix < 255) {
        lv_draw_rect_dsc_t tri;
        lv_draw_rect_dsc_init(&tri);
        tri.bg_color = ui->kinetic ? p.hero : C_FLUSH_GLYPH;
        tri.bg_opa = scaled(255 - mix);
        lv_point_t pts[3] = {{static_cast<lv_coord_t>(cx + ui->L(-9)), static_cast<lv_coord_t>(cy + ui->L(-18))},
                             {static_cast<lv_coord_t>(cx + ui->L(-9)), static_cast<lv_coord_t>(cy + ui->L(18))},
                             {static_cast<lv_coord_t>(cx + ui->L(19)), cy}};
        lv_draw_polygon(ctx, &tri, pts, 3);
    }
    if (mix > 0) {
        lv_draw_rect_dsc_t sq;
        lv_draw_rect_dsc_init(&sq);
        sq.bg_color = p.strong;
        sq.bg_opa = scaled(mix);
        sq.radius = ui->L(3);
        const lv_coord_t h = ui->L(14);
        const lv_area_t square = {static_cast<lv_coord_t>(cx - h), static_cast<lv_coord_t>(cy - h),
                                  static_cast<lv_coord_t>(cx + h), static_cast<lv_coord_t>(cy + h)};
        lv_draw_rect(ctx, &sq, &square);
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// Dynamic Halo
// ═════════════════════════════════════════════════════════════════════════════

// Time-based progress follows the clock on every motion tick, so it runs smoothly and ends with the process.
void PureAdaptiveUI::setHaloTimed(Tone t, unsigned long startMs, unsigned long durationMs) {
    setHalo(t, clamp01((::millis() - startMs) / static_cast<float>(durationMs)), false);
    haloTimedStart = startMs;
    haloTimedDuration = durationMs;
}

// Only records the goal; the motion tick moves the ring there and redraws just the part that changed.
void PureAdaptiveUI::setHalo(Tone t, float progress, bool breathing) {
    const unsigned long now = ::millis();
    haloTimedDuration = 0;
    const lv_color_t color = palette(t).main;
    bool redraw = false;
    if (!haloOn) {
        haloOn = true;
        haloShown = haloGoal = progress;
        haloLevelShown = 0.0f;
        redraw = true;
    }
    if (color.full != haloColor.full) {
        haloColor = color;
        redraw = true;
    }
    if (haloLevelGoal != 1.0f && !(view == View::Complete && shotAborted)) {
        haloLevelFrom = haloLevelShown;
        haloLevelGoal = 1.0f;
        haloFadeStart = now;
    }
    haloGoal = progress;
    if (breathing != haloBreathing) {
        haloBreathing = breathing;
        if (!breathing)
            haloBreath = 1.0f;
        redraw = true;
    }
    if (redraw)
        invalidateHalo();
}

void PureAdaptiveUI::haloOff() {
    if (!haloOn || haloLevelGoal == 0.0f)
        return;
    haloLevelFrom = haloLevelShown;
    haloLevelGoal = 0.0f;
    haloFadeStart = ::millis();
    haloBreathing = false;
}

// Once, after a successful shot or timed flush (1.4 s); never after an abort.
void PureAdaptiveUI::pulseHalo() {
    if (!reducedMotion)
        pulseStart = ::millis();
}

// Marks the ring band between two progress values (0 = 12 o'clock, clockwise) in boxes of at most 30 degrees, so a
// growing ring redraws only its newest sliver instead of the whole circle.
void PureAdaptiveUI::invalidateHaloRange(float from, float to) {
    if (from > to)
        std::swap(from, to);
    const float r = HALO_RADIUS * scale;
    const float band = HALO_BAND * scale;
    const float pad = 4.0f / 360.0f; // round caps and the tip glow reach past the end angle
    from = LV_MAX(from - pad, -pad);
    to = LV_MIN(to + pad, 1.0f + pad);
    const float step = 30.0f / 360.0f;
    for (float a0 = from; a0 < to; a0 += step) {
        const float a1 = LV_MIN(a0 + step, to);
        float x1 = 1e9f, y1 = 1e9f, x2 = -1e9f, y2 = -1e9f;
        for (int k = 0; k <= 6; k++) {
            const float angle = (a0 + (a1 - a0) * k / 6.0f) * 2.0f * static_cast<float>(M_PI) - static_cast<float>(M_PI) / 2.0f;
            for (float rr : {r - band, r + band}) {
                const float x = centerX + cosf(angle) * rr, y = centerY + sinf(angle) * rr;
                x1 = LV_MIN(x1, x);
                y1 = LV_MIN(y1, y);
                x2 = LV_MAX(x2, x);
                y2 = LV_MAX(y2, y);
            }
        }
        const lv_area_t area = {static_cast<lv_coord_t>(floorf(x1) - 1), static_cast<lv_coord_t>(floorf(y1) - 1),
                                static_cast<lv_coord_t>(ceilf(x2) + 1), static_cast<lv_coord_t>(ceilf(y2) + 1)};
        lv_obj_invalidate_area(haloObj, &area);
    }
}

void PureAdaptiveUI::invalidateHalo() { invalidateHaloRange(0.0f, 1.0f); }

// Halo colour over black for a given alpha, rounded to RGB565 without letting green outrun red and blue (which would
// tint a warm glow green at low alpha).
static lv_color_t haloTone(const float base[3], float alpha) {
    const float r = base[0] * alpha, g = base[1] * alpha, b = base[2] * alpha;
    const int r5 = static_cast<int>(lroundf(r / 8.0f)), b5 = static_cast<int>(lroundf(b / 8.0f));
    int g6 = static_cast<int>(lroundf(g / 4.0f));
    const float ref = LV_MAX(r, b);
    if (ref > 0.0f)
        g6 = LV_MIN(g6, static_cast<int>(lroundf(2.0f * (r >= b ? r5 : b5) * g / ref)));
    return lv_color_make(static_cast<uint8_t>(LV_MIN(r5, 31) << 3), static_cast<uint8_t>(LV_CLAMP(0, g6, 63) << 2),
                         static_cast<uint8_t>(LV_MIN(b5, 31) << 3));
}

void PureAdaptiveUI::haloDrawCb(lv_event_t *e) {
    auto *ui = static_cast<PureAdaptiveUI *>(lv_event_get_user_data(e));
    if (!ui->haloOn || ui->haloLevelShown <= 0.0f || ui->haloLevel <= 0)
        return;
    const float progress = ui->haloShown;
    if (progress <= 0.001f)
        return;
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    // Most redraws are text in the middle of the screen; skip unless the area actually touches the ring band.
    const lv_area_t *clip = ctx->clip_area;
    const float r = HALO_RADIUS * ui->scale, band = HALO_BAND * ui->scale;
    const float nx = LV_CLAMP(clip->x1, ui->centerX, clip->x2) - ui->centerX;
    const float ny = LV_CLAMP(clip->y1, ui->centerY, clip->y2) - ui->centerY;
    const float fx = LV_MAX(fabsf(clip->x1 - ui->centerX), fabsf(clip->x2 - ui->centerX));
    const float fy = LV_MAX(fabsf(clip->y1 - ui->centerY), fabsf(clip->y2 - ui->centerY));
    if (sqrtf(nx * nx + ny * ny) > r + band || sqrtf(fx * fx + fy * fy) < r - band)
        return;

    const PaHaloStyle &style = *ui->haloStyle;
    const int level = LV_MIN(ui->haloLevel, 2);
    const float strength = style.levels[level] * ui->haloLevelShown * ui->haloBreath * (1.0f + ui->haloPulse);
    const lv_point_t center = {ui->centerX, ui->centerY};
    const bool full = progress >= 0.999f;
    const uint16_t start = 270;
    const uint16_t end = static_cast<uint16_t>((270 + static_cast<int>(lroundf(360.0f * progress))) % 360);
    const float base[3] = {static_cast<float>(LV_COLOR_GET_R(ui->haloColor) << 3),
                           static_cast<float>(LV_COLOR_GET_G(ui->haloColor) << 2),
                           static_cast<float>(LV_COLOR_GET_B(ui->haloColor) << 3)};
    // The ring lies on black: composite the layers here (each narrower one over the wider) and draw them opaque.
    float covered = 0.0f;
    for (int i = 0; i < style.layers; i++) {
        const float a = LV_MIN(style.opacities[i] * strength, 1.0f);
        covered = covered * (1.0f - a) + a;
        lv_draw_arc_dsc_t arc;
        lv_draw_arc_dsc_init(&arc);
        if (ui->kinetic) { // over artwork: real alpha, each layer on top of the last
            arc.color = ui->haloColor;
            arc.opa = static_cast<lv_opa_t>(lroundf(a * 255.0f));
            if (arc.opa <= LV_OPA_MIN)
                continue;
        } else {
            arc.color = haloTone(base, covered);
            if (arc.color.full == 0)
                continue;
            arc.opa = LV_OPA_COVER;
        }
        arc.width = LV_MAX(static_cast<lv_coord_t>(lroundf(style.widths[i] * ui->scale)), 1);
        arc.rounded = full ? 0 : 1;
        const uint16_t radius = static_cast<uint16_t>(lroundf(r + arc.width / 2.0f));
        lv_draw_arc(ctx, &arc, &center, radius, full ? 0 : start, full ? 360 : end);
    }

    // Leading end (styles with a tip glow, while the ring fills): a soft glow of three discs composited over black,
    // the last few degrees of the core redrawn so the line stays crisp through it, then a slightly brighter cap.
    if (style.tipGlow <= 0.0f || full || ui->haloBreathing || progress < 0.01f)
        return;
    const int core = style.layers - 1;
    const float angle = progress * 2.0f * static_cast<float>(M_PI) - static_cast<float>(M_PI) / 2.0f;
    const lv_coord_t tx = static_cast<lv_coord_t>(lroundf(ui->centerX + cosf(angle) * r));
    const lv_coord_t ty = static_cast<lv_coord_t>(lroundf(ui->centerY + sinf(angle) * r));
    {
        lv_draw_rect_dsc_t glow;
        lv_draw_rect_dsc_init(&glow);
        glow.radius = LV_RADIUS_CIRCLE;
        const float radii[3] = {style.tipGlow, style.tipGlow * 0.72f, style.tipGlow * 0.48f};
        float alpha = 0.0f;
        for (float radiusRef : radii) {
            const float a = LV_MIN(style.tipOpacity / 2.4f * strength, 1.0f);
            alpha = alpha * (1.0f - a) + a;
            if (ui->kinetic) {
                glow.bg_color = ui->haloColor;
                glow.bg_opa = static_cast<lv_opa_t>(lroundf(a * 255.0f));
            } else {
                glow.bg_color = haloTone(base, alpha);
                if (glow.bg_color.full == 0)
                    continue;
            }
            const lv_coord_t g = ui->L(radiusRef);
            const lv_area_t area = {static_cast<lv_coord_t>(tx - g), static_cast<lv_coord_t>(ty - g),
                                    static_cast<lv_coord_t>(tx + g), static_cast<lv_coord_t>(ty + g)};
            lv_draw_rect(ctx, &glow, &area);
        }
    }
    {
        lv_draw_arc_dsc_t line;
        lv_draw_arc_dsc_init(&line);
        line.color = ui->kinetic ? ui->haloColor : haloTone(base, LV_MIN(style.opacities[core] * strength, 1.0f));
        line.opa =
            ui->kinetic ? static_cast<lv_opa_t>(lroundf(LV_MIN(style.opacities[core] * strength, 1.0f) * 255.0f)) : LV_OPA_COVER;
        line.width = LV_MAX(static_cast<lv_coord_t>(lroundf(style.widths[core] * ui->scale)), 1);
        line.rounded = 1;
        const int span = LV_MIN(static_cast<int>(lroundf(360.0f * progress)), 6);
        lv_draw_arc(ctx, &line, &center, static_cast<uint16_t>(lroundf(r + line.width / 2.0f)), (end + 360 - span) % 360, end);
    }
    lv_draw_rect_dsc_t dot;
    lv_draw_rect_dsc_init(&dot);
    dot.radius = LV_RADIUS_CIRCLE;
    const lv_coord_t cap = LV_MAX(static_cast<lv_coord_t>(lroundf(style.widths[core] * ui->scale / 2.0f)), 1);
    dot.bg_color = lv_color_mix(lv_color_white(), haloTone(base, 1.0f), 70);
    dot.bg_opa = static_cast<lv_opa_t>(LV_MIN(255.0f, 255.0f * strength));
    const lv_area_t capArea = {static_cast<lv_coord_t>(tx - cap), static_cast<lv_coord_t>(ty - cap),
                               static_cast<lv_coord_t>(tx + cap), static_cast<lv_coord_t>(ty + cap)};
    lv_draw_rect(ctx, &dot, &capArea);
}

// ═════════════════════════════════════════════════════════════════════════════
// Motion tick (33 ms): halo progress/fade/breath/pulse, water wave, flush spray. Phases come from the clock, so
// repeated telemetry never restarts an animation.
// ═════════════════════════════════════════════════════════════════════════════

void PureAdaptiveUI::motionTimerCb(lv_timer_t *timer) { static_cast<PureAdaptiveUI *>(timer->user_data)->stepMotion(); }

void PureAdaptiveUI::stepMotion() {
    const unsigned long now = ::millis();
    const float dt = LV_MIN(static_cast<float>(now - lastMotionTick), 200.0f);
    lastMotionTick = now;
    bool changed = false;
    if (spriteKind >= 0)
        stepSprite(now);
    // Progress: time-based straight from the clock; otherwise a continuous follow towards the latest goal that
    // never restarts when new readings arrive (scale values come in bursts).
    const float before = haloShown;
    if (haloTimedDuration > 0 && haloOn) {
        haloShown = haloGoal = clamp01((now - haloTimedStart) / static_cast<float>(haloTimedDuration));
    } else if (haloShown != haloGoal) {
        const float k = reducedMotion ? 1.0f : 1.0f - expf(-dt / HALO_FOLLOW_MS);
        haloShown += (haloGoal - haloShown) * k;
        if (fabsf(haloGoal - haloShown) < 0.0005f)
            haloShown = haloGoal;
    }
    if (haloShown != before)
        invalidateHaloRange(before, haloShown); // a sliver of a few pixels per tick
    if (haloLevelShown != haloLevelGoal) {
        const float t = reducedMotion ? 1.0f : (now - haloFadeStart) / static_cast<float>(MS_HALO_FADE);
        haloLevelShown = t >= 1.0f ? haloLevelGoal : haloLevelFrom + (haloLevelGoal - haloLevelFrom) * easeOut(t);
        if (haloLevelShown <= 0.0f && haloLevelGoal <= 0.0f)
            haloOn = false;
        changed = true;
    }
    if (haloBreathing && !reducedMotion && now - lastBreathTick >= HALO_BREATH_TICK_MS) {
        lastBreathTick = now;
        const float phase = (now % MS_STEAM_BREATHE) / static_cast<float>(MS_STEAM_BREATHE);
        const float breath = 0.62f + 0.38f * (0.5f + 0.5f * cosf(2.0f * static_cast<float>(M_PI) * phase));
        if (fabsf(breath - haloBreath) > 0.01f) {
            haloBreath = breath;
            changed = true;
        }
    } else if (!haloBreathing && haloBreath != 1.0f) {
        haloBreath = 1.0f;
        changed = true;
    }
    if (pulseStart != 0) {
        const float t = (now - pulseStart) / static_cast<float>(MS_COMPLETION);
        if (t >= 1.0f) {
            pulseStart = 0;
            haloPulse = 0.0f;
        } else {
            haloPulse = 0.9f * sinf(static_cast<float>(M_PI) * t);
        }
        changed = true;
    }
    if (changed)
        invalidateHalo();
    if (!reducedMotion && view == View::Water && waterRunning)
        lv_obj_invalidate(waterDrop);
    if (!reducedMotion && view == View::FlushRun)
        lv_obj_invalidate(flushSpray);
}

// ═════════════════════════════════════════════════════════════════════════════
// Icons and illustrations (supplied SVG geometry, drawn as round-capped strokes)
// ═════════════════════════════════════════════════════════════════════════════

static void drawPolyline(lv_draw_ctx_t *ctx, const lv_draw_line_dsc_t *dsc, const lv_point_t *pts, int count) {
    for (int i = 1; i < count; i++)
        lv_draw_line(ctx, dsc, &pts[i - 1], &pts[i]);
}

void PureAdaptiveUI::iconDrawCb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    const auto *info = static_cast<const IconInfo *>(lv_obj_get_user_data(obj));
    if (info == nullptr)
        return;
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    const float k = lv_area_get_width(&area) / 32.0f; // SVG grid
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = info->color;
    line.width = LV_MAX(static_cast<lv_coord_t>(lroundf(1.7f * k)), 2);
    line.round_start = line.round_end = 1;
    line.opa = lv_obj_get_style_opa_recursive(obj, LV_PART_MAIN); // follow page fades
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    lv_point_t pts[48];
    for (int l = 0; l < info->icon->count; l++) {
        const PaPolyline &poly = info->icon->lines[l];
        const int n = LV_MIN(poly.count, 48);
        for (int i = 0; i < n; i++)
            pts[i] = {static_cast<lv_coord_t>(lroundf(area.x1 + poly.xy[2 * i] / 10.0f * k)),
                      static_cast<lv_coord_t>(lroundf(area.y1 + poly.xy[2 * i + 1] / 10.0f * k))};
        if (n == 2 && abs(pts[0].x - pts[1].x) <= 1 && abs(pts[0].y - pts[1].y) <= 1) { // the info icon's dot
            lv_draw_rect_dsc_t dot;
            lv_draw_rect_dsc_init(&dot);
            dot.bg_color = info->color;
            dot.bg_opa = line.opa;
            dot.radius = LV_RADIUS_CIRCLE;
            const lv_coord_t h = line.width / 2;
            const lv_area_t d = {static_cast<lv_coord_t>(pts[0].x - h), static_cast<lv_coord_t>(pts[0].y - h),
                                 static_cast<lv_coord_t>(pts[0].x + h), static_cast<lv_coord_t>(pts[0].y + h)};
            lv_draw_rect(ctx, &dot, &d);
            continue;
        }
        drawPolyline(ctx, &line, pts, n);
    }
}

// Water drop from the supplied geometry: outline (2 px), 6 % fill, highlight.
void PureAdaptiveUI::dropDrawCb(lv_event_t *e) {
    auto *ui = static_cast<PureAdaptiveUI *>(lv_event_get_user_data(e));
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    const Palette &w = palette(Tone::Water);
    const lv_opa_t pageOpa = lv_obj_get_style_opa_recursive(lv_event_get_target(e), LV_PART_MAIN);
    const PaPolyline &drop = PA_DROP_LINES[0];
    const int n = LV_MIN(static_cast<int>(drop.count), 64);
    lv_point_t pts[64];
    for (int i = 0; i < n; i++)
        pts[i] = {ui->X(drop.xy[2 * i] / 10.0f), ui->Y(drop.xy[2 * i + 1] / 10.0f)};

    // Filled column by column: LVGL's polygon fill needs a mask per edge and has only 16 mask slots.
    lv_draw_rect_dsc_t fill;
    lv_draw_rect_dsc_init(&fill);
    fill.bg_color = w.main;
    fill.bg_opa = static_cast<lv_opa_t>(15 * pageOpa / 255); // .06
    lv_draw_rect_dsc_t wave;
    lv_draw_rect_dsc_init(&wave);
    wave.bg_color = w.main;
    wave.bg_opa = static_cast<lv_opa_t>(89 * pageOpa / 255); // .35
    // While running, a symbolic wave (crest y 132 ± 6.5, period 80) moves through the lower drop (2.5 s), never a level.
    const float phase = ui->reducedMotion ? 0.0f : (::millis() % MS_WATER_WAVE) / static_cast<float>(MS_WATER_WAVE);
    for (lv_coord_t x = ui->X(151); x <= ui->X(209); x++) {
        const float rx = 180.0f + (x - ui->centerX) / ui->scale;
        float top = 1e9f, bottom = -1.0f; // where this column crosses the outline
        for (int i = 1; i < n; i++) {
            const float ax = drop.xy[2 * (i - 1)] / 10.0f, ay = drop.xy[2 * (i - 1) + 1] / 10.0f;
            const float bx = drop.xy[2 * i] / 10.0f, by = drop.xy[2 * i + 1] / 10.0f;
            if ((rx >= ax && rx <= bx) || (rx >= bx && rx <= ax)) {
                const float t = fabsf(bx - ax) < 1e-3f ? 0.0f : (rx - ax) / (bx - ax);
                const float y = ay + (by - ay) * t;
                top = LV_MIN(top, y);
                bottom = LV_MAX(bottom, y);
            }
        }
        if (bottom < 0.0f || bottom - top < 1.0f)
            continue;
        const lv_area_t col = {x, ui->Y(top), x, ui->Y(bottom)};
        lv_draw_rect(ctx, &fill, &col);
        if (!ui->waterRunning)
            continue;
        const float crest = 132.0f + 6.5f * sinf(2.0f * static_cast<float>(M_PI) * ((rx - 120.0f) / 80.0f - phase));
        const float from = LV_MAX(crest, top);
        if (from >= bottom - 1.5f)
            continue;
        const lv_area_t waveCol = {x, ui->Y(from), x, static_cast<lv_coord_t>(ui->Y(bottom) - 2)};
        lv_draw_rect(ctx, &wave, &waveCol);
    }

    if (ui->nativeMasks) { // outline and highlight, supersampled (top-left 194,90 on the 480 px panel)
        drawMask(ctx, &pa_mask_drop, 194, 90, w.main, pageOpa);
        return;
    }
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = w.main;
    line.width = LV_MAX(ui->L(2), 2);
    line.round_start = line.round_end = 1;
    line.opa = pageOpa;
    drawPolyline(ctx, &line, pts, n);
    const PaPolyline &shineLine = PA_DROP_SHINE_LINES[0];
    lv_point_t shine[16];
    const int m = LV_MIN(static_cast<int>(shineLine.count), 16);
    for (int i = 0; i < m; i++)
        shine[i] = {ui->X(shineLine.xy[2 * i] / 10.0f), ui->Y(shineLine.xy[2 * i + 1] / 10.0f)};
    drawPolyline(ctx, &line, shine, m);
}

// Group head (two bars) and five spray strokes; while flushing, dashes travel down the strokes (1.1 s).
void PureAdaptiveUI::sprayDrawCb(lv_event_t *e) {
    auto *ui = static_cast<PureAdaptiveUI *>(lv_event_get_user_data(e));
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    const Palette &f = palette(Tone::Flush);
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = f.main;
    line.width = LV_MAX(ui->L(2.2f), 2);
    line.round_start = line.round_end = 1;
    line.opa = lv_obj_get_style_opa_recursive(lv_event_get_target(e), LV_PART_MAIN);
    const bool animate = ui->flushRunning && !ui->reducedMotion;
    if (ui->nativeMasks) { // supersampled head (with spray at rest); while flushing only the bars, dashes below
        drawMask(ctx, animate ? &pa_mask_flush_bars : &pa_mask_flush_head, 181, 106, f.main, line.opa);
        if (!animate)
            return;
    } else {
        const lv_point_t bars[4] = {
            {ui->X(140), ui->Y(85)}, {ui->X(220), ui->Y(85)}, {ui->X(149), ui->Y(94)}, {ui->X(211), ui->Y(94)}};
        lv_draw_line(ctx, &line, &bars[0], &bars[1]);
        lv_draw_line(ctx, &line, &bars[2], &bars[3]);
    }
    const float tops[5] = {163.2f, 171.6f, 180.0f, 188.4f, 196.8f};
    const float bottoms[5] = {156.0f, 168.0f, 180.0f, 192.0f, 204.0f};
    const float phase = animate ? (::millis() % MS_FLUSH_SPRAY) / static_cast<float>(MS_FLUSH_SPRAY) : 0.0f;
    for (int s = 0; s < 5; s++) {
        const float x0 = tops[s], y0 = 107.0f, x1 = bottoms[s], y1 = 142.0f;
        if (!animate) {
            const lv_point_t a = {ui->X(x0), ui->Y(y0)}, b = {ui->X(x1), ui->Y(y1)};
            lv_draw_line(ctx, &line, &a, &b);
            continue;
        }
        // Dash 6, gap 5 along the stroke, offset by the phase so the pattern flows downward.
        const float len = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
        const float period = 11.0f;
        for (float d = -period + phase * period; d < len; d += period) {
            const float a0 = LV_MAX(d, 0.0f), a1 = LV_MIN(d + 6.0f, len);
            if (a1 <= a0)
                continue;
            const lv_point_t a = {ui->X(x0 + (x1 - x0) * a0 / len), ui->Y(y0 + (y1 - y0) * a0 / len)};
            const lv_point_t b = {ui->X(x0 + (x1 - x0) * a1 / len), ui->Y(y0 + (y1 - y0) * a1 / len)};
            lv_draw_line(ctx, &line, &a, &b);
        }
    }
}

// ═════════════════════════════════════════════════════════════════════════════
// Interaction
// ═════════════════════════════════════════════════════════════════════════════

// While a page slides or fades, only its destination accepts taps, so a lifting finger cannot hit the old one.
bool PureAdaptiveUI::acceptsInput(lv_obj_t *target) const {
    lv_obj_t *page = target;
    while (page != nullptr && lv_obj_get_parent(page) != screen)
        page = lv_obj_get_parent(page);
    return page == nullptr || page == pageFor(view);
}

void PureAdaptiveUI::eventCb(lv_event_t *e) {
    auto *ui = static_cast<PureAdaptiveUI *>(lv_event_get_user_data(e));
    lv_obj_t *target = lv_event_get_current_target(e);
    const auto action = static_cast<Action>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(target)));
    const lv_event_code_t code = lv_event_get_code(e);
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_SHORT_CLICKED && code != LV_EVENT_LONG_PRESSED &&
        code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST)
        return;
    if (action == A_FLUSH_BUTTON)
        lv_obj_invalidate(target); // pressed tint is drawn by hand
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST)
        return;
    // Every running-process control lives on the destination page, so this never blocks Stop.
    if (!ui->acceptsInput(target))
        return;

    if (action == A_PRIMARY || action == A_FLUSH_BUTTON || action == A_WATER_ACTION) {
        if (code == LV_EVENT_PRESSED)
            ui->onPrimaryPressed();
        else if (code == LV_EVENT_SHORT_CLICKED)
            ui->onPrimaryClicked();
        else if (code == LV_EVENT_LONG_PRESSED)
            ui->onPrimaryLongPressed();
        return;
    }
    if (action == A_QS_FLUSH) {
        // Hold-to-flush runs while touched; a timed flush starts on a completed tap, so a stray swipe cannot start it.
        const bool hold = ui->controller->getSettings().getFlushDuration() == 0;
        if ((hold && code == LV_EVENT_PRESSED) || (!hold && code == LV_EVENT_SHORT_CLICKED))
            ui->startFlushHold();
        return;
    }
    // SHORT_CLICKED never follows a long press, so a held finger cannot trigger a tap action too.
    if (code != LV_EVENT_SHORT_CLICKED)
        return;
    const bool idle = !ui->controller->isActive();
    switch (action) {
    case A_TARGET:
        if (ui->view == View::Brew)
            ui->openEditor(EditTarget::Temperature, Page::Brew);
        break;
    case A_PROFILE:
        if (ui->view == View::Brew) {
            {
                std::lock_guard<std::mutex> guard(ui->profilesMutex);
                ui->browseIndex = 0; // the selected profile is always first
                ui->renderedBrowseIndex = -1;
            }
            ui->reloadProfiles();
            ui->page = Page::Profiles;
        }
        break;
    case A_LINK:
        if (ui->view == View::Info) {
            ui->switchDesign();
        } else if (ui->view == View::Confirm) {
            ui->controller->cancelBrewConfirm();
        } else if (ui->view == View::Editor && ui->profileDirty) {
            ui->controller->onProfileSave();
            ui->profileDirty = false;
        }
        break;
    case A_MINUS:
        ui->onAdjust(-1);
        break;
    case A_PLUS:
        ui->onAdjust(1);
        break;
    case A_HOME:
        ui->onHome();
        break;
    case A_WAKE:
        ui->onWake();
        break;
    case A_WATER_TARGET:
        if (idle && !ui->controller->getSystemInfo().capabilities.dualBoiler)
            ui->openEditor(EditTarget::WaterTemperature, Page::Water);
        break;
    case A_MENU_BREW:
        if (idle)
            ui->selectMode(Page::Brew);
        break;
    case A_MENU_STEAM:
        if (idle)
            ui->selectMode(Page::Steam);
        break;
    case A_MENU_WATER:
        if (idle)
            ui->selectMode(Page::Water);
        break;
    case A_MENU_FLUSH:
        if (idle)
            ui->selectMode(Page::Flush);
        break;
    case A_MENU_STANDBY:
        if (idle)
            ui->controller->activateStandby();
        break;
    case A_MENU_INFO:
        ui->page = Page::Info;
        break;
    case A_PROFILE_PREV:
        ui->browseProfile(-1);
        break;
    case A_PROFILE_NEXT:
        ui->browseProfile(1);
        break;
    case A_PROFILE_SELECT:
        ui->commitProfile();
        break;
    case A_QS_TEMPERATURE:
        ui->openEditor(EditTarget::Temperature, Page::QuickSettings);
        break;
    case A_QS_TARGET:
        ui->openEditor(EditTarget::BrewTarget, Page::QuickSettings);
        break;
    case A_QS_TARE:
        ui->tare();
        break;
    default:
        break;
    }
    ui->rerender = true;
}

void PureAdaptiveUI::gestureCb(lv_event_t *e) {
    auto *ui = static_cast<PureAdaptiveUI *>(lv_event_get_user_data(e));
    ui->onGesture(lv_indev_get_gesture_dir(lv_indev_get_act()));
}

void PureAdaptiveUI::onGesture(lv_dir_t dir) {
    bool handled = true;
    const bool horizontal = dir == LV_DIR_LEFT || dir == LV_DIR_RIGHT;
    switch (view) {
    case View::Complete:
        handled = dir == LV_DIR_TOP;
        if (handled)
            openMenu();
        break;
    case View::Brew:
        if (dir == LV_DIR_TOP)
            openMenu();
        else if (dir == LV_DIR_BOTTOM)
            page = Page::QuickSettings;
        else
            handled = false;
        break;
    case View::Steam:
    case View::Water:
    case View::FlushIdle:
        handled = dir == LV_DIR_TOP && !controller->isActive();
        if (handled)
            openMenu();
        break;
    case View::Menu:
        handled = dir == LV_DIR_BOTTOM;
        if (handled)
            page = menuReturnPage;
        break;
    case View::QuickSettings:
        handled = dir == LV_DIR_TOP;
        if (handled)
            page = Page::Brew;
        break;
    case View::Profiles:
        if (dir == LV_DIR_LEFT)
            browseProfile(1);
        else if (dir == LV_DIR_RIGHT)
            browseProfile(-1);
        else
            page = Page::Brew; // vertical: back without committing
        break;
    case View::Editor:
        handled = !horizontal;
        if (handled)
            page = editorParent;
        break;
    case View::Info:
        handled = dir == LV_DIR_BOTTOM;
        if (handled)
            page = Page::Menu;
        break;
    default:
        handled = false; // a running process has no gesture navigation
        break;
    }
    if (handled) {
        lv_indev_wait_release(lv_indev_get_act()); // the lifting finger must not also click what it ended on
        rerender = true;
    }
}

void PureAdaptiveUI::onPrimaryPressed() {
    pressedView = view;
    if (view == View::FlushIdle && controller->getSettings().getFlushDuration() == 0)
        startFlushHold();
}

void PureAdaptiveUI::onPrimaryClicked() {
    // A press that began on another view (e.g. Start flush that became Stop) must not act on the new one.
    if (pressedView != view)
        return;
    switch (view) {
    case View::Brew:
        controller->activate(); // original path, including the warning confirmation
        break;
    case View::Shot:
        controller->deactivate();
        break;
    case View::FlushRun:
        flushStoppedByUi = true;
        controller->deactivate();
        break;
    case View::FlushIdle:
        if (controller->getSettings().getFlushDuration() > 0)
            startFlushHold();
        break;
    case View::Grind:
        controller->deactivateGrind();
        break;
    case View::Complete:
        controller->deactivate();
        controller->clear();
        break;
    case View::Steam: {
        bool running;
        {
            std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
            Process *process = controller->getProcess();
            running = process != nullptr && process->isActive() && process->getType() == MODE_STEAM;
        }
        if (running)
            controller->deactivate();
        else if (controller->getSystemInfo().capabilities.dualBoiler)
            controller->toggleSteamHeater();
        else
            controller->activate(); // restart steam assist once steam is ready (as the web app can)
        break;
    }
    case View::Water:
        if (controller->getSystemInfo().capabilities.dualBoiler)
            controller->toggleWaterValve();
        else if (controller->isActive())
            controller->deactivate();
        else
            controller->activate();
        break;
    case View::Editor:
        page = editorParent;
        break;
    case View::Confirm:
        setBrewConfirmVisible(false);
        controller->activate(true);
        break;
    case View::Welcome:
        welcomeActive = false;
        page = Page::Brew;
        break;
    case View::Info:
        page = Page::Menu;
        break;
    default:
        break;
    }
    rerender = true;
}

// Long press on Brew flushes, as in the Stock UI; the shot is never started because SHORT_CLICKED is not sent.
void PureAdaptiveUI::onPrimaryLongPressed() {
    if (pressedView == View::Brew && view == View::Brew)
        startFlushHold();
}

void PureAdaptiveUI::startFlushHold() {
    if (controller->isActive())
        return;
    controller->onFlush();
    touchFlushHeld = true; // released in loop() once the finger lifts
    rerender = true;
}

void PureAdaptiveUI::onAdjust(int direction) {
    const bool dualBoiler = controller->getSystemInfo().capabilities.dualBoiler;
    switch (view) {
    case View::Steam: // action_on_steam_temp_raise/lower; never while steam assist runs
        if (controller->isActive())
            break;
        if (dualBoiler)
            direction > 0 ? controller->raiseSteamTemp() : controller->lowerSteamTemp();
        else
            direction > 0 ? controller->raiseTemp() : controller->lowerTemp();
        break;
    case View::Editor:
        if (editTarget == EditTarget::WaterTemperature) {
            if (!dualBoiler)
                direction > 0 ? controller->raiseTemp() : controller->lowerTemp();
            break;
        }
        profileDirty = true; // action_on_brew_temp_* / action_on_brew_time_*: temporary until saved
        if (editTarget == EditTarget::Temperature)
            direction > 0 ? controller->raiseTemp() : controller->lowerTemp();
        else
            direction > 0 ? controller->raiseBrewTarget() : controller->lowerBrewTarget();
        break;
    default:
        break;
    }
}

void PureAdaptiveUI::onHome() {
    switch (view) {
    case View::Brew:
    case View::Complete:
    case View::Steam:
    case View::Water:
    case View::FlushIdle:
        if (!controller->isActive())
            openMenu();
        break;
    case View::Menu:
        page = menuReturnPage;
        break;
    case View::Profiles:
    case View::QuickSettings:
        page = Page::Brew;
        break;
    case View::Editor:
        page = editorParent;
        break;
    case View::Info:
        page = Page::Menu;
        break;
    default:
        break;
    }
}

void PureAdaptiveUI::openMenu() {
    if (controller->isActive())
        return;
    if (page == Page::Brew || page == Page::Steam || page == Page::Water || page == Page::Flush)
        menuReturnPage = page;
    page = Page::Menu;
}

// UI only: the finished shot stays in the controller until the next start or Done clears it.
void PureAdaptiveUI::dismissShotSummary() {
    std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
    Process *process = controller->getLastProcess();
    if (process != nullptr && process->getType() == MODE_BREW)
        dismissedShot = static_cast<BrewProcess *>(process)->processStarted;
}

// The Stock menu actions (action_on_brew_screen, action_on_steam_screen, action_on_water_screen); only when idle.
void PureAdaptiveUI::selectMode(Page target) {
    dismissShotSummary();
    switch (target) {
    case Page::Steam:
        if (!controller->getSystemInfo().capabilities.dualBoiler)
            controller->setMode(MODE_STEAM);
        controller->deactivate();
        break;
    case Page::Water:
        controller->setMode(MODE_WATER);
        controller->deactivate();
        break;
    case Page::Brew:
    case Page::Flush:
    default:
        controller->deactivate();
        if (controller->getMode() != MODE_BREW)
            controller->setMode(MODE_BREW);
        break;
    }
    page = target;
    menuReturnPage = target;
    modeChosen = true;
    lastMode = controller->getMode();
}

// action_on_wakeup: only when connected, compatible and ready.
void PureAdaptiveUI::onWake() {
    if (!controller->getClientController()->isConnected() || controller->getSystemInfo().protocolMismatch ||
        !controller->isReady())
        return;
    controller->deactivate();
    controller->setMode(MODE_BREW);
    page = Page::Brew;
}

void PureAdaptiveUI::openEditor(EditTarget target, Page parent) {
    editTarget = target;
    editorParent = parent;
    page = Page::Editor;
}

void PureAdaptiveUI::browseProfile(int delta) {
    std::lock_guard<std::mutex> guard(profilesMutex);
    const int count = static_cast<int>(profiles.size());
    browseDirection = delta;
    browseIndex = LV_CLAMP(0, browseIndex + delta, LV_MAX(count - 1, 0));
}

// Browsing never changes the machine; only Select commits, through the Stock onProfileSelect path.
void PureAdaptiveUI::commitProfile() {
    String id;
    {
        std::lock_guard<std::mutex> guard(profilesMutex);
        if (browseIndex >= 0 && browseIndex < static_cast<int>(profiles.size()))
            id = profiles[browseIndex].id;
    }
    if (id.isEmpty())
        return;
    if (id != controller->getSettings().getSelectedProfile()) {
        if (!profileManager->selectProfile(id)) {
            reloadProfiles();
            return;
        }
        profileDirty = false;
    }
    page = Page::Brew;
}

// action_on_volumetric_hold: every scale path the Stock UI tares.
void PureAdaptiveUI::tare() {
    SmartDose.onTare(true);
    SmartDose.onTare(false);
    controller->getClientController()->tare();
    controller->getClientController()->tareHardwareScale();
    BLEScales.tare();
    tareShownUntil = ::millis() + TARE_FEEDBACK_MS;
}

// ═════════════════════════════════════════════════════════════════════════════
// Kinetic Accent: artwork background and decorative motion (a visual layer only; never reflects or drives state)
// ═════════════════════════════════════════════════════════════════════════════

// Back to front: artwork, sprite, halo, then the pages.
void PureAdaptiveUI::orderBackLayers() {
    lv_obj_move_background(haloObj);
    if (spriteImg != nullptr)
        lv_obj_move_background(spriteImg);
    if (bgImg != nullptr)
        lv_obj_move_background(bgImg);
}

int PureAdaptiveUI::backgroundFor(View v) const {
    switch (v) {
    case View::Standby:
    case View::Welcome:
    case View::Info:
    case View::Grind:
        return PA_BG_STANDBY;
    case View::Shot:
    case View::Complete:
        return PA_BG_BREW_ACTIVE;
    case View::Steam:
        return PA_BG_STEAM;
    case View::Water:
        return PA_BG_WATER;
    case View::FlushIdle:
    case View::FlushRun:
        return PA_BG_FLUSH;
    case View::Editor:
        return editTarget == EditTarget::WaterTemperature ? PA_BG_WATER : PA_BG_BREW_IDLE;
    case View::System:
    case View::Confirm:
        return -1; // faults and confirmations on plain black for contrast
    case View::Menu:
    case View::Profiles:
    case View::QuickSettings:
        return bgShown; // opaque overlays: keep what is underneath, no decode
    case View::Brew:
    default:
        return PA_BG_BREW_IDLE;
    }
}

static bool inflateImage(const PaCompressedImage &img, uint8_t *out) {
#ifdef GAGGIMATE_SIM
    uLongf length = img.pixelBytes;
    return uncompress(out, &length, img.data, img.size) == Z_OK && length == img.pixelBytes;
#else
    // ROM inflate straight into the PSRAM buffer; its ~11 KB state only lives for the call.
    auto *state =
        static_cast<tinfl_decompressor *>(heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (state == nullptr)
        state = static_cast<tinfl_decompressor *>(heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM));
    if (state == nullptr)
        return false;
    tinfl_init(state);
    size_t inBytes = img.size, outBytes = img.pixelBytes;
    const tinfl_status status = tinfl_decompress(state, img.data, &inBytes, out, out, &outBytes,
                                                 TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    heap_caps_free(state);
    return status == TINFL_STATUS_DONE && outBytes == img.pixelBytes;
#endif
}

void PureAdaptiveUI::bgOpaCb(void *obj, int32_t value) {
    lv_obj_set_style_img_opa(static_cast<lv_obj_t *>(obj), static_cast<lv_opa_t>(value), LV_PART_MAIN);
}

// Shows one artwork. Only one is ever decoded: the buffer is reused, so a change is a fade from black (or an
// immediate swap with reduced motion), never a crossfade between two images.
void PureAdaptiveUI::setBackground(int id) {
    if (bgImg == nullptr || id == bgShown)
        return;
    if (id < 0 || bgUnavailable) {
        bgShown = id;
        lv_anim_del(bgImg, bgOpaCb);
        setVisible(bgImg, false);
        return;
    }
    const PaCompressedImage &img = PA_KINETIC_BACKGROUNDS[id];
    if (bgPixels == nullptr) {
        bgPixels = static_cast<uint8_t *>(heap_caps_malloc(img.pixelBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (bgPixels == nullptr) {
            ESP_LOGE("PureAdaptiveUI", "Kinetic Accent: no PSRAM for the %u byte background; using static colours",
                     static_cast<unsigned>(img.pixelBytes));
            bgUnavailable = true;
            setBackground(-1);
            return;
        }
    }
    const unsigned long started = ::millis();
    const bool ok = inflateImage(img, bgPixels);
    const uint32_t took = ::millis() - started;
    if (!ok) {
        ESP_LOGE("PureAdaptiveUI", "Kinetic Accent: background %d failed to decode; using static colours", id);
        bgUnavailable = true;
        setBackground(-1);
        return;
    }
    bgDecodes++;
    bgDecodeMs = took;
    bgDecodeMaxMs = LV_MAX(bgDecodeMaxMs, took);
    ESP_LOGI("PureAdaptiveUI", "Kinetic Accent: background %d decoded in %u ms", id, static_cast<unsigned>(took));
    bgDsc.header.always_zero = 0;
    bgDsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    bgDsc.header.w = BG_SIZE;
    bgDsc.header.h = BG_SIZE;
    bgDsc.data_size = img.pixelBytes;
    bgDsc.data = bgPixels;
    lv_img_cache_invalidate_src(&bgDsc);
    lv_img_set_src(bgImg, &bgDsc);
    lv_obj_invalidate(bgImg);
    const bool fadeIn = !reducedMotion;
    bgShown = id;
    setVisible(bgImg, true);
    lv_anim_del(bgImg, bgOpaCb);
    if (!fadeIn) {
        lv_obj_set_style_img_opa(bgImg, LV_OPA_COVER, LV_PART_MAIN);
        return;
    }
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, bgImg);
    lv_anim_set_exec_cb(&a, bgOpaCb);
    lv_anim_set_values(&a, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_time(&a, MS_MODE);
    lv_anim_set_path_cb(&a, easeOutPath);
    lv_anim_start(&a);
}

void PureAdaptiveUI::updateKineticLayers() {
    setBackground(backgroundFor(view));

    // Decorative motion only while a mode actually runs, never idle, standby, dimmed, faulted or with reduced motion.
    int kind = -1;
    if (kineticAnimated && !reducedMotion && !bgUnavailable && controller->isActive()) {
        switch (view) {
        case View::Shot:
            kind = 0;
            break;
        case View::Steam:
            kind = 1;
            break;
        case View::Water:
            kind = 2;
            break;
        case View::FlushRun:
            kind = 3;
            break;
        default:
            break;
        }
    }
    if (kind == spriteKind)
        return;
    spriteKind = kind;
    if (kind < 0) {
        setVisible(spriteImg, false);
        return;
    }
    static const lv_img_dsc_t *const SPRITES[4] = {&pa_kinetic_overlay_brew, &pa_kinetic_overlay_steam, &pa_kinetic_overlay_water,
                                                   &pa_kinetic_overlay_flush};
    static const uint32_t *const TINTS[4] = {&pa_kinetic_overlay_brew_tint, &pa_kinetic_overlay_steam_tint,
                                             &pa_kinetic_overlay_water_tint, &pa_kinetic_overlay_flush_tint};
    lv_img_set_src(spriteImg, SPRITES[kind]);
    lv_obj_set_style_img_recolor(spriteImg, c565(*TINTS[kind]), LV_PART_MAIN);
    lv_obj_set_style_img_recolor_opa(spriteImg, LV_OPA_COVER, LV_PART_MAIN);
    spriteStart = ::millis();
    lastSpriteTick = 0;
    stepSprite(spriteStart);
    setVisible(spriteImg, true);
}

// MOTION.md: one small sprite per running mode, moved and faded natively at ~12 fps from the clock (phase survives
// telemetry ticks). Centres in reference units; offsets in panel pixels.
void PureAdaptiveUI::stepSprite(unsigned long now) {
    if (now - lastSpriteTick < SPRITE_TICK_MS && lastSpriteTick != 0)
        return;
    lastSpriteTick = now;
    static const uint32_t PERIOD_MS[4] = {4200, 3200, 2500, 1100};
    const float p = ((now - spriteStart) % PERIOD_MS[spriteKind]) / static_cast<float>(PERIOD_MS[spriteKind]);
    const float wave = sinf(2.0f * static_cast<float>(M_PI) * p);
    const float ends = sinf(static_cast<float>(M_PI) * p); // 0 at both loop ends, hides the jump
    // Centred behind the primary control of each screen, so the accent glows around it.
    float cx = 180.0f, cy = 274.0f, dx = 0.0f, dy = 0.0f, opa = 0.0f;
    switch (spriteKind) {
    case 0: // Brew active: lower third, under the Stop capsule (the streak would hide behind it), drift +-10 px, 30-65 %
        cy = 304.0f;
        dx = 10.0f * wave;
        opa = 0.30f + 0.35f * (0.5f - 0.5f * cosf(2.0f * static_cast<float>(M_PI) * p));
        break;
    case 1: // Steam assist: right of centre and lower, rising 24 px, 20-65 %
        cx = 208.0f;
        cy = 262.0f;
        dy = 12.0f - 24.0f * p;
        opa = 0.20f + 0.45f * ends;
        break;
    case 2: // Water running: lower third, opacity pulse 30-65 % (no scaling: a transformed image costs too much)
        cy = 276.0f;
        opa = 0.30f + 0.35f * (0.5f + 0.5f * wave);
        break;
    default: // Flush running: around the round button, vertical drift +-8 px, fading at the loop ends
        cy = 257.0f;
        dy = -8.0f + 16.0f * p;
        opa = 0.65f * ends;
        break;
    }
    const lv_img_dsc_t *src = static_cast<const lv_img_dsc_t *>(lv_img_get_src(spriteImg));
    const lv_coord_t x = X(cx) - src->header.w / 2 + static_cast<lv_coord_t>(lroundf(dx));
    const lv_coord_t y = Y(cy) - src->header.h / 2 + static_cast<lv_coord_t>(lroundf(dy));
    if (lv_obj_get_x(spriteImg) != x || lv_obj_get_y(spriteImg) != y)
        lv_obj_set_pos(spriteImg, x, y);
    const auto o = static_cast<lv_opa_t>(lroundf(LV_CLAMP(0.0f, opa, 1.0f) * 255.0f));
    if (lv_obj_get_style_img_opa(spriteImg, LV_PART_MAIN) != o)
        lv_obj_set_style_img_opa(spriteImg, o, LV_PART_MAIN);
}

// Info page: toggles Pure Adaptive <-> Kinetic Accent. The layout is chosen when the display starts, so the setting
// is saved and the display restarts, exactly like Save and Restart in the web settings; only while nothing runs.
void PureAdaptiveUI::switchDesign() {
    if (controller->isActive() || controller->isWaterValveActive())
        return;
    ::Settings &settings = controller->getSettings();
    settings.setDisplayLayout(kinetic ? DISPLAY_LAYOUT_PURE_ADAPTIVE : DISPLAY_LAYOUT_KINETIC_ACCENT);
    settings.save(true);
    setStatus(kinetic ? "Switching to Pure Adaptive" ELLIPSIS : "Switching to Kinetic Accent" ELLIPSIS,
              palette(Tone::Neutral).main);
    setVisible(pg.link, false);
    lv_refr_now(nullptr);
    delay(300);
    ESP.restart();
}

// ═════════════════════════════════════════════════════════════════════════════
// Diagnostics (GET /api/display/stats)
// ═════════════════════════════════════════════════════════════════════════════

void PureAdaptiveUI::monitorCb(lv_disp_drv_t *, uint32_t time, uint32_t px) {
    const uint32_t n = frameCount.fetch_add(1, std::memory_order_relaxed);
    frameMs[n % FRAME_RING].store(static_cast<uint16_t>(LV_MIN(time, 65535u)), std::memory_order_relaxed);
    framePxTotal.fetch_add(px, std::memory_order_relaxed);
    if (time > frameMsMax.load(std::memory_order_relaxed))
        frameMsMax.store(time, std::memory_order_relaxed);
    const uint32_t now = ::millis();
    if (now - secondStart >= 1000) {
        refreshesLastSecond.store(refreshesThisSecond, std::memory_order_relaxed);
        refreshesThisSecond = 0;
        secondStart = now;
    }
    refreshesThisSecond++;
}

String PureAdaptiveUI::diagnosticsJson() const {
    const uint32_t count = frameCount.load(std::memory_order_relaxed);
    const int n = static_cast<int>(LV_MIN(count, static_cast<uint32_t>(FRAME_RING)));
    uint16_t times[FRAME_RING];
    for (int i = 0; i < n; i++)
        times[i] = frameMs[i].load(std::memory_order_relaxed);
    std::sort(times, times + n);
    const unsigned median = n > 0 ? times[n / 2] : 0;
    const unsigned p95 = n > 0 ? times[LV_MIN(n - 1, (n * 95) / 100)] : 0;
    static const char *const BG_NAMES[PA_KINETIC_BACKGROUND_COUNT] = {"standby", "brew-idle", "brew-active",
                                                                      "steam",   "water",     "flush"};
    char buf[640];
    snprintf(buf, sizeof(buf),
             "{\"layout\":\"%s\",\"motion\":\"%s\",\"background\":\"%s\",\"backgroundUnavailable\":%s,"
             "\"backgroundBufferBytes\":%u,\"backgroundDecodes\":%u,\"backgroundDecodeMs\":%u,"
             "\"backgroundDecodeMaxMs\":%u,\"refreshes\":%u,\"refreshMsMedian\":%u,\"refreshMsP95\":%u,"
             "\"refreshMsMax\":%u,\"refreshesLastSecond\":%u,\"renderedPixels\":%u,\"sample\":%d}",
             kinetic ? "kinetic_accent" : "pure_adaptive",
             !kinetic          ? "n/a"
             : kineticAnimated ? "animated"
                               : "static",
             bgShown >= 0 && bgShown < PA_KINETIC_BACKGROUND_COUNT ? BG_NAMES[bgShown] : "none", bgUnavailable ? "true" : "false",
             bgPixels != nullptr ? BG_SIZE * BG_SIZE * 2u : 0u, static_cast<unsigned>(bgDecodes),
             static_cast<unsigned>(bgDecodeMs), static_cast<unsigned>(bgDecodeMaxMs), static_cast<unsigned>(count), median, p95,
             static_cast<unsigned>(frameMsMax.load(std::memory_order_relaxed)),
             static_cast<unsigned>(refreshesLastSecond.load(std::memory_order_relaxed)),
             static_cast<unsigned>(framePxTotal.load(std::memory_order_relaxed)), n);
    return String(buf);
}
