#ifndef PURE_ADAPTIVE_UI_H
#define PURE_ADAPTIVE_UI_H

#include <atomic>
#include <display/core/PluginManager.h>
#include <display/drivers/Driver.h>
#include <display/ui/IDisplayUI.h>
#include <lvgl.h>
#include <mutex>
#include <vector>

class Controller;
class ProfileManager;
class Process;

// Pure Adaptive 4.6: a quiet black layout built natively in LVGL (no EEZ). Machine behaviour stays in the
// Controller; this class only reads its state and calls the same controller actions the Stock UI uses.
// Threading: plugin events arrive on other tasks and only set atomics. Every LVGL call happens on the UI task
// (loop() and the LVGL event, animation and timer callbacks it dispatches).
// Look of the Dynamic Halo: ring layers widest first (composited over black) and an optional glow at the leading end.
struct PaHaloStyle {
    int layers;
    float widths[4];
    float opacities[4];
    float levels[3]; // Off, Subtle, Expressive
    float tipGlow;   // radius of the leading-end glow, 0 for none
    float tipOpacity;
};

class PureAdaptiveUI : public IDisplayUI {
  public:
    // kinetic: the Pure Adaptive 5.0 "Kinetic Accent" theme. Same pages, behaviour and controls; only the visual layer
    // differs (artwork backgrounds, richer palette and halo, optional decorative motion).
    PureAdaptiveUI(Controller *controller, Driver *driver, PluginManager *pluginManager, bool kinetic = false);

    void init() override;
    void loop() override;
    void loopProfiles() override;
    bool isTaskHealthy() const override;
    void setBrightness(int brightness) override;
    bool isBrewConfirmVisible() const override { return brewConfirmVisible; }
    void setBrewConfirmVisible(bool visible) override;
    void markDirty() override { rerender = true; }
    void markProfileDirty() override { profileDirty = true; }
    void markProfileClean() override { profileDirty = false; }
    void onTouchFlushStart() override { touchFlushHeld = true; }
    String diagnosticsJson() const override;

    enum class Page { Brew, Steam, Water, Flush, Menu, Profiles, QuickSettings, Editor, Info };
    enum class View {
        None,
        Standby,
        System,
        Welcome,
        Confirm,
        Brew,
        Shot,
        Complete,
        FlushIdle,
        FlushRun,
        Steam,
        Water,
        Grind,
        Menu,
        Profiles,
        QuickSettings,
        Editor,
        Info
    };
    enum class EditTarget { Temperature, BrewTarget, WaterTemperature };
    enum class Tone { Brew, Steam, Water, Flush, Neutral, Critical };

    struct Palette {
        lv_color_t main, strong, muted, hero, surface;
    };

  private:
    struct ProfileCard {
        String id;
        String label;
        float temperature = 0.0f;
        float volume = 0.0f;
        float duration = 0.0f;
        bool volumetric = false;
    };

    // One set of anchored widgets shared by the pages with the common layout (Brew, Steam, shot, editor, alerts).
    struct StdPage {
        lv_obj_t *root = nullptr;
        lv_obj_t *heading = nullptr;
        lv_obj_t *status = nullptr;
        lv_obj_t *hero = nullptr;
        lv_obj_t *target = nullptr;
        lv_obj_t *targetHit = nullptr;
        lv_obj_t *divider = nullptr;
        lv_obj_t *profile = nullptr;
        lv_obj_t *profileHit = nullptr;
        lv_obj_t *leftValue = nullptr;
        lv_obj_t *leftLabel = nullptr;
        lv_obj_t *rightValue = nullptr;
        lv_obj_t *rightLabel = nullptr;
        lv_obj_t *stepper = nullptr; // steam target pill
        lv_obj_t *stepperValue = nullptr;
        lv_obj_t *stepperCaption = nullptr;
        lv_obj_t *stepperMinus = nullptr;
        lv_obj_t *stepperPlus = nullptr;
        lv_obj_t *minus = nullptr; // editor circles
        lv_obj_t *plus = nullptr;
        lv_obj_t *adjustLabel = nullptr;
        lv_obj_t *action = nullptr;
        lv_obj_t *actionLabel = nullptr;
        lv_obj_t *link = nullptr;
        lv_obj_t *linkHit = nullptr;
        lv_obj_t *home = nullptr;
        lv_obj_t *homeBar = nullptr;
    };

    // Building
    void buildUi();
    void buildStdPage();
    void buildWaterPage();
    void buildFlushPage();
    void buildStandby();
    void buildMenu();
    void buildProfiles();
    void buildQuickSettings();
    lv_obj_t *makePage(bool opaque);
    lv_obj_t *makeLabel(lv_obj_t *parent, const lv_font_t *font);
    lv_obj_t *makeHit(lv_obj_t *parent, float x, float y, float w, float h);
    lv_obj_t *makePill(lv_obj_t *parent, float x, float y, float w, float h, float r);
    lv_obj_t *makeHome(lv_obj_t *parent, lv_obj_t **bar);
    lv_obj_t *makeIcon(lv_obj_t *parent, const void *icon, float cx, float cy, float size);
    lv_obj_t *makeMaskIcon(lv_obj_t *parent, const lv_img_dsc_t *mask, lv_color_t color, lv_coord_t cx, lv_coord_t cy);
    void placeText(lv_obj_t *label, float x, float baseline, float width, lv_text_align_t align);
    void placeLive(lv_obj_t *label, float x, float baseline);

    // Coordinates: the design reference is a 360 px circle; scale to the panel and centre it.
    lv_coord_t X(float x) const;
    lv_coord_t Y(float y) const;
    lv_coord_t L(float v) const;

    // State and rendering
    View computeView();
    void render();
    void renderStandby();
    void renderSystem();
    void renderWelcome();
    void renderConfirm();
    void renderBrew();
    void renderShot(bool complete);
    void renderFlush(bool running);
    void renderSteam();
    void renderWater();
    void renderGrind();
    void renderEditor();
    void renderInfo();
    void renderProfiles();
    void renderQuickSettings();
    void applyStdVisibility();
    void setTone(Tone tone);
    void setStatus(const char *text, lv_color_t color);
    void setTargetStyle(bool large);
    void setActionGeometry(float y);
    void setAction(const char *text, bool outline);
    void setColumns(const char *leftValue, const char *leftLabel, const char *rightValue, const char *rightLabel);
    void setBrewStatus();
    void updateStandbyBrightness(bool inStandby);
    void trackProcesses();

    // Motion
    lv_obj_t *pageFor(View view) const;
    void transitionTo(View next);
    void settlePages();
    void slide(lv_obj_t *page, lv_coord_t from, lv_coord_t to, uint32_t ms, bool hideAtEnd);
    void fade(lv_obj_t *page, lv_opa_t from, lv_opa_t to, uint32_t ms, bool hideAtEnd);
    static void animTranslateCb(void *obj, int32_t value);
    static void animOpaCb(void *obj, int32_t value);
    static void animDoneCb(lv_anim_t *a);
    static int32_t easeOutPath(const lv_anim_t *a);
    void animateButton(lv_obj_t *button, uint8_t &mix, bool outline);
    static void buttonMixCb(void *var, int32_t value);
    void applyButtonMix(lv_obj_t *button, uint8_t mix);
    void applyFlushButtonMix();
    static void motionTimerCb(lv_timer_t *timer);
    void stepMotion();

    // Dynamic Halo
    void setHalo(Tone tone, float progress, bool breathing);
    void setHaloTimed(Tone tone, unsigned long startMs, unsigned long durationMs);
    void haloOff();
    void pulseHalo();
    void invalidateHalo();
    void invalidateHaloRange(float from, float to);
    static void haloDrawCb(lv_event_t *e);
    float heatProgress(float current, float target, bool ready, float &baseline, float &baselineTarget);

    // Kinetic Accent layers (all no-ops in Pure Adaptive)
    int backgroundFor(View v) const;
    void updateKineticLayers();
    void setBackground(int id);
    void stepSprite(unsigned long now);
    void orderBackLayers();
    static void bgOpaCb(void *obj, int32_t value);
    static void monitorCb(lv_disp_drv_t *drv, uint32_t time, uint32_t px);

    // Interaction
    void onPrimaryPressed();
    void onPrimaryClicked();
    void onPrimaryLongPressed();
    void onAdjust(int direction);
    void onHome();
    void onGesture(lv_dir_t dir);
    void onWake();
    void openMenu();
    void dismissShotSummary();
    void selectMode(Page page);
    void startFlushHold();
    void openEditor(EditTarget target, Page parent);
    void browseProfile(int delta);
    void commitProfile();
    void tare();
    void switchDesign();
    bool acceptsInput(lv_obj_t *target) const;
    static void eventCb(lv_event_t *e);
    static void gestureCb(lv_event_t *e);
    static void iconDrawCb(lv_event_t *e);
    static void dropDrawCb(lv_event_t *e);
    static void sprayDrawCb(lv_event_t *e);
    static void flushButtonDrawCb(lv_event_t *e);

    void reloadProfiles() { profilesDirty = true; }

    Controller *controller;
    Driver *panelDriver;
    PluginManager *pluginManager;
    ProfileManager *profileManager = nullptr;

    xTaskHandle taskHandle = nullptr;
    xTaskHandle profileTaskHandle = nullptr;
    static void loopTask(void *arg);
    static void profileLoopTask(void *arg);

    lv_coord_t centerX = 240;
    lv_coord_t centerY = 240;
    float scale = 480.0f / 360.0f;
    bool nativeMasks = false; // icon masks are pre-rendered for 480 px panels; other sizes draw the vectors
    bool kinetic = false;
    bool kineticAnimated = false;

    // Kinetic Accent: one full-screen background decoded into a single PSRAM buffer, one decorative sprite
    lv_obj_t *bgImg = nullptr;
    lv_img_dsc_t bgDsc{};
    uint8_t *bgPixels = nullptr;
    int bgShown = -1;
    bool bgUnavailable = false; // no PSRAM buffer, wrong panel size or a corrupt asset: Kinetic colours on black
    uint32_t bgDecodes = 0, bgDecodeMs = 0, bgDecodeMaxMs = 0;
    lv_obj_t *spriteImg = nullptr;
    int spriteKind = -1;
    unsigned long spriteStart = 0, lastSpriteTick = 0;

    // Set from plugin events (any task)
    std::atomic<bool> rerender{true};
    std::atomic<bool> brewConfirmVisible{false};
    std::atomic<bool> otaActive{false};
    std::atomic<int> otaProgress{-1};
    std::atomic<bool> profilesDirty{true};
    std::atomic<bool> profileDirty{false};
    std::atomic<bool> touchFlushHeld{false};
    std::atomic<float> lastWeight{0.0f};
    std::atomic<bool> apActive{false};

    // UI task state
    bool initialized = false;
    bool welcomeActive = false;
    bool reducedMotion = false;
    int haloLevel = 1;
    Page page = Page::Brew;
    Page menuReturnPage = Page::Brew;
    bool modeChosen = false; // the menu closes with a crossfade after a mode was chosen, else it slides back down
    Page editorParent = Page::Brew;
    EditTarget editTarget = EditTarget::Temperature;
    View view = View::None;
    View pressedView = View::None;
    Tone tone = Tone::Brew;
    int lastMode = -1;
    unsigned long lastRender = 0;
    unsigned long standbyEnterTime = 0;
    bool standbyDimmed = false;
    unsigned long tareShownUntil = 0;
    unsigned long dismissedShot = 0;

    // Process outcomes observed by the UI (the controller clears flushes at once and does not stamp aborts)
    unsigned long trackedShot = 0;
    float shotElapsed = 0.0f;
    float shotWeight = -1.0f;
    bool shotWeighed = false;
    float shotRate = 0.0f; // g/s over the last second, for the halo's stop prediction
    float rateRefWeight = 0.0f;
    unsigned long rateRefMs = 0;
    bool shotAborted = false;
    bool shotEnded = false;
    float peakPressure = 0.0f;
    unsigned long trackedFlush = 0;
    float flushElapsed = 0.0f;
    int flushDuration = 0;
    unsigned long flushStarted = 0, flushTotalMs = 0; // the controller's flush: pump phase plus drain
    bool flushStoppedByUi = false;
    unsigned long flushCompleteUntil = 0;
    float brewHeatBase = -1.0f, brewHeatTarget = 0.0f, steamHeatBase = -1.0f, steamHeatTarget = 0.0f;

    // Profiles (built on the profile task, read on the UI task)
    std::mutex profilesMutex;
    std::vector<ProfileCard> profiles;
    int profilesGeneration = 0;
    int renderedProfilesGeneration = -1;
    int browseIndex = 0;
    int renderedBrowseIndex = -1;
    int browseDirection = 0;

    // Halo: drawn by one object behind the pages; only the ring band is ever invalidated.
    lv_obj_t *haloObj = nullptr;
    const PaHaloStyle *haloStyle = nullptr;
    lv_color_t haloColor;
    bool haloOn = false;
    bool haloBreathing = false;
    float haloShown = 0.0f, haloGoal = 0.0f;
    unsigned long haloTimedStart = 0, haloTimedDuration = 0; // time-based fill, computed on every motion tick
    unsigned long lastMotionTick = 0, lastBreathTick = 0;
    float haloLevelShown = 0.0f, haloLevelFrom = 0.0f, haloLevelGoal = 0.0f;
    unsigned long haloFadeStart = 0;
    unsigned long pulseStart = 0;
    float haloBreath = 1.0f;
    float haloPulse = 0.0f;

    // Buttons: 0 = filled Start, 255 = Dark Outline Stop
    uint8_t actionMix = 0;
    uint8_t waterMix = 0;
    uint8_t flushMix = 0;
    bool actionOutline = false;
    bool waterOutline = false;
    bool flushOutline = false;
    float actionY = 250.0f;

    // Widgets
    lv_obj_t *screen = nullptr;
    lv_timer_t *motionTimer = nullptr;
    StdPage pg;
    lv_obj_t *waterPage = nullptr;
    lv_obj_t *waterDrop = nullptr;
    lv_obj_t *waterHero = nullptr;
    lv_obj_t *waterSub = nullptr;
    lv_obj_t *waterSubHit = nullptr;
    lv_obj_t *waterAction = nullptr;
    lv_obj_t *waterActionLabel = nullptr;
    lv_obj_t *waterHome = nullptr;
    bool waterRunning = false;
    lv_obj_t *flushPage = nullptr;
    lv_obj_t *flushSpray = nullptr;
    lv_obj_t *flushHero = nullptr;
    lv_obj_t *flushSub = nullptr;
    lv_obj_t *flushButton = nullptr;
    lv_obj_t *flushCaption = nullptr;
    lv_obj_t *flushHome = nullptr;
    bool flushRunning = false;
    lv_obj_t *standbyPage = nullptr;
    lv_obj_t *standbyClock = nullptr;
    lv_obj_t *standbyDate = nullptr;
    lv_obj_t *menuPage = nullptr;
    lv_obj_t *profilesPage = nullptr;
    lv_obj_t *profileCard = nullptr;
    lv_obj_t *profileSideLeft = nullptr;
    lv_obj_t *profileSideRight = nullptr;
    lv_obj_t *profileTag = nullptr;
    lv_obj_t *profileName = nullptr;
    lv_obj_t *profileMeta = nullptr;
    lv_obj_t *profileDots = nullptr;
    lv_obj_t *profileSelect = nullptr;
    lv_obj_t *profileSelectLabel = nullptr;
    lv_obj_t *profilePrev = nullptr;
    lv_obj_t *profileNext = nullptr;
    lv_obj_t *qsPage = nullptr;
    lv_obj_t *qsLabels[3] = {};
    lv_obj_t *qsValues[3] = {};
    lv_obj_t *qsTare = nullptr;
    lv_obj_t *qsTareLabel = nullptr;
};

#endif // PURE_ADAPTIVE_UI_H
