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

// Pure Adaptive 3.2: a minimal black layout built natively in LVGL (no EEZ). Machine behaviour stays in the
// Controller; this class only reads its state and calls the same controller actions the Stock UI uses.
// Threading: plugin events arrive on other tasks and only set atomics. Every LVGL call happens on the UI task
// (loop() and the LVGL event callbacks it dispatches).
class PureAdaptiveUI : public IDisplayUI {
  public:
    PureAdaptiveUI(Controller *controller, Driver *driver, PluginManager *pluginManager);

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
    enum class EditTarget { Temperature, BrewTarget };

  private:
    struct ProfileCard {
        String id;
        String label;
        float temperature = 0.0f;
        float volume = 0.0f;
        float duration = 0.0f;
        bool volumetric = false;
        std::vector<lv_point_t> curve; // reference-canvas coordinates of the preview line
    };
    struct ShotSample {
        float pressure;
        float targetPressure;
        float weight;
    };

    // Standard page: one set of anchored widgets shared by every page with the common layout.
    struct StdPage {
        lv_obj_t *root = nullptr;
        lv_obj_t *heading = nullptr;
        lv_obj_t *status = nullptr;
        lv_obj_t *hero = nullptr;
        lv_obj_t *heroUnit = nullptr;
        lv_obj_t *targetHit = nullptr;
        lv_obj_t *target = nullptr;
        lv_obj_t *divider = nullptr;
        lv_obj_t *progressTrack = nullptr;
        lv_obj_t *progressFill = nullptr;
        lv_obj_t *contextHit = nullptr;
        lv_obj_t *context = nullptr;
        lv_obj_t *detail = nullptr;
        lv_obj_t *minus = nullptr;
        lv_obj_t *plus = nullptr;
        lv_obj_t *adjustLabel = nullptr;
        lv_obj_t *leftValue = nullptr;
        lv_obj_t *leftLabel = nullptr;
        lv_obj_t *rightValue = nullptr;
        lv_obj_t *rightLabel = nullptr;
        lv_obj_t *compactLeft = nullptr;
        lv_obj_t *compactRight = nullptr;
        lv_obj_t *chart = nullptr;
        lv_obj_t *action = nullptr;
        lv_obj_t *actionLabel = nullptr;
        lv_obj_t *linkHit = nullptr;
        lv_obj_t *link = nullptr;
        lv_obj_t *homeHit = nullptr;
    };

    // Building
    void buildUi();
    void buildStdPage();
    void buildStandby();
    void buildMenu();
    void buildProfiles();
    void buildQuickSettings();
    lv_obj_t *makePage();
    lv_obj_t *makeLabel(lv_obj_t *parent, const lv_font_t *font, lv_color_t color);
    lv_obj_t *makeHit(lv_obj_t *parent, float x, float y, float w, float h);
    lv_obj_t *makePill(lv_obj_t *parent, float x, float y, float w, float h, float r, lv_color_t bg);
    lv_obj_t *makeHomeIndicator(lv_obj_t *parent);
    void placeText(lv_obj_t *label, float x, float baseline, float width, lv_text_align_t align);
    void setupShotChart(lv_obj_t *parent);

    // Coordinates: the design reference is a 360 px circle; scale to the panel and centre it.
    lv_coord_t X(float x) const;
    lv_coord_t Y(float y) const;
    lv_coord_t L(float v) const;

    // State and rendering
    View computeView();
    void render();
    void showView(View view);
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
    void renderMenu();
    void renderProfiles();
    void renderQuickSettings();
    void resetStdPage();
    void setHero(const char *value, const char *unit);
    void setAction(const char *text, bool stop);
    void setStatus(const char *text, lv_color_t color);
    void setTargetLarge(bool large);
    void setColumns(const char *leftValue, const char *leftLabel, const char *rightValue, const char *rightLabel);
    void setProgress(float fraction);
    void setBrewStatus();
    void updateStandbyBrightness(bool inStandby);

    // Interaction
    void onPrimaryPressed();
    void onPrimaryClicked();
    void onPrimaryLongPressed();
    void onTargetClicked();
    void onContextClicked();
    void onLinkClicked();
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
    static void eventCb(lv_event_t *e);
    static void gestureCb(lv_event_t *e);
    static void iconDrawCb(lv_event_t *e);
    static void chartDrawCb(lv_event_t *e);

    // Live shot chart (same 250 ms sampling and 30 s window as the Stock status chart)
    void sampleShot();
    void renderShotChart();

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
    Page page = Page::Brew;
    Page menuReturnPage = Page::Brew;
    Page editorParent = Page::Brew;
    EditTarget editTarget = EditTarget::Temperature;
    View view = View::None;
    View pressedView = View::None;
    int lastMode = -1;
    bool chartVisible = false;
    unsigned long lastRender = 0;
    unsigned long standbyEnterTime = 0;
    bool standbyDimmed = false;
    unsigned long tareShownUntil = 0;
    unsigned long dismissedShot = 0;

    // Profiles (built on the profile task, read on the UI task)
    std::mutex profilesMutex;
    std::vector<ProfileCard> profiles;
    int profilesGeneration = 0;
    int renderedProfilesGeneration = -1;
    int browseIndex = 0;
    int renderedBrowseIndex = -1;

    // Shot chart
    static constexpr int CHART_POINTS = 120;
    static constexpr int HISTORY_POINTS = 480;
    ShotSample *shotHistory = nullptr;
    int historyStart = 0;
    int historyCount = 0;
    unsigned long shotStarted = 0;
    unsigned long lastSample = 0;
    bool shotLive = false;
    bool weightSampled = false;
    float pressureRange = 12.0f;
    float weightRange = 50.0f;
    float peakPressure = 0.0f;
    lv_chart_series_t *seriesPressure = nullptr;
    lv_chart_series_t *seriesTarget = nullptr;
    lv_chart_series_t *seriesWeight = nullptr;
    lv_coord_t pointsPressure[CHART_POINTS] = {};
    lv_coord_t pointsTarget[CHART_POINTS] = {};
    lv_coord_t pointsWeight[CHART_POINTS] = {};

    // Widgets
    lv_obj_t *screen = nullptr;
    StdPage pg;
    lv_obj_t *standbyPage = nullptr;
    lv_obj_t *standbyClock = nullptr;
    lv_obj_t *standbyDate = nullptr;
    lv_obj_t *menuPage = nullptr;
    lv_obj_t *menuCards[4] = {};
    lv_obj_t *menuStandby = nullptr;
    lv_obj_t *menuInfo = nullptr;
    lv_obj_t *profilesPage = nullptr;
    lv_obj_t *profileSideLeft = nullptr;
    lv_obj_t *profileSideRight = nullptr;
    lv_obj_t *profileTag = nullptr;
    lv_obj_t *profileName = nullptr;
    lv_obj_t *profileMeta = nullptr;
    lv_obj_t *profileCurve = nullptr;
    lv_obj_t *profileDots = nullptr;
    lv_obj_t *profileSelect = nullptr;
    lv_obj_t *profileSelectLabel = nullptr;
    lv_obj_t *profilePrev = nullptr;
    lv_obj_t *profileNext = nullptr;
    std::vector<lv_point_t> curvePoints;
    lv_obj_t *qsPage = nullptr;
    lv_obj_t *qsRows[3] = {};
    lv_obj_t *qsLabels[3] = {};
    lv_obj_t *qsValues[3] = {};
    lv_obj_t *qsFlush = nullptr;
    lv_obj_t *qsTare = nullptr;
    lv_obj_t *qsTareLabel = nullptr;
};

#endif // PURE_ADAPTIVE_UI_H
