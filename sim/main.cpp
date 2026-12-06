// Desktop simulator entry point. Runs the real display Controller on a single
// cooperative loop on the main thread (LVGL/SDL must stay on the main thread on
// macOS), driving the firmware's loop methods directly since the FreeRTOS tasks
// are no-ops in the simulator.
#include "ESPAsyncWebServer.h"
#include "SdlDriver.h"
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <display/core/Controller.h>
#include <display/plugins/ShotHistoryPlugin.h>
#include <display/ui/IDisplayUI.h>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

// The generated UI event handlers reference this global (see main.h on device).
Controller controller;

// `--script <file>`: timed input for UI captures. One step per line, times in ms after start:
//   <ms> tap <x> <y> | <ms> hold <x> <y> <duration> | <ms> swipe <x1> <y1> <x2> <y2>
//   <ms> scale <grams|-1> | <ms> shot <file.bmp> | <ms> quit
struct ScriptStep {
    unsigned long at;
    std::string cmd;
    std::vector<std::string> args;
};

static std::vector<ScriptStep> loadScript(const char *path) {
    std::vector<ScriptStep> steps;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream words(line);
        ScriptStep step{};
        if (!(words >> step.at >> step.cmd) || step.cmd[0] == '#')
            continue;
        std::string arg;
        while (words >> arg)
            step.args.push_back(arg);
        const auto num = [&](size_t i) { return i < step.args.size() ? std::stoi(step.args[i]) : 0; };
        if (step.cmd == "tap" || step.cmd == "hold") {
            const unsigned long duration = step.cmd == "tap" ? 80 : static_cast<unsigned long>(num(2));
            steps.push_back({step.at, "down", {step.args[0], step.args[1]}});
            steps.push_back({step.at + duration, "up", {step.args[0], step.args[1]}});
        } else if (step.cmd == "swipe") {
            const int x1 = num(0), y1 = num(1), x2 = num(2), y2 = num(3);
            for (int i = 0; i <= 8; i++) {
                const int x = x1 + (x2 - x1) * i / 8, y = y1 + (y2 - y1) * i / 8;
                steps.push_back({step.at + i * 25, i == 0 ? "down" : "move", {std::to_string(x), std::to_string(y)}});
            }
            steps.push_back({step.at + 9 * 25, "up", {std::to_string(x2), std::to_string(y2)}});
        } else {
            steps.push_back(step);
        }
    }
    std::stable_sort(steps.begin(), steps.end(), [](const ScriptStep &a, const ScriptStep &b) { return a.at < b.at; });
    return steps;
}

int main(int argc, char **argv) {
    // Optional: `--screenshot <path> [delayMs]` renders for a bit, saves a BMP, exits.
    const char *shotPath = nullptr;
    std::vector<ScriptStep> script;
    unsigned long shotDelayMs = 4000;
    bool apMode = false; // `--ap`: no Wi-Fi credentials, so setupWifi() falls back to the access point
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--ap") == 0)
            apMode = true;
        // `--layout stock|pure|kinetic`: persist the display layout before the UI is built
        if (strcmp(argv[i], "--layout") == 0 && i + 1 < argc) {
            const char *layout = argv[++i];
            controller.getSettings().setDisplayLayout(strcmp(layout, "pure") == 0      ? DISPLAY_LAYOUT_PURE_ADAPTIVE
                                                      : strcmp(layout, "kinetic") == 0 ? DISPLAY_LAYOUT_KINETIC_ACCENT
                                                                                       : DISPLAY_LAYOUT_STOCK);
        }
        // `--kinetic-motion static|animated`
        if (strcmp(argv[i], "--kinetic-motion") == 0 && i + 1 < argc)
            controller.getSettings().setKineticAnimated(strcmp(argv[++i], "animated") == 0);
        if (strcmp(argv[i], "--script") == 0 && i + 1 < argc)
            script = loadScript(argv[++i]);
        if (strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            shotPath = argv[++i];
            if (i + 1 < argc)
                shotDelayMs = strtoul(argv[i + 1], nullptr, 10);
        }
    }

    controller.setup(); // builds the UI, installs the SDL driver, marks screen ready

    // The sim has a real network (the WebUI is reachable), so present as Wi-Fi
    // connected: seeding credentials sends setupWifi() down the STA path, and the
    // WiFi shim's begin() reports WL_CONNECTED. This makes the standby screen show
    // the clock and Wi-Fi icon (and avoids captive-portal AP mode). Seed only once.
    Settings &settings = controller.getSettings();
    if (apMode) {
        settings.setWifiSsid(""); // also drops credentials saved by an earlier run; the next normal run re-seeds
        settings.setWifiPassword("");
    } else {
        if (settings.getWifiSsid().isEmpty())
            settings.setWifiSsid("GaggiMate-Sim");
        if (settings.getWifiPassword().isEmpty())
            settings.setWifiPassword("simulator");
    }

    SdlDriver *drv = SdlDriver::getInstance();
    IDisplayUI *ui = controller.getUI();
    const unsigned long start = millis();
    bool shotTaken = false;
    size_t scriptIndex = 0;

    while (!drv->shouldQuit()) {
        controller.loop();      // connection lifecycle, comms pump, plugins
        controller.loopLogic(); // process + control logic (normally a FreeRTOS task)

        // Shot history sampling normally runs in its own FreeRTOS task (a no-op in
        // the sim), so drive record() here at its native cadence.
        {
            static unsigned long lastShotSample = 0;
            if (millis() - lastShotSample >= SHOT_LOG_SAMPLE_INTERVAL_MS) {
                lastShotSample = millis();
                ShotHistory.record();
            }
        }

        if (ui) {
            ui->loop();
            ui->loopProfiles();
        }
        gm_web_pump(); // service the embedded WebUI HTTP/WS server

        // Delete-all runs on its own task on the device (a no-op in the sim), so run it here
        if (ShotHistory.isDeleteAllInProgress()) {
            ShotHistory.runDeleteAll();
        }

        // Settings persistence normally runs in a deferred save task (a no-op in the
        // sim), so flush dirty settings to NVS periodically. save(true) is a cheap
        // no-op when nothing changed.
        {
            static unsigned long lastSave = 0;
            if (millis() - lastSave >= 2000) {
                lastSave = millis();
                controller.getSettings().save(true);
            }
        }

        // Simulated Bluetooth scale: feed the weight chosen with keys 0/3/4/5/6 into the controller like a
        // real scale would, settling over a few readings.
        {
            static unsigned long lastScale = 0;
            static float scaleWeight = 0.0f;
            if (g_simScaleTarget >= 0.0f && millis() - lastScale >= 100) {
                lastScale = millis();
                const float net = g_simScaleTarget - g_simScaleOffset; // what the scale displays after its last tare
                scaleWeight += (net - scaleWeight) * 0.35f;
                if (fabsf(net - scaleWeight) < 0.05f)
                    scaleWeight = net;
                controller.onVolumetricMeasurement(scaleWeight, VolumetricMeasurementSource::BLUETOOTH);
            }
        }

        drv->pumpAndRender();

        bool quit = false;
        while (scriptIndex < script.size() && millis() - start >= script[scriptIndex].at) {
            const ScriptStep &step = script[scriptIndex++];
            if (step.cmd == "down" || step.cmd == "move" || step.cmd == "up")
                SdlDriver::setPointer(std::stoi(step.args[0]), std::stoi(step.args[1]), step.cmd != "up");
            else if (step.cmd == "scale")
                g_simScaleTarget = std::stof(step.args[0]);
            else if (step.cmd == "shot")
                drv->screenshot(step.args[0].c_str());
            else if (step.cmd == "quit")
                quit = true;
        }
        if (quit)
            break;

        if (shotPath && !shotTaken && millis() - start >= shotDelayMs) {
            drv->screenshot(shotPath);
            shotTaken = true;
            break;
        }
        delay(5);
    }
    return 0;
}
