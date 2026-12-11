#ifndef IDISPLAYUI_H
#define IDISPLAYUI_H

#include <Arduino.h>
#include <display/ui/default/eez/screens.h>

enum class BrewScreenState { Brew, Settings };

// What the controller, plugins and the EEZ actions need from a display layout. The EEZ actions are only
// bound to Stock widgets, so the screen/profile hooks are no-ops for layouts that do not use EEZ.
class IDisplayUI {
  public:
    virtual ~IDisplayUI() = default;

    virtual void init() = 0;
    // Driven by the layout's own FreeRTOS tasks on the device; the simulator calls them directly.
    virtual void loop() = 0;
    virtual void loopProfiles() = 0;
    virtual bool isTaskHealthy() const = 0;
    virtual void setBrightness(int brightness) = 0;

    virtual bool isBrewConfirmVisible() const { return false; }
    virtual void setBrewConfirmVisible(bool) {}
    virtual void markDirty() {}

    virtual void changeScreen(ScreensEnum) {}
    virtual ScreensEnum getCurrentScreen() const { return SCREEN_ID_STANDBY_SCREEN; }
    virtual void changeBrewScreenMode(BrewScreenState) {}
    virtual void onWelcomeContinue() {}
    virtual void onProfileSwitch() {}
    virtual void onProfileSelect() {}
    virtual void onPreviousProfile() {}
    virtual void onNextProfile() {}
    virtual void onProfileDetailToggle() {}
    virtual void markProfileDirty() {}
    virtual void markProfileClean() {}
    virtual void onTouchFlushStart() {}
    virtual void onVolumetricDelete() {}
    // Rendering diagnostics as a JSON object (GET /api/display/stats); layouts without measurements report {}.
    virtual String diagnosticsJson() const { return "{}"; }
};

#endif // IDISPLAYUI_H
