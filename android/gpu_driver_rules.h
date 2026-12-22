// When the player's own graphics driver (gpu_driver.cpp, NOTES fix 365) may be loaded, and what is said when not.
// No Android in here: mac/tests/test_gpu_driver_rules.cpp checks it on any system.
#pragma once
#include <string_view>

namespace gpu_driver {

// Android 17 (API 37). libadrenotools finds the linker's private functions by reading libdl's machine code, and
// crashes there on Android 17 (its issue 26, open on 2026-12-21). Raise it when a fixed version is pinned.
constexpr int kFirstBadApi = 37;

// files/gpu_driver/state.txt, in the app's private storage:
//   "starting"      written just before the driver is loaded. Still there at the next start: that start never got as
//                   far as the picture (it crashed, hung, lost the device, or was closed before it)
//   "failed: ..."   it could not be used, and why. The screen's choice "Custom" removes the file (GpuDriver.java)
//   "ok"            the game made kFramesOk frames and that many pictures went to the screen without an error
constexpr std::string_view kStarting = "starting", kFailed = "failed", kOk = "ok";
constexpr unsigned kFramesOk = 300;

struct Facts {
    std::string_view option;   // DES_GPU_DRIVER; "custom" = the player's driver
    bool adreno;               // /dev/kgsl-3d0, the Adreno kernel driver
    int api;                   // Android's API level
    bool driver;               // a driver package is installed
    bool hooks;                // libadrenotools' two hook libraries are in place
    std::string_view state;    // state.txt, "" without one
};

enum class Use { System, Custom, NotAdreno, NewAndroid, NoDriver, NoHooks, LastStart, FailedBefore };

constexpr bool starts_with(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }

constexpr Use decide(const Facts& f) {
    if (f.option != "custom") return Use::System;
    if (!f.adreno) return Use::NotAdreno;
    if (f.api >= kFirstBadApi) return Use::NewAndroid;
    if (!f.driver) return Use::NoDriver;
    if (starts_with(f.state, kStarting)) return Use::LastStart;
    if (starts_with(f.state, kFailed)) return Use::FailedBefore;
    if (!f.hooks) return Use::NoHooks;
    return Use::Custom;
}

// The first half of the message; "The system driver is used." follows it. Empty: nothing to say.
constexpr std::string_view why_not(Use u) {
    switch (u) {
    case Use::NotAdreno:    return "A custom graphics driver works on Adreno graphics only, and this device has another kind.";
    case Use::NewAndroid:   return "A custom graphics driver cannot be loaded on Android 17 or newer.";
    case Use::NoDriver:     return "No custom graphics driver has been chosen yet.";
    case Use::NoHooks:      return "The parts of this app that load a custom graphics driver are missing.";
    case Use::LastStart:    return "The last start with the custom graphics driver did not get as far as the picture.";
    case Use::FailedBefore: return "The custom graphics driver did not work the last time.";
    default:                return "";
    }
}

}  // namespace gpu_driver
