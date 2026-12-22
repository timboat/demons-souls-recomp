// android/gpu_driver_rules.h: when a player's own graphics driver is loaded on Android (NOTES fix 365). All of it is
// checked while compiling, so "clang++ -std=c++17 -fsyntax-only" is already the test.
#include "../../android/gpu_driver_rules.h"

using namespace gpu_driver;

constexpr Facts good{"custom", true, 33, true, true, ""};
constexpr Facts with(Facts f, std::string_view state) { f.state = state; return f; }

static_assert(decide(good) == Use::Custom);
static_assert(decide(with(good, "ok")) == Use::Custom);

// Off by default: any other value, on any device and in any state, is the system's driver without a word.
static_assert(decide({"", true, 33, true, true, ""}) == Use::System);
static_assert(decide({"1", true, 33, true, true, "starting"}) == Use::System);
static_assert(decide({"", false, 37, false, false, ""}) == Use::System);
static_assert(why_not(Use::System).empty() && why_not(Use::Custom).empty());

// The Pixel 10 (PowerVR, Android 17) and other devices it can never work on.
static_assert(decide({"custom", false, 37, true, true, ""}) == Use::NotAdreno);
static_assert(decide({"custom", true, 37, true, true, "ok"}) == Use::NewAndroid);
static_assert(decide({"custom", true, 36, true, true, ""}) == Use::Custom);

static_assert(decide({"custom", true, 33, false, true, ""}) == Use::NoDriver);
static_assert(decide({"custom", true, 33, true, false, ""}) == Use::NoHooks);

// A start that never reached the picture, or a driver that failed, is not tried again by itself.
static_assert(decide(with(good, "starting")) == Use::LastStart);
static_assert(decide(with(good, "starting\n")) == Use::LastStart);
static_assert(decide(with(good, "failed: it found no graphics device")) == Use::FailedBefore);

static_assert(!why_not(Use::NotAdreno).empty() && !why_not(Use::NewAndroid).empty() && !why_not(Use::NoDriver).empty() &&
              !why_not(Use::NoHooks).empty() && !why_not(Use::LastStart).empty() && !why_not(Use::FailedBefore).empty());

int main() { return 0; }
