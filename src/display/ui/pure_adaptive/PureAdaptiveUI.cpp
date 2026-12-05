#include "PureAdaptiveUI.h"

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
#include <esp32-hal-psram.h>
#include <version.h>

LV_FONT_DECLARE(pa_font_16)
LV_FONT_DECLARE(pa_font_16b)
LV_FONT_DECLARE(pa_font_18)
LV_FONT_DECLARE(pa_font_20)
LV_FONT_DECLARE(pa_font_22)
LV_FONT_DECLARE(pa_font_22b)
LV_FONT_DECLARE(pa_font_26)
LV_FONT_DECLARE(pa_font_34)
LV_FONT_DECLARE(pa_font_40)
LV_FONT_DECLARE(pa_font_96)
LV_FONT_DECLARE(pa_font_120)

namespace {

// ── Design tokens (design-tokens.json) ────────────────────────────────────────
const lv_color_t C_BG = lv_color_hex(0x000000);
const lv_color_t C_PRIMARY = lv_color_hex(0xF5F5F7);
const lv_color_t C_SECONDARY = lv_color_hex(0x929298);
const lv_color_t C_SURFACE = lv_color_hex(0x1C1C1E);
const lv_color_t C_SURFACE_DIM = lv_color_hex(0x151518);
const lv_color_t C_DIVIDER = lv_color_hex(0x262629);
const lv_color_t C_READY = lv_color_hex(0x32D74B);
const lv_color_t C_HEATING = lv_color_hex(0xFF9F0A);
const lv_color_t C_LIVE = lv_color_hex(0x64D2FF);
const lv_color_t C_STOP = lv_color_hex(0xFF453A);
const lv_color_t C_INDICATOR = lv_color_hex(0x66666C);
const lv_color_t C_ROW_LABEL = lv_color_hex(0xD1D1D6);
const lv_color_t C_STANDBY_HEAD = lv_color_hex(0x636366);
const lv_color_t C_STANDBY_CLOCK = lv_color_hex(0xE5E5EA);
const lv_color_t C_STANDBY_DATE = lv_color_hex(0x77777C);
const lv_color_t C_STANDBY_ICON_BG = lv_color_hex(0x171719);
const lv_color_t C_GRID = lv_color_hex(0x29292D);
const lv_color_t C_TARGET_LINE = lv_color_hex(0x777777);
const lv_color_t C_CURVE_BASE = lv_color_hex(0x343438);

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
constexpr unsigned long SHOT_SAMPLE_MS = 250;
constexpr lv_coord_t CHART_SCALE = 1000;
constexpr int CURVE_POINTS = 24;
constexpr unsigned long TARE_FEEDBACK_MS = 4000;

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

enum FontId { F16, F16B, F18, F20, F22, F22B, F26, F34, F40, F96, F120, FONT_COUNT };
TabularFont tabularFonts[FONT_COUNT];
bool fontsReady = false;

void initFonts() {
    if (fontsReady)
        return;
    const lv_font_t *bases[FONT_COUNT] = {&pa_font_16, &pa_font_16b, &pa_font_18, &pa_font_20, &pa_font_22, &pa_font_22b,
                                          &pa_font_26, &pa_font_34,  &pa_font_40, &pa_font_96, &pa_font_120};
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

lv_coord_t scaleValue(float value, float range) {
    return static_cast<lv_coord_t>(LV_CLAMP(0, lroundf(value / range * CHART_SCALE), CHART_SCALE));
}

float easing(float t, TransitionType type) {
    if (t <= 0.0f)
        return 0.0f;
    if (t >= 1.0f)
        return 1.0f;
    switch (type) {
    case TransitionType::LINEAR:
        return t;
    case TransitionType::EASE_IN:
        return t * t;
    case TransitionType::EASE_OUT:
        return 1.0f - (1.0f - t) * (1.0f - t);
    case TransitionType::EASE_IN_OUT:
        return t < 0.5f ? 2.0f * t * t : 1.0f - 2.0f * (1.0f - t) * (1.0f - t);
    default:
        return 1.0f;
    }
}

// The controlled pump value over time, simulated like the Stock profile preview (pro profiles only).
std::vector<lv_point_t> simulateProfileCurve(const Profile &profile) {
    std::vector<lv_point_t> points;
    const float total = profile.getTotalDuration();
    if (profile.type != "pro" || profile.phases.empty() || total <= 0.0f)
        return points;
    float values[CURVE_POINTS] = {};
    int out = 0;
    float maxValue = 1.0f;
    size_t phaseIndex = 0;
    float time = 0.0f, phaseTime = 0.0f;
    float currentPressure = 0.0f, currentFlow = 0.0f, startPressure = 0.0f, startFlow = 0.0f;
    float effectivePressure = profile.phases[0].pumpAdvanced.pressure;
    float effectiveFlow = profile.phases[0].pumpAdvanced.flow;
    constexpr float STEP = 0.1f;
    while (phaseIndex < profile.phases.size() && out < CURVE_POINTS) {
        const Phase &phase = profile.phases[phaseIndex];
        const bool simple = phase.pumpIsSimple;
        const bool isPressure = !simple && phase.pumpAdvanced.target == PumpTarget::PUMP_TARGET_PRESSURE;
        const float transition = phase.transition.duration > 0.0f ? phase.transition.duration : phase.duration;
        const float alpha = transition > 0.0f ? easing(phaseTime / transition, phase.transition.type) : 1.0f;
        currentFlow =
            !simple && !isPressure ? startFlow + (effectiveFlow - startFlow) * alpha : (simple ? 0.0f : phase.pumpAdvanced.flow);
        currentPressure = isPressure ? startPressure + (effectivePressure - startPressure) * alpha
                                     : (simple ? 0.0f : phase.pumpAdvanced.pressure);
        while (out < CURVE_POINTS && time >= total * out / (CURVE_POINTS - 1)) {
            values[out] = LV_MAX(isPressure ? currentPressure : currentFlow, 0.0f);
            maxValue = LV_MAX(maxValue, values[out]);
            out++;
        }
        time += STEP;
        phaseTime += STEP;
        if (phaseTime >= phase.duration) {
            phaseTime = 0.0f;
            if (++phaseIndex < profile.phases.size()) {
                startFlow = currentFlow;
                startPressure = currentPressure;
                const PumpAdvanced &next = profile.phases[phaseIndex].pumpAdvanced;
                effectiveFlow = next.flow == -1 ? currentFlow : next.flow;
                effectivePressure = next.pressure == -1 ? currentPressure : next.pressure;
            }
        }
    }
    // Reference card: 148 x 29 px area above the baseline at y 230.
    for (int i = 0; i < out; i++) {
        const lv_coord_t x = static_cast<lv_coord_t>(lroundf(148.0f * i / (CURVE_POINTS - 1)));
        const lv_coord_t y = static_cast<lv_coord_t>(lroundf(29.0f - values[i] / (maxValue * 1.1f) * 29.0f));
        points.push_back({x, y});
    }
    return points;
}

// Every standard view starts from "nothing optional visible"; setVisible only touches flags that change.
struct Wanted {
    bool target, targetHit, divider, progress, context, contextHit, detail, adjust, columns, rightColumn, compact, chart, action,
        link, home;
};
Wanted wanted;
bool columnsCentered = false;

// ── Actions bound to widgets (stored in the widget's user data) ───────────────
enum Action : intptr_t {
    A_NONE,
    A_PRIMARY,
    A_TARGET,
    A_CONTEXT,
    A_LINK,
    A_MINUS,
    A_PLUS,
    A_HOME,
    A_WAKE,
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

enum Icon : intptr_t { ICON_CUP = 1, ICON_STEAM, ICON_DROP, ICON_SHOWER, ICON_POWER, ICON_POWER_STANDBY, ICON_INFO };

} // namespace

// ═════════════════════════════════════════════════════════════════════════════
// Lifecycle
// ═════════════════════════════════════════════════════════════════════════════

PureAdaptiveUI::PureAdaptiveUI(Controller *controller, Driver *driver, PluginManager *pluginManager)
    : controller(controller), panelDriver(driver), pluginManager(pluginManager) {
    initFonts();
    const lv_coord_t width = lv_disp_get_hor_res(nullptr);
    const lv_coord_t height = lv_disp_get_ver_res(nullptr);
    centerX = width / 2;
    centerY = height / 2;
    scale = static_cast<float>(LV_MIN(width, height)) / 360.0f;
    welcomeActive = !controller->getSettings().isSetupDone();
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

    shotHistory = static_cast<ShotSample *>(ps_malloc(HISTORY_POINTS * sizeof(ShotSample)));
    initialized = true;
    xTaskCreatePinnedToCore(loopTask, "PureUI::loop", configMINIMAL_STACK_SIZE * 6, this, 1, &taskHandle, 1);
    xTaskCreatePinnedToCore(profileLoopTask, "PureUI::prof", configMINIMAL_STACK_SIZE * 6, this, 1, &profileTaskHandle, 0);
}

void PureAdaptiveUI::loopTask(void *arg) {
    auto *ui = static_cast<PureAdaptiveUI *>(arg);
    while (true) {
        ui->loop();
        vTaskDelay(25 / portTICK_PERIOD_MS);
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
    sampleShot();

    const unsigned long now = ::millis();
    const unsigned long interval = controller->isActive()  ? RENDER_RUNNING_MS
                                   : view == View::Standby ? RENDER_STANDBY_MS
                                                           : RENDER_IDLE_MS;
    if (rerender || now - lastRender >= interval) {
        rerender = false;
        lastRender = now;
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
        card.curve = simulateProfileCurve(profile);
        cards.emplace_back(std::move(card));
    }
    std::lock_guard<std::mutex> guard(profilesMutex);
    profiles = std::move(cards);
    profilesGeneration++;
    rerender = true;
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

// ═════════════════════════════════════════════════════════════════════════════
// Building
// ═════════════════════════════════════════════════════════════════════════════

lv_obj_t *PureAdaptiveUI::makePage() {
    lv_obj_t *page = lv_obj_create(screen);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(page, LV_OBJ_FLAG_HIDDEN);
    return page;
}

lv_obj_t *PureAdaptiveUI::makeLabel(lv_obj_t *parent, const lv_font_t *f, lv_color_t color) {
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, f, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, color, LV_PART_MAIN);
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

lv_obj_t *PureAdaptiveUI::makePill(lv_obj_t *parent, float x, float y, float w, float h, float r, lv_color_t bg) {
    lv_obj_t *pill = makeHit(parent, x, y, w, h);
    lv_obj_set_style_radius(pill, L(r), LV_PART_MAIN);
    lv_obj_set_style_bg_color(pill, bg, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(pill, LV_OPA_70, LV_PART_MAIN | LV_STATE_PRESSED);
    return pill;
}

lv_obj_t *PureAdaptiveUI::makeHomeIndicator(lv_obj_t *parent) {
    // Starts below the secondary link (y 294-320) that shares this area on the shot views.
    lv_obj_t *hit = makeHit(parent, 120, 321, 120, 26);
    lv_obj_set_user_data(hit, reinterpret_cast<void *>(A_HOME));
    lv_obj_t *bar = lv_obj_create(hit);
    lv_obj_remove_style_all(bar);
    lv_obj_set_pos(bar, X(157) - X(120), Y(326) - Y(321));
    lv_obj_set_size(bar, L(46), LV_MAX(L(4), 4));
    lv_obj_set_style_radius(bar, L(2), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, C_INDICATOR, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    return hit;
}

static lv_obj_t *makeIcon(lv_obj_t *parent, Icon icon, lv_coord_t cx, lv_coord_t cy, lv_coord_t size, lv_event_cb_t drawCb) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_size(obj, size, size);
    lv_obj_set_pos(obj, cx - size / 2, cy - size / 2);
    lv_obj_set_user_data(obj, reinterpret_cast<void *>(icon));
    lv_obj_add_event_cb(obj, drawCb, LV_EVENT_DRAW_MAIN, nullptr);
    return obj;
}

void PureAdaptiveUI::buildUi() {
    screen = lv_obj_create(nullptr);
    lv_obj_remove_style_all(screen);
    lv_obj_set_style_bg_color(screen, C_BG, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    // Clickable so a swipe that starts on empty space still has an object to report the gesture to.
    lv_obj_add_flag(screen, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_USER_1);
    lv_obj_add_event_cb(screen, gestureCb, LV_EVENT_GESTURE, this);

    buildStdPage();
    buildStandby();
    buildMenu();
    buildProfiles();
    buildQuickSettings();
    prepareTree(screen);
}

void PureAdaptiveUI::buildStdPage() {
    StdPage &p = pg;
    p.root = makePage();

    p.heading = makeLabel(p.root, font(F16B), C_SECONDARY);
    lv_obj_set_style_text_letter_space(p.heading, L(2), LV_PART_MAIN);
    placeText(p.heading, 180, 51, 240, LV_TEXT_ALIGN_CENTER);
    p.status = makeLabel(p.root, font(F18), C_SECONDARY);
    placeText(p.status, 180, 80, 250, LV_TEXT_ALIGN_CENTER);

    p.hero = makeLabel(p.root, font(F96), C_PRIMARY);
    lv_label_set_long_mode(p.hero, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(p.hero, LV_SIZE_CONTENT);
    lv_obj_set_style_text_letter_space(p.hero, -L(4), LV_PART_MAIN);
    p.heroUnit = makeLabel(p.root, font(F40), C_PRIMARY);
    lv_label_set_long_mode(p.heroUnit, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(p.heroUnit, LV_SIZE_CONTENT);

    p.target = makeLabel(p.root, font(F20), C_SECONDARY);
    placeText(p.target, 180, 177, 260, LV_TEXT_ALIGN_CENTER);
    p.targetHit = makeHit(p.root, 90, 158, 180, 30);
    lv_obj_set_user_data(p.targetHit, reinterpret_cast<void *>(A_TARGET));

    p.divider = lv_obj_create(p.root);
    lv_obj_remove_style_all(p.divider);
    lv_obj_set_pos(p.divider, X(87), Y(192));
    lv_obj_set_size(p.divider, L(186), 1);
    lv_obj_set_style_bg_color(p.divider, C_DIVIDER, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p.divider, LV_OPA_COVER, LV_PART_MAIN);

    p.progressTrack = lv_obj_create(p.root);
    lv_obj_remove_style_all(p.progressTrack);
    lv_obj_set_pos(p.progressTrack, X(105), Y(189));
    lv_obj_set_size(p.progressTrack, L(150), L(4));
    lv_obj_set_style_radius(p.progressTrack, L(2), LV_PART_MAIN);
    lv_obj_set_style_bg_color(p.progressTrack, C_DIVIDER, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p.progressTrack, LV_OPA_COVER, LV_PART_MAIN);
    p.progressFill = lv_obj_create(p.progressTrack);
    lv_obj_remove_style_all(p.progressFill);
    lv_obj_set_size(p.progressFill, 0, L(4));
    lv_obj_set_style_radius(p.progressFill, L(2), LV_PART_MAIN);
    lv_obj_set_style_bg_color(p.progressFill, C_READY, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p.progressFill, LV_OPA_COVER, LV_PART_MAIN);

    p.context = makeLabel(p.root, font(F22), C_PRIMARY);
    placeText(p.context, 180, 215, 230, LV_TEXT_ALIGN_CENTER);
    p.contextHit = makeHit(p.root, 72, 196, 216, 29);
    lv_obj_set_user_data(p.contextHit, reinterpret_cast<void *>(A_CONTEXT));
    p.detail = makeLabel(p.root, font(F16), C_SECONDARY);
    placeText(p.detail, 180, 235, 230, LV_TEXT_ALIGN_CENTER);

    // −/+ adjust row (Steam, Water, editors)
    p.minus = makePill(p.root, 93, 201, 38, 38, 19, C_SURFACE);
    lv_obj_set_user_data(p.minus, reinterpret_cast<void *>(A_MINUS));
    lv_obj_t *minusLabel = makeLabel(p.minus, font(F34), C_PRIMARY);
    lv_label_set_text(minusLabel, MINUS_SIGN);
    lv_obj_center(minusLabel);
    p.plus = makePill(p.root, 229, 201, 38, 38, 19, C_SURFACE);
    lv_obj_set_user_data(p.plus, reinterpret_cast<void *>(A_PLUS));
    lv_obj_t *plusLabel = makeLabel(p.plus, font(F34), C_PRIMARY);
    lv_label_set_text(plusLabel, "+");
    lv_obj_center(plusLabel);
    p.adjustLabel = makeLabel(p.root, font(F16), C_SECONDARY);
    placeText(p.adjustLabel, 180, 225, 90, LV_TEXT_ALIGN_CENTER);

    // Two metric columns (active shot, complete) — or one centred column (flush, no pressure sensor)
    p.leftValue = makeLabel(p.root, font(F26), C_PRIMARY);
    p.leftLabel = makeLabel(p.root, font(F16), C_SECONDARY);
    p.rightValue = makeLabel(p.root, font(F26), C_PRIMARY);
    p.rightLabel = makeLabel(p.root, font(F16), C_SECONDARY);
    placeText(p.rightValue, 247, 221, 120, LV_TEXT_ALIGN_CENTER);
    placeText(p.rightLabel, 247, 238, 120, LV_TEXT_ALIGN_CENTER);

    // Chart view: compact time / weight above the live chart
    p.compactLeft = makeLabel(p.root, font(F34), C_PRIMARY);
    placeText(p.compactLeft, 119, 111, 120, LV_TEXT_ALIGN_CENTER);
    p.compactRight = makeLabel(p.root, font(F34), C_READY);
    placeText(p.compactRight, 241, 111, 120, LV_TEXT_ALIGN_CENTER);
    setupShotChart(p.root);

    p.action = makePill(p.root, 101, 250, 158, 42, 21, C_PRIMARY);
    lv_obj_set_user_data(p.action, reinterpret_cast<void *>(A_PRIMARY));
    lv_obj_set_ext_click_area(p.action, L(6));
    p.actionLabel = makeLabel(p.action, font(F22B), C_BG);
    lv_label_set_long_mode(p.actionLabel, LV_LABEL_LONG_CLIP);
    lv_obj_center(p.actionLabel);

    p.link = makeLabel(p.root, font(F16), C_SECONDARY);
    placeText(p.link, 180, 310, 136, LV_TEXT_ALIGN_CENTER);
    p.linkHit = makeHit(p.root, 112, 294, 136, 26);
    lv_obj_set_user_data(p.linkHit, reinterpret_cast<void *>(A_LINK));

    p.homeHit = makeHomeIndicator(p.root);
}

void PureAdaptiveUI::setupShotChart(lv_obj_t *parent) {
    lv_obj_t *chart = lv_chart_create(parent);
    pg.chart = chart;
    lv_obj_set_pos(chart, X(84), Y(126));
    lv_obj_set_size(chart, L(192), L(62));
    lv_obj_set_style_bg_opa(chart, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(chart, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(chart, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(chart, 0, LV_PART_MAIN);
    lv_obj_set_style_line_color(chart, C_GRID, LV_PART_MAIN);
    lv_obj_set_style_line_width(chart, 1, LV_PART_MAIN);
    lv_obj_set_style_line_dash_width(chart, L(3), LV_PART_MAIN);
    lv_obj_set_style_line_dash_gap(chart, L(4), LV_PART_MAIN);
    lv_obj_set_style_line_width(chart, L(3), LV_PART_ITEMS);
    lv_obj_set_style_size(chart, 0, LV_PART_INDICATOR);
    lv_chart_set_type(chart, LV_CHART_TYPE_LINE);
    lv_chart_set_div_line_count(chart, 3, 0);
    lv_chart_set_point_count(chart, CHART_POINTS);
    lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, 0, CHART_SCALE);
    lv_chart_set_update_mode(chart, LV_CHART_UPDATE_MODE_SHIFT);
    seriesTarget = lv_chart_add_series(chart, C_TARGET_LINE, LV_CHART_AXIS_PRIMARY_Y);
    seriesWeight = lv_chart_add_series(chart, C_READY, LV_CHART_AXIS_PRIMARY_Y);
    seriesPressure = lv_chart_add_series(chart, C_LIVE, LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_ext_y_array(chart, seriesTarget, pointsTarget);
    lv_chart_set_ext_y_array(chart, seriesWeight, pointsWeight);
    lv_chart_set_ext_y_array(chart, seriesPressure, pointsPressure);
    for (int i = 0; i < CHART_POINTS; i++)
        pointsTarget[i] = pointsWeight[i] = pointsPressure[i] = LV_CHART_POINT_NONE;
    lv_obj_add_event_cb(chart, chartDrawCb, LV_EVENT_DRAW_PART_BEGIN, this);
}

void PureAdaptiveUI::buildStandby() {
    standbyPage = makePage();
    lv_obj_add_flag(standbyPage, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_USER_1);
    lv_obj_set_user_data(standbyPage, reinterpret_cast<void *>(A_WAKE));
    lv_obj_add_event_cb(standbyPage, eventCb, LV_EVENT_ALL, this);

    lv_obj_t *heading = makeLabel(standbyPage, font(F16), C_STANDBY_HEAD);
    lv_obj_set_style_text_letter_space(heading, L(2.5f), LV_PART_MAIN);
    lv_label_set_text(heading, "STANDBY");
    placeText(heading, 180, 89, 200, LV_TEXT_ALIGN_CENTER);
    standbyClock = makeLabel(standbyPage, font(F120), C_STANDBY_CLOCK);
    lv_label_set_long_mode(standbyClock, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_letter_space(standbyClock, -L(5), LV_PART_MAIN);
    placeText(standbyClock, 180, 187, 300, LV_TEXT_ALIGN_CENTER);
    standbyDate = makeLabel(standbyPage, font(F20), C_STANDBY_DATE);
    placeText(standbyDate, 180, 220, 280, LV_TEXT_ALIGN_CENTER);

    lv_obj_t *iconBg = lv_obj_create(standbyPage);
    lv_obj_remove_style_all(iconBg);
    lv_obj_set_pos(iconBg, X(160), Y(264));
    lv_obj_set_size(iconBg, L(40), L(40));
    lv_obj_set_style_radius(iconBg, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(iconBg, C_STANDBY_ICON_BG, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(iconBg, LV_OPA_COVER, LV_PART_MAIN);
    makeIcon(standbyPage, ICON_POWER_STANDBY, X(180), Y(284), L(40), iconDrawCb);
}

void PureAdaptiveUI::buildMenu() {
    menuPage = makePage();
    lv_obj_t *heading = makeLabel(menuPage, font(F16B), C_SECONDARY);
    lv_obj_set_style_text_letter_space(heading, L(2), LV_PART_MAIN);
    lv_label_set_text(heading, "MODES");
    placeText(heading, 180, 55, 200, LV_TEXT_ALIGN_CENTER);

    struct Card {
        float x, y;
        const char *label;
        Icon icon;
        Action action;
    };
    const Card cards[4] = {{75, 77, "Brew", ICON_CUP, A_MENU_BREW},
                           {187, 77, "Steam", ICON_STEAM, A_MENU_STEAM},
                           {75, 183, "Water", ICON_DROP, A_MENU_WATER},
                           {187, 183, "Flush", ICON_SHOWER, A_MENU_FLUSH}};
    for (int i = 0; i < 4; i++) {
        const Card &c = cards[i];
        lv_obj_t *card = makePill(menuPage, c.x, c.y, 98, 95, 25, C_SURFACE);
        lv_obj_set_user_data(card, reinterpret_cast<void *>(c.action));
        menuCards[i] = card;
        makeIcon(card, c.icon, L(49), L(43), L(56), iconDrawCb);
        lv_obj_t *label = makeLabel(card, font(F20), C_PRIMARY);
        lv_label_set_text(label, c.label);
        const lv_font_t *f = font(F20);
        lv_obj_set_width(label, L(98));
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_pos(label, 0, L(77) - (f->line_height - f->base_line));
    }

    menuStandby = makeHit(menuPage, 150, 288, 60, 28);
    lv_obj_set_user_data(menuStandby, reinterpret_cast<void *>(A_MENU_STANDBY));
    makeIcon(menuStandby, ICON_POWER, L(30), L(15), L(28), iconDrawCb);
    // Secondary entry to network/version info (the Stock info screen); Grind stays in the Stock layout.
    menuInfo = makeHit(menuPage, 220, 288, 36, 28);
    lv_obj_set_user_data(menuInfo, reinterpret_cast<void *>(A_MENU_INFO));
    makeIcon(menuInfo, ICON_INFO, L(18), L(15), L(28), iconDrawCb);
    makeHomeIndicator(menuPage);
}

void PureAdaptiveUI::buildProfiles() {
    profilesPage = makePage();
    lv_obj_t *heading = makeLabel(profilesPage, font(F16B), C_SECONDARY);
    lv_obj_set_style_text_letter_space(heading, L(2), LV_PART_MAIN);
    lv_label_set_text(heading, "PROFILES");
    placeText(heading, 180, 57, 200, LV_TEXT_ALIGN_CENTER);

    auto card = [this](float x, float y, float w, float h, float r, lv_color_t color) {
        lv_obj_t *obj = lv_obj_create(profilesPage);
        lv_obj_remove_style_all(obj);
        lv_obj_set_pos(obj, X(x), Y(y));
        lv_obj_set_size(obj, L(w), L(h));
        lv_obj_set_style_radius(obj, L(r), LV_PART_MAIN);
        lv_obj_set_style_bg_color(obj, color, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        return obj;
    };
    profileSideLeft = card(-126, 98, 202, 145, 27, C_SURFACE_DIM);
    profileSideRight = card(284, 98, 202, 145, 27, C_SURFACE_DIM);
    card(84, 88, 192, 166, 28, C_SURFACE);

    profileTag = makeLabel(profilesPage, font(F16), C_SECONDARY);
    placeText(profileTag, 180, 114, 180, LV_TEXT_ALIGN_CENTER);
    profileName = makeLabel(profilesPage, font(F26), C_PRIMARY);
    lv_label_set_long_mode(profileName, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_line_space(profileName, L(20) - font(F26)->line_height, LV_PART_MAIN);
    placeText(profileName, 180, 143, 172, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_height(profileName, font(F26)->line_height + L(20));
    profileMeta = makeLabel(profilesPage, font(F16), C_SECONDARY);
    placeText(profileMeta, 180, 187, 180, LV_TEXT_ALIGN_CENTER);

    lv_obj_t *base = lv_obj_create(profilesPage);
    lv_obj_remove_style_all(base);
    lv_obj_set_pos(base, X(106), Y(230));
    lv_obj_set_size(base, L(148), 1);
    lv_obj_set_style_bg_color(base, C_CURVE_BASE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(base, LV_OPA_COVER, LV_PART_MAIN);
    profileCurve = lv_line_create(profilesPage);
    lv_obj_set_pos(profileCurve, X(106), Y(201));
    lv_obj_set_size(profileCurve, L(150), L(31));
    lv_obj_set_style_line_color(profileCurve, C_LIVE, LV_PART_MAIN);
    lv_obj_set_style_line_width(profileCurve, L(2.8f), LV_PART_MAIN);
    lv_obj_set_style_line_rounded(profileCurve, true, LV_PART_MAIN);

    profileDots = makeLabel(profilesPage, font(F20), C_SECONDARY);
    lv_label_set_recolor(profileDots, true);
    lv_obj_set_style_text_letter_space(profileDots, L(4), LV_PART_MAIN);
    placeText(profileDots, 180, 275, 200, LV_TEXT_ALIGN_CENTER);

    profileSelect = makePill(profilesPage, 105, 285, 150, 36, 18, C_PRIMARY);
    lv_obj_set_user_data(profileSelect, reinterpret_cast<void *>(A_PROFILE_SELECT));
    profileSelectLabel = makeLabel(profileSelect, font(F20), C_BG);
    lv_obj_center(profileSelectLabel);

    profilePrev = makeHit(profilesPage, 22, 140, 50, 60);
    lv_obj_set_user_data(profilePrev, reinterpret_cast<void *>(A_PROFILE_PREV));
    lv_obj_t *prev = makeLabel(profilePrev, font(F34), C_SECONDARY);
    lv_label_set_text(prev, CHEVRON_L);
    lv_obj_center(prev);
    profileNext = makeHit(profilesPage, 288, 140, 50, 60);
    lv_obj_set_user_data(profileNext, reinterpret_cast<void *>(A_PROFILE_NEXT));
    lv_obj_t *next = makeLabel(profileNext, font(F34), C_SECONDARY);
    lv_label_set_text(next, CHEVRON_R);
    lv_obj_center(next);
    makeHomeIndicator(profilesPage);
}

void PureAdaptiveUI::buildQuickSettings() {
    qsPage = makePage();
    lv_obj_t *heading = makeLabel(qsPage, font(F16B), C_SECONDARY);
    lv_obj_set_style_text_letter_space(heading, L(1.5f), LV_PART_MAIN);
    lv_label_set_text(heading, "QUICK SETTINGS");
    placeText(heading, 180, 55, 240, LV_TEXT_ALIGN_CENTER);

    const Action actions[3] = {A_QS_TEMPERATURE, A_QS_TARGET, A_NONE};
    for (int i = 0; i < 3; i++) {
        const float y = 79 + 60 * i;
        qsRows[i] = makePill(qsPage, 69, y, 222, 52, 19, C_SURFACE);
        lv_obj_set_user_data(qsRows[i], reinterpret_cast<void *>(actions[i]));
        qsLabels[i] = makeLabel(qsPage, font(F18), C_ROW_LABEL);
        placeText(qsLabels[i], 85, y + 31, 120, LV_TEXT_ALIGN_LEFT);
        qsValues[i] = makeLabel(qsPage, font(F20), C_PRIMARY);
        placeText(qsValues[i], 275, y + 31, 110, LV_TEXT_ALIGN_RIGHT);
    }
    lv_obj_clear_flag(qsRows[2], LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_USER_1); // follows profile and scale; display only

    qsFlush = makePill(qsPage, 77, 263, 97, 45, 22, C_SURFACE);
    lv_obj_set_user_data(qsFlush, reinterpret_cast<void *>(A_QS_FLUSH));
    lv_obj_t *flushLabel = makeLabel(qsFlush, font(F20), C_LIVE);
    lv_label_set_text(flushLabel, "Flush");
    lv_obj_center(flushLabel);
    qsTare = makePill(qsPage, 185, 263, 97, 45, 22, C_SURFACE);
    lv_obj_set_user_data(qsTare, reinterpret_cast<void *>(A_QS_TARE));
    qsTareLabel = makeLabel(qsTare, font(F20), C_PRIMARY);
    lv_label_set_text(qsTareLabel, "Tare");
    lv_obj_center(qsTareLabel);
    makeHomeIndicator(qsPage);
}

// ═════════════════════════════════════════════════════════════════════════════
// View selection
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
        if (mode == MODE_STANDBY)
            dismissShotSummary();
        const bool dualBoiler = controller->getSystemInfo().capabilities.dualBoiler;
        if (mode == MODE_STEAM)
            page = Page::Steam;
        else if (mode == MODE_WATER)
            page = Page::Water;
        else if (mode == MODE_BREW &&
                 ((lastMode == MODE_STANDBY) || (!dualBoiler && (page == Page::Steam || page == Page::Water))))
            page = Page::Brew;
        if (lastMode == MODE_STANDBY && mode != MODE_STANDBY)
            chartVisible = false;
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

void PureAdaptiveUI::showView(View next) {
    const bool stdView = next != View::Standby && next != View::Menu && next != View::Profiles && next != View::QuickSettings;
    setVisible(pg.root, stdView);
    setVisible(standbyPage, next == View::Standby);
    setVisible(menuPage, next == View::Menu);
    setVisible(profilesPage, next == View::Profiles);
    setVisible(qsPage, next == View::QuickSettings);
    if (next == view)
        return;
    if (next != View::Shot && next != View::Complete)
        chartVisible = false;
    updateStandbyBrightness(next == View::Standby);
    view = next;
}

void PureAdaptiveUI::updateStandbyBrightness(bool inStandby) {
    const ::Settings &settings = controller->getSettings();
    if (inStandby && view != View::Standby) {
        standbyEnterTime = ::millis();
        standbyDimmed = false;
    } else if (!inStandby && view == View::Standby) {
        standbyDimmed = false;
        setBrightness(settings.getMainBrightness());
    }
}

void PureAdaptiveUI::render() {
    const View next = computeView();
    showView(next);
    switch (view) {
    case View::Standby:
        renderStandby();
        return;
    case View::Menu:
        renderMenu();
        return;
    case View::Profiles:
        renderProfiles();
        return;
    case View::QuickSettings:
        renderQuickSettings();
        return;
    default:
        break;
    }
    resetStdPage();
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
    case View::FlushIdle:
        renderFlush(false);
        break;
    case View::FlushRun:
        renderFlush(true);
        break;
    case View::Steam:
        renderSteam();
        break;
    case View::Water:
        renderWater();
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
    const Wanted &w = wanted;
    setVisible(pg.target, w.target);
    setVisible(pg.targetHit, w.targetHit);
    setVisible(pg.divider, w.divider);
    setVisible(pg.progressTrack, w.progress);
    setVisible(pg.context, w.context);
    setVisible(pg.contextHit, w.contextHit);
    setVisible(pg.detail, w.detail);
    setVisible(pg.minus, w.adjust);
    setVisible(pg.plus, w.adjust);
    setVisible(pg.adjustLabel, w.adjust);
    setVisible(pg.leftValue, w.columns);
    setVisible(pg.leftLabel, w.columns);
    setVisible(pg.rightValue, w.rightColumn);
    setVisible(pg.rightLabel, w.rightColumn);
    setVisible(pg.compactLeft, w.compact);
    setVisible(pg.compactRight, w.compact);
    setVisible(pg.chart, w.chart);
    setVisible(pg.action, w.action);
    setVisible(pg.link, w.link);
    setVisible(pg.linkHit, w.link);
    setVisible(pg.homeHit, w.home);
}

// ═════════════════════════════════════════════════════════════════════════════
// Standard page rendering
// ═════════════════════════════════════════════════════════════════════════════

void PureAdaptiveUI::resetStdPage() {
    wanted = Wanted{};
    setTargetLarge(view == View::Shot || view == View::Complete);
}

void PureAdaptiveUI::setHero(const char *value, const char *unit) {
    const bool changed = strcmp(lv_label_get_text(pg.hero), value) != 0 || strcmp(lv_label_get_text(pg.heroUnit), unit) != 0;
    setVisible(pg.hero, value[0] != '\0');
    setVisible(pg.heroUnit, unit[0] != '\0');
    if (!changed && lv_obj_get_x(pg.hero) != 0)
        return;
    setText(pg.hero, value);
    setText(pg.heroUnit, unit);
    // Number and smaller unit share the baseline and are centred together, like the SVG tspan.
    lv_point_t valueSize, unitSize;
    lv_txt_get_size(&valueSize, value, font(F96), -L(4), 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&unitSize, unit, font(F40), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    const lv_coord_t total = valueSize.x + (unit[0] != '\0' ? unitSize.x + L(1) : 0);
    const lv_coord_t left = X(180) - total / 2;
    const lv_coord_t baseline = Y(153);
    lv_obj_set_pos(pg.hero, left, baseline - (font(F96)->line_height - font(F96)->base_line));
    lv_obj_set_pos(pg.heroUnit, left + valueSize.x + L(1), baseline - (font(F40)->line_height - font(F40)->base_line));
}

void PureAdaptiveUI::setAction(const char *text, bool stop) {
    wanted.action = true;
    setText(pg.actionLabel, text);
    setBgColor(pg.action, stop ? C_STOP : C_PRIMARY);
    setTextColor(pg.actionLabel, stop ? lv_color_white() : C_BG);
}

void PureAdaptiveUI::setTargetLarge(bool large) {
    const lv_font_t *f = font(large ? F26 : F20);
    if (lv_obj_get_style_text_font(pg.target, LV_PART_MAIN) == f)
        return;
    lv_obj_set_style_text_font(pg.target, f, LV_PART_MAIN);
    placeText(pg.target, 180, 177, 260, LV_TEXT_ALIGN_CENTER);
}

void PureAdaptiveUI::setStatus(const char *text, lv_color_t color) {
    setText(pg.status, text);
    setTextColor(pg.status, color);
}

void PureAdaptiveUI::setColumns(const char *leftValue, const char *leftLabel, const char *rightValue, const char *rightLabel) {
    wanted.columns = true;
    wanted.rightColumn = rightValue != nullptr;
    const bool centered = rightValue == nullptr;
    if (centered != columnsCentered || lv_obj_get_y(pg.leftValue) == 0) {
        columnsCentered = centered;
        placeText(pg.leftValue, centered ? 180 : 113, 221, centered ? 200 : 120, LV_TEXT_ALIGN_CENTER);
        placeText(pg.leftLabel, centered ? 180 : 113, 238, centered ? 200 : 120, LV_TEXT_ALIGN_CENTER);
    }
    setText(pg.leftValue, leftValue);
    setText(pg.leftLabel, leftLabel);
    if (rightValue != nullptr) {
        setText(pg.rightValue, rightValue);
        setText(pg.rightLabel, rightLabel);
    }
}

void PureAdaptiveUI::setProgress(float fraction) {
    wanted.progress = true;
    const lv_coord_t width = static_cast<lv_coord_t>(lroundf(L(150) * clamp01(fraction)));
    if (lv_obj_get_width(pg.progressFill) != width)
        lv_obj_set_width(pg.progressFill, width);
}

// Real readiness: warnings first, then the controller's temperature-stability tracking (not a fixed threshold).
void PureAdaptiveUI::setBrewStatus() {
    const WarningManager &warnings = controller->getWarnings();
    const String labels = firstLine(warnings.getLabels());
    if (warnings.hasError() && labels.length() > 0) {
        setStatus(labels.c_str(), C_STOP);
    } else if (labels.length() > 0) {
        setStatus(labels.c_str(), C_HEATING);
    } else if (!warnings.isTemperatureStable()) {
        setStatus("Heating", C_HEATING);
    } else {
        setStatus(DOT " Ready", C_READY);
    }
}

void PureAdaptiveUI::renderBrew() {
    setText(pg.heading, "BREW");
    setBrewStatus();
    char value[16], line[64];
    snprintf(value, sizeof(value), "%.1f", controller->getCurrentTemp());
    setHero(value, DEG);
    snprintf(line, sizeof(line), "Target %.1f" DEG "C", controller->getTargetTemp());
    setText(pg.target, line);
    setTextColor(pg.target, C_SECONDARY);
    wanted.target = wanted.targetHit = wanted.divider = true;

    const Profile &profile = profileManager->getSelectedProfile();
    snprintf(line, sizeof(line), "%s " CHEVRON_R, profile.label.c_str());
    setText(pg.context, line);
    const bool byWeight = profile.isVolumetric() && controller->isVolumetricAvailable();
    if (byWeight)
        snprintf(line, sizeof(line), "%.0f g " MIDDOT " By weight%s", profile.getTotalVolume(),
                 profileDirty ? " " MIDDOT " Edited" : "");
    else
        snprintf(line, sizeof(line), "%.0f s " MIDDOT " By time%s", profile.getTotalDuration(),
                 profileDirty ? " " MIDDOT " Edited" : "");
    setText(pg.detail, line);
    wanted.context = wanted.contextHit = wanted.detail = true;
    setAction(SYM_PLAY "  Brew", false);
    wanted.home = true;
}

void PureAdaptiveUI::renderShot(bool complete) {
    char value[24], line[64], left[24], right[24];
    char timeTarget[24] = "";
    float elapsed = 0.0f, weight = -1.0f, weightTarget = 0.0f, fraction = 0.0f, brewTemperature = 0.0f;
    bool volumetric = false, calibrating = false;
    String phaseName;
    {
        std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
        Process *process = controller->getProcess();
        if (process == nullptr)
            process = controller->getLastProcess();
        if (process == nullptr || process->getType() != MODE_BREW)
            return;
        auto *bp = static_cast<BrewProcess *>(process);
        const bool active = process->isActive();
        const unsigned long end = !active && bp->finished > 0 ? bp->finished : ::millis();
        elapsed = bp->processStarted > 0 && end >= bp->processStarted ? (end - bp->processStarted) / 1000.0f : 0.0f;
        volumetric = bp->target == ProcessTarget::VOLUMETRIC;
        if (volumetric || weightSampled)
            weight = static_cast<float>(bp->currentVolume);
        weightTarget = static_cast<float>(bp->getBrewVolume());
        const float total = bp->getTotalDuration() / 1000.0f;
        fraction = volumetric && weightTarget > 0.0f ? weight / weightTarget : (total > 0.0f ? elapsed / total : 0.0f);
        brewTemperature = bp->getTemperature();
        if (active && bp->phaseIndex < bp->profile.phases.size())
            phaseName = bp->currentPhase.name.length() > 0                     ? bp->currentPhase.name
                        : bp->currentPhase.phase == PhaseType::PHASE_TYPE_BREW ? String("Extraction")
                                                                               : String("Preinfusion");
        calibrating = !active && controller->getSettings().isDelayAdjust() && !process->isComplete();
        snprintf(timeTarget, sizeof(timeTarget), "Target %.0f s", total);
    }
    const bool pressure = controller->getSystemInfo().capabilities.pressure;

    setText(pg.heading, complete ? "SHOT COMPLETE" : "BREW");
    if (complete)
        setStatus(calibrating ? "Calibrating" ELLIPSIS : SYM_CHECK " Complete", calibrating ? C_SECONDARY : C_READY);
    else
        setStatus(phaseName.c_str(), C_LIVE);

    if (chartVisible) {
        setVisible(pg.hero, false);
        setVisible(pg.heroUnit, false);
        snprintf(left, sizeof(left), "%.1fs", elapsed);
        setText(pg.compactLeft, left);
        if (weight >= 0.0f) {
            snprintf(right, sizeof(right), "%.1fg", weight);
            setText(pg.compactRight, right);
            placeText(pg.compactLeft, 119, 111, 120, LV_TEXT_ALIGN_CENTER);
        } else {
            setText(pg.compactRight, "");
            placeText(pg.compactLeft, 180, 111, 140, LV_TEXT_ALIGN_CENTER);
        }
        wanted.compact = wanted.chart = true;
    } else if (complete) {
        if (weight >= 0.0f) {
            snprintf(value, sizeof(value), "%.1f", weight);
            setHero(value, "g");
            snprintf(line, sizeof(line), "%.1f s total", elapsed);
        } else {
            snprintf(value, sizeof(value), "%.1f", elapsed);
            setHero(value, "s");
            snprintf(line, sizeof(line), "%s", profileManager->getSelectedProfile().label.c_str());
        }
        setText(pg.target, line);
        setTextColor(pg.target, C_PRIMARY);
        wanted.target = true;
    } else {
        snprintf(value, sizeof(value), "%.1f", elapsed);
        setHero(value, "s");
        if (volumetric)
            snprintf(line, sizeof(line), "%.1f / %.0f g", weight, weightTarget);
        else if (weight >= 0.0f)
            snprintf(line, sizeof(line), "%.1f g " MIDDOT " %s", weight, timeTarget);
        else
            snprintf(line, sizeof(line), "%s", timeTarget);
        setText(pg.target, line);
        setTextColor(pg.target, C_PRIMARY);
        wanted.target = true;
        setProgress(fraction);
    }

    snprintf(left, sizeof(left), "%.1f" DEG, controller->getCurrentTemp());
    snprintf(line, sizeof(line), "Target %.1f" DEG, brewTemperature);
    if (complete && pressure && peakPressure > 0.0f) {
        snprintf(right, sizeof(right), "%.1f bar", peakPressure);
        setColumns(left, line, right, "Peak pressure");
    } else if (!complete && pressure) {
        snprintf(right, sizeof(right), "%.1f bar", controller->getCurrentPressure());
        setColumns(left, line, right, "Pressure");
    } else {
        setColumns(left, line, nullptr, nullptr);
    }
    setTextColor(pg.rightValue, chartVisible ? C_LIVE : C_PRIMARY);

    if (complete)
        setAction("Done", false);
    else
        setAction(SYM_STOP "  Stop", true);
    const bool chartAvailable = pressure || weight >= 0.0f;
    if (chartAvailable) {
        setText(pg.link, chartVisible ? CHEVRON_L " Metrics" : (complete ? "Shot chart " CHEVRON_R : "Live chart " CHEVRON_R));
        wanted.link = true;
    }
    wanted.home = complete;
}

void PureAdaptiveUI::renderFlush(bool running) {
    char value[16], line[48];
    float elapsed = 0.0f;
    if (running) {
        std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
        Process *process = controller->getProcess();
        if (process != nullptr && process->getType() == MODE_BREW) {
            auto *bp = static_cast<BrewProcess *>(process);
            const unsigned long now = ::millis();
            elapsed = bp->processStarted > 0 && now >= bp->processStarted ? (now - bp->processStarted) / 1000.0f : 0.0f;
        }
    }
    const int timed = controller->getSettings().getFlushDuration();
    setText(pg.heading, "FLUSH");
    if (running)
        setStatus("Flushing group head", C_LIVE);
    else
        setBrewStatus();
    snprintf(value, sizeof(value), "%.1f", elapsed);
    setHero(value, "s");
    if (timed > 0)
        snprintf(line, sizeof(line), "Flush duration " MIDDOT " %d s", timed);
    else
        snprintf(line, sizeof(line), "Flush duration");
    setText(pg.target, line);
    setTextColor(pg.target, C_SECONDARY);
    wanted.target = wanted.divider = true;
    snprintf(value, sizeof(value), "%.1f" DEG "C", controller->getCurrentTemp());
    setColumns(value, "Boiler temperature", nullptr, nullptr);
    if (running)
        setAction(SYM_STOP "  Stop", true);
    else
        setAction(timed > 0 ? SYM_PLAY "  Start flush" : "Hold to flush", false);
    wanted.home = !running;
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
    char value[16], line[32];
    setText(pg.heading, "STEAM");
    if (running)
        setStatus("Steam assist", C_LIVE);
    else if (dualBoiler && !controller->isSteamHeaterActive())
        setStatus("Heater off", C_SECONDARY);
    else if (current + 5.0f > target) // the controller's own steam-ready criterion
        setStatus(DOT " Ready", C_READY);
    else
        setStatus("Heating", C_HEATING);
    snprintf(value, sizeof(value), "%.1f", current);
    setHero(value, DEG);
    snprintf(line, sizeof(line), "Target %.0f" DEG "C", target);
    setText(pg.target, line);
    setTextColor(pg.target, C_SECONDARY);
    wanted.target = wanted.divider = wanted.adjust = true;
    setText(pg.adjustLabel, "Adjust");
    if (running)
        setAction(SYM_STOP "  Stop", true);
    else if (dualBoiler)
        setAction(controller->isSteamHeaterActive() ? "Heater off" : "Heater on", false);
    wanted.home = !running;
}

void PureAdaptiveUI::renderWater() {
    const bool dualBoiler = controller->getSystemInfo().capabilities.dualBoiler;
    bool running = dualBoiler && controller->isWaterValveActive();
    {
        std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
        Process *process = controller->getProcess();
        running = running || (process != nullptr && process->isActive() && process->getType() == MODE_WATER);
    }
    char value[16], line[32];
    setText(pg.heading, "HOT WATER");
    if (running)
        setStatus("Dispensing", C_LIVE);
    else if (controller->getWarnings().isTemperatureStable())
        setStatus(DOT " Ready", C_READY);
    else
        setStatus("Heating", C_HEATING);
    snprintf(value, sizeof(value), "%.1f", controller->getCurrentTemp());
    setHero(value, DEG);
    snprintf(line, sizeof(line), "Target %.0f" DEG "C", controller->getTargetTemp());
    setText(pg.target, line);
    setTextColor(pg.target, C_SECONDARY);
    wanted.target = wanted.divider = true;
    // Dual boiler: the Stock water screen's +/- adjust the steam boiler, so they are left out here.
    if (!dualBoiler) {
        wanted.adjust = true;
        setText(pg.adjustLabel, "Adjust");
    }
    setAction(running ? SYM_STOP "  Stop" : SYM_PLAY "  Start water", running);
    wanted.home = !running;
}

void PureAdaptiveUI::renderGrind() {
    setText(pg.heading, "GRIND");
    setStatus("Grinding", C_LIVE);
    setHero("", "");
    setAction(SYM_STOP "  Stop", true);
}

void PureAdaptiveUI::renderEditor() {
    char value[16], line[32];
    setStatus("Adjust target", C_SECONDARY);
    if (editTarget == EditTarget::Temperature) {
        setText(pg.heading, "TEMPERATURE");
        snprintf(value, sizeof(value), "%.1f", controller->getTargetTemp());
        setHero(value, DEG);
        setText(pg.adjustLabel, "1" DEG "C");
    } else {
        const Profile &profile = profileManager->getSelectedProfile();
        if (profile.isVolumetric() && controller->isVolumetricAvailable()) {
            setText(pg.heading, "TARGET YIELD");
            snprintf(value, sizeof(value), "%.0f", profile.getTotalVolume());
            setHero(value, "g");
            setText(pg.adjustLabel, "1 g");
        } else {
            setText(pg.heading, "TARGET TIME");
            snprintf(value, sizeof(value), "%.0f", profile.getTotalDuration());
            setHero(value, "s");
            setText(pg.adjustLabel, "1 s");
        }
    }
    wanted.adjust = true;
    setAction("Done", false);
    if (profileDirty) {
        snprintf(line, sizeof(line), "Save to profile " CHEVRON_R);
        setText(pg.link, line);
        wanted.link = true;
    }
}

void PureAdaptiveUI::renderSystem() {
    const SystemState state = otaActive ? SYSTEM_UPDATING : controller->getSystemState();
    const String message = otaActive ? String("Updating firmware") : controller->getSystemStateMessage();
    const char *heading = "GAGGIMATE";
    const char *hero = "--";
    lv_color_t color = C_SECONDARY;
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
        color = C_STOP;
        break;
    case SYSTEM_ERROR:
        heading = "ERROR";
        hero = "!";
        color = C_STOP;
        break;
    case SYSTEM_WAITING_CONTROLLER:
        heading = "WARNING";
        hero = "!";
        color = C_STOP;
        break;
    default:
        break;
    }
    setText(pg.heading, heading);
    setStatus(message.c_str(), color);
    setHero(hero, "");
    if (state == SYSTEM_WAITING_CONTROLLER) {
        setText(pg.target, "Machine unavailable");
        setTextColor(pg.target, C_SECONDARY);
        wanted.target = true;
    } else if (state == SYSTEM_PROTOCOL_MISMATCH || state == SYSTEM_UPDATING) {
        const String ip = apActive ? String("4.4.4.1") : WiFi.localIP().toString();
        setText(pg.target, ("http://" + ip).c_str());
        setTextColor(pg.target, C_SECONDARY);
        wanted.target = true;
    }
}

void PureAdaptiveUI::renderWelcome() {
    setText(pg.heading, "WELCOME");
    setStatus("Finish setup in the web app", C_SECONDARY);
    setHero("", "");
    const String ip = apActive ? String("4.4.4.1") : WiFi.localIP().toString();
    setText(pg.target, ("http://" + ip).c_str());
    setTextColor(pg.target, C_PRIMARY);
    wanted.target = wanted.divider = true;
    if (apActive) {
        setText(pg.context, "Wi-Fi " MIDDOT " GaggiMate");
        setText(pg.detail, "Join this network to start");
        wanted.context = wanted.detail = true;
    }
    setAction("Continue", false);
}

void PureAdaptiveUI::renderConfirm() {
    setText(pg.heading, "WARNING");
    setStatus("Check before brewing", C_STOP);
    setHero("!", "");
    String labels = controller->getWarnings().getLabels();
    labels.replace("\n", " " MIDDOT " ");
    setText(pg.target, labels.c_str());
    setTextColor(pg.target, C_SECONDARY);
    wanted.target = true;
    setAction("Brew anyway", false);
    setText(pg.link, CHEVRON_L " Back");
    wanted.link = true;
}

void PureAdaptiveUI::renderInfo() {
    setText(pg.heading, "INFO");
    const bool wifi = !apActive && WiFi.status() == WL_CONNECTED;
    String status = apActive ? String("Access point " MIDDOT " GaggiMate")
                    : wifi   ? "Wi-Fi " MIDDOT " " + controller->getSettings().getWifiSsid()
                             : String("Wi-Fi disconnected");
    setStatus(status.c_str(), wifi || apActive ? C_READY : C_SECONDARY);
    setHero("", "");
    const String ip = apActive ? String("4.4.4.1") : WiFi.localIP().toString();
    setText(pg.target, ("http://" + ip).c_str());
    setTextColor(pg.target, C_PRIMARY);
    wanted.target = wanted.divider = true;
    setText(pg.context, ("Display " + String(BUILD_GIT_VERSION)).c_str());
    setText(pg.detail, ("Controller " + controller->getSystemInfo().version).c_str());
    wanted.context = wanted.detail = true;
    setAction("Done", false);
    wanted.home = true;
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
    if (!standbyDimmed && standbyEnterTime > 0 && ::millis() - standbyEnterTime >= settings.getStandbyBrightnessTimeout()) {
        standbyDimmed = true;
        setBrightness(settings.getStandbyBrightness());
    }
    setTextColor(standbyClock, standbyDimmed ? C_SECONDARY : C_STANDBY_CLOCK);
}

void PureAdaptiveUI::renderMenu() {}

void PureAdaptiveUI::renderProfiles() {
    std::lock_guard<std::mutex> guard(profilesMutex);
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
    renderedBrowseIndex = browseIndex;
    renderedProfilesGeneration = profilesGeneration;

    const ProfileCard &card = profiles[browseIndex];
    const bool active = card.id == controller->getSettings().getSelectedProfile();
    setText(profileTag, active ? DOT " ACTIVE PROFILE" : "BREW PROFILE");
    setTextColor(profileTag, active ? C_READY : C_SECONDARY);
    setText(profileName, card.label.c_str());
    // A one-line name sits on the first baseline, two lines use both (143 and 163 in the reference).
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

    curvePoints.clear();
    for (const auto &point : card.curve)
        curvePoints.push_back({L(point.x), L(point.y)});
    lv_line_set_points(profileCurve, curvePoints.data(), static_cast<uint16_t>(curvePoints.size()));
    setVisible(profileCurve, curvePoints.size() > 1);

    String dots;
    if (count <= 7) {
        for (int i = 0; i < count; i++)
            dots += i == browseIndex ? "#F5F5F7 " DOT "#" : "#414145 " DOT "#";
    } else {
        dots = String(browseIndex + 1) + " / " + String(count);
    }
    setText(profileDots, dots.c_str());
    setVisible(profileSideLeft, browseIndex > 0);
    setVisible(profileSideRight, browseIndex + 1 < count);
    setVisible(profilePrev, browseIndex > 0);
    setVisible(profileNext, browseIndex + 1 < count);
    setVisible(profileSelect, true);
    setText(profileSelectLabel, active ? SYM_CHECK " Selected" : "Select");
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
// Interaction
// ═════════════════════════════════════════════════════════════════════════════

void PureAdaptiveUI::eventCb(lv_event_t *e) {
    auto *ui = static_cast<PureAdaptiveUI *>(lv_event_get_user_data(e));
    lv_obj_t *target = lv_event_get_current_target(e);
    const auto action = static_cast<Action>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(target)));
    const lv_event_code_t code = lv_event_get_code(e);

    if (action == A_PRIMARY) {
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
        ui->onTargetClicked();
        break;
    case A_CONTEXT:
        ui->onContextClicked();
        break;
    case A_LINK:
        ui->onLinkClicked();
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
    case View::Shot:
    case View::Complete:
        if (horizontal && !lv_obj_has_flag(pg.linkHit, LV_OBJ_FLAG_HIDDEN))
            chartVisible = !chartVisible; // never stops or resets the shot; sampling continues either way
        else if (view == View::Complete && dir == LV_DIR_TOP)
            openMenu();
        else
            handled = false;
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
        handled = false;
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
    case View::FlushRun:
    case View::Grind:
        if (view == View::Grind)
            controller->deactivateGrind();
        else
            controller->deactivate();
        break;
    case View::Complete:
        controller->deactivate();
        controller->clear();
        chartVisible = false;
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
    case View::FlushIdle:
        if (controller->getSettings().getFlushDuration() > 0)
            startFlushHold();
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

void PureAdaptiveUI::onTargetClicked() {
    if (view == View::Brew)
        openEditor(EditTarget::Temperature, Page::Brew);
}

void PureAdaptiveUI::onContextClicked() {
    if (view != View::Brew)
        return;
    {
        std::lock_guard<std::mutex> guard(profilesMutex);
        browseIndex = 0; // the selected profile is always first
        renderedBrowseIndex = -1;
    }
    reloadProfiles();
    page = Page::Profiles;
}

void PureAdaptiveUI::onLinkClicked() {
    switch (view) {
    case View::Shot:
    case View::Complete:
        chartVisible = !chartVisible;
        break;
    case View::Confirm:
        controller->cancelBrewConfirm();
        break;
    case View::Editor:
        if (profileDirty) {
            controller->onProfileSave();
            profileDirty = false;
        }
        break;
    default:
        break;
    }
}

void PureAdaptiveUI::onAdjust(int direction) {
    const bool dualBoiler = controller->getSystemInfo().capabilities.dualBoiler;
    switch (view) {
    case View::Steam: // action_on_steam_temp_raise/lower
        if (dualBoiler)
            direction > 0 ? controller->raiseSteamTemp() : controller->lowerSteamTemp();
        else
            direction > 0 ? controller->raiseTemp() : controller->lowerTemp();
        break;
    case View::Water:
        if (!dualBoiler)
            direction > 0 ? controller->raiseTemp() : controller->lowerTemp();
        break;
    case View::Editor: // action_on_brew_temp_* / action_on_brew_time_*: temporary until saved
        profileDirty = true;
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
// Shot chart
// ═════════════════════════════════════════════════════════════════════════════

void PureAdaptiveUI::sampleShot() {
    if (shotHistory == nullptr)
        return;
    std::lock_guard<std::recursive_mutex> guard(controller->getProcessLock());
    Process *process = controller->getProcess();
    if (process == nullptr || process->getType() != MODE_BREW || !process->isActive() ||
        static_cast<BrewProcess *>(process)->isUtility()) {
        if (shotLive) {
            shotLive = false;
            renderShotChart(); // whole shot once it ended
        }
        return;
    }
    auto *bp = static_cast<BrewProcess *>(process);
    const bool volumetric = controller->isVolumetricAvailable();
    if (bp->processStarted != shotStarted) {
        shotStarted = bp->processStarted;
        shotLive = true;
        historyStart = historyCount = 0;
        lastSample = 0;
        peakPressure = 0.0f;
        weightSampled = false;
        pressureRange = 12.0f;
        const float target = volumetric ? static_cast<float>(bp->getBrewVolume()) : 0.0f;
        weightRange = target > 0.0f ? ceilf(target * 1.1f / 10.0f) * 10.0f : 50.0f;
    }
    const unsigned long now = ::millis();
    if (lastSample != 0 && now - lastSample < SHOT_SAMPLE_MS)
        return;
    lastSample = lastSample == 0 || now - lastSample >= 2 * SHOT_SAMPLE_MS ? now : lastSample + SHOT_SAMPLE_MS;

    const float pressure = controller->getCurrentPressure();
    const float targetPressure = controller->getTargetPressure();
    const float weight = volumetric ? static_cast<float>(bp->currentVolume) : NAN;
    weightSampled = weightSampled || volumetric;
    peakPressure = LV_MAX(peakPressure, pressure);
    while (pressure > pressureRange || targetPressure > pressureRange)
        pressureRange += 2.0f;
    while (!std::isnan(weight) && weight > weightRange)
        weightRange += 10.0f;
    if (historyCount == HISTORY_POINTS) {
        historyStart = (historyStart + 1) % HISTORY_POINTS;
        historyCount--;
    }
    ShotSample &sample = shotHistory[(historyStart + historyCount) % HISTORY_POINTS];
    sample.pressure = controller->getSystemInfo().capabilities.pressure ? pressure : NAN;
    sample.targetPressure = targetPressure > 0.0f ? targetPressure : NAN;
    sample.weight = weight;
    historyCount++;
    renderShotChart();
}

// Live: the last 30 s. After the shot: the whole shot, like the Stock chart's zoom-out.
void PureAdaptiveUI::renderShotChart() {
    const int total = historyCount;
    const int count = LV_MIN(total, CHART_POINTS);
    const float start = shotLive ? static_cast<float>(total - count) : 0.0f;
    const int shown = shotLive ? count : LV_MIN(total, CHART_POINTS);
    const float step = shown > 1 ? (total - 1 - start) / (shown - 1) : 0.0f;
    for (int j = 0; j < CHART_POINTS; j++) {
        if (j >= shown) {
            pointsPressure[j] = pointsTarget[j] = pointsWeight[j] = LV_CHART_POINT_NONE;
            continue;
        }
        const int pick = j == shown - 1 ? total - 1 : static_cast<int>(lroundf(start + j * step));
        const ShotSample &s = shotHistory[(historyStart + pick) % HISTORY_POINTS];
        pointsPressure[j] = std::isnan(s.pressure) ? LV_CHART_POINT_NONE : scaleValue(s.pressure, pressureRange);
        pointsTarget[j] = std::isnan(s.targetPressure) ? LV_CHART_POINT_NONE : scaleValue(s.targetPressure, pressureRange);
        pointsWeight[j] = std::isnan(s.weight) ? LV_CHART_POINT_NONE : scaleValue(s.weight, weightRange);
    }
    lv_chart_refresh(pg.chart);
}

void PureAdaptiveUI::chartDrawCb(lv_event_t *e) {
    auto *dsc = lv_event_get_draw_part_dsc(e);
    auto *ui = static_cast<PureAdaptiveUI *>(lv_event_get_user_data(e));
    if (dsc == nullptr || dsc->part != LV_PART_ITEMS || dsc->line_dsc == nullptr)
        return;
    const bool target = dsc->sub_part_ptr == ui->seriesTarget;
    dsc->line_dsc->dash_width = target ? ui->L(4) : 0;
    dsc->line_dsc->dash_gap = target ? ui->L(4) : 0;
    dsc->line_dsc->width = dsc->sub_part_ptr == ui->seriesPressure ? ui->L(3) : ui->L(2.5f);
    if (target)
        dsc->line_dsc->width = LV_MAX(ui->L(1.5f), 1);
    dsc->line_dsc->round_start = dsc->line_dsc->round_end = !target;
}

// ═════════════════════════════════════════════════════════════════════════════
// Icons (monochrome line icons from the reference, drawn with LVGL primitives)
// ═════════════════════════════════════════════════════════════════════════════

namespace {
struct IconPen {
    lv_draw_ctx_t *ctx;
    lv_draw_line_dsc_t line;
    lv_draw_arc_dsc_t arc;
    float cx, cy, k;
    lv_point_t p(float x, float y) const {
        return {static_cast<lv_coord_t>(lroundf(cx + x * k)), static_cast<lv_coord_t>(lroundf(cy + y * k))};
    }
    void seg(float x1, float y1, float x2, float y2) {
        const lv_point_t a = p(x1, y1), b = p(x2, y2);
        lv_draw_line(ctx, &line, &a, &b);
    }
    void arcTo(float x, float y, float r, uint16_t start, uint16_t end) {
        const lv_point_t c = p(x, y);
        lv_draw_arc(ctx, &arc, &c, static_cast<uint16_t>(lroundf(r * k + arc.width / 2.0f)), start, end);
    }
    void quad(float x0, float y0, float qx, float qy, float x1, float y1) {
        float px = x0, py = y0;
        for (int i = 1; i <= 8; i++) {
            const float t = i / 8.0f, u = 1.0f - t;
            const float x = u * u * x0 + 2 * u * t * qx + t * t * x1;
            const float y = u * u * y0 + 2 * u * t * qy + t * t * y1;
            seg(px, py, x, y);
            px = x;
            py = y;
        }
    }
};
} // namespace

void PureAdaptiveUI::iconDrawCb(lv_event_t *e) {
    lv_obj_t *obj = lv_event_get_target(e);
    const auto icon = static_cast<Icon>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(obj)));
    lv_area_t area;
    lv_obj_get_coords(obj, &area);
    const float size = static_cast<float>(lv_area_get_width(&area));
    lv_color_t color = C_PRIMARY;
    float units = 56.0f; // reference units spanned by the object
    switch (icon) {
    case ICON_STEAM:
        color = C_HEATING;
        break;
    case ICON_DROP:
    case ICON_SHOWER:
        color = C_LIVE;
        break;
    case ICON_POWER:
    case ICON_INFO:
        color = C_SECONDARY;
        units = 28.0f;
        break;
    case ICON_POWER_STANDBY:
        color = C_SECONDARY;
        units = 40.0f;
        break;
    default:
        break;
    }
    IconPen pen;
    pen.ctx = lv_event_get_draw_ctx(e);
    pen.k = size / units;
    pen.cx = (area.x1 + area.x2) / 2.0f;
    pen.cy = (area.y1 + area.y2) / 2.0f;
    const float stroke = icon == ICON_POWER || icon == ICON_POWER_STANDBY || icon == ICON_INFO ? 2.0f : 2.5f;
    lv_draw_line_dsc_init(&pen.line);
    pen.line.color = color;
    pen.line.width = LV_MAX(static_cast<lv_coord_t>(lroundf(stroke * pen.k)), 2);
    pen.line.round_start = pen.line.round_end = 1;
    lv_draw_arc_dsc_init(&pen.arc);
    pen.arc.color = color;
    pen.arc.width = pen.line.width;
    pen.arc.rounded = 1;

    switch (icon) {
    case ICON_CUP: // M-15 -18 H10 V-3 A12.5 12.5 0 0 1 -15 -3Z  M10 -14 H15 A6 6 0 0 1 10 -2  M-19 13 H18
        pen.seg(-15, -18, 10, -18);
        pen.seg(10, -18, 10, -3);
        pen.seg(-15, -3, -15, -18);
        pen.arcTo(-2.5f, -3, 12.5f, 0, 180);
        pen.seg(10, -14, 13, -14);
        pen.arcTo(12.5f, -8, 6.5f, 293, 113);
        pen.seg(-19, 13, 18, 13);
        break;
    case ICON_STEAM:
        for (float x : {-10.0f, 0.0f, 10.0f}) {
            pen.quad(x, 9, x - 8, 2, x, -6);
            pen.quad(x, -6, x + 8, -13, x, -21);
        }
        break;
    case ICON_DROP:
        pen.quad(0, -23, -17, -2, -14, 5);
        pen.arcTo(0, -0.4f, 15, 21, 159);
        pen.quad(14, 5, 17, -2, 0, -23);
        break;
    case ICON_SHOWER:
        pen.seg(-18, -16, 18, -16);
        pen.seg(-13, -10, 13, -10);
        pen.seg(-12, -2, -16, 7);
        pen.seg(0, -2, 0, 8);
        pen.seg(12, -2, 16, 7);
        pen.seg(-17, 13, -17, 16);
        pen.seg(0, 14, 0, 18);
        pen.seg(17, 13, 17, 16);
        break;
    case ICON_POWER:
    case ICON_POWER_STANDBY:
        pen.seg(0, -12, 0, -1);
        pen.arcTo(0, 0, 10, 315, 225);
        break;
    case ICON_INFO:
        pen.arcTo(0, 0, 9, 0, 360);
        pen.seg(0, -1, 0, 5);
        pen.arcTo(0, -5, 0.6f, 0, 360);
        break;
    default:
        break;
    }
}
