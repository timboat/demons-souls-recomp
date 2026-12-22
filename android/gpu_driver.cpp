// A graphics driver the player chose instead of the device's own (NOTES fix 365, docs/ANDROID.md): on Adreno, Mesa's
// Turnip for instance. Off unless DES_GPU_DRIVER=custom (the first screen's "Graphics driver" row, GpuDriver.java,
// which also checks and installs the driver package). No driver comes with the app.
//
// The Vulkan renderer (rsx_vulkan_backend.c) asks ps3_vk_custom_open() for a Vulkan loader before it opens the
// system's. libadrenotools (BSD-2-Clause, docs/third_party) makes one: a second copy of Android's libvulkan that
// finds the player's file where the device's driver would be. It is a library of its own in the APK, opened here
// only when a driver is about to be used: just loading it touches Android's linker, which crashes on Android 17.
//
// Whatever goes wrong, the game starts with the system's driver and says why (a toast, the game log, and the first
// screen the next time). A crash cannot be caught, so state.txt says "starting" from before the driver is loaded
// until 300 frames were shown; a start that finds it there does not load the driver again (gpu_driver_rules.h).
// "Shown" is what Vulkan says: a driver that draws a wrong or black picture without an error passes.
#include "gpu_driver_rules.h"

#include <SDL.h>
#include <android/api-level.h>
#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <string>

extern "C" unsigned ppu_boot_frames_presented(void);        // boot_main.cpp: the game's flips, shown or not
extern "C" unsigned rsx_vulkan_backend_custom_shown(void);  // rsx_vulkan_backend.c: presents that went through

namespace {

// include/adrenotools/driver.h and priv.h, at the commit android/build_deps.sh fetches
typedef void* (*open_libvulkan_t)(int dlopen_mode, int feature_flags, const char* tmp_dir, const char* hook_dir,
                                  const char* driver_dir, const char* driver_name, const char* redirect_dir, void** mapping);
constexpr int ADRENOTOOLS_DRIVER_CUSTOM = 1 << 0;

std::string s_dir;        // <private files>/gpu_driver/ : driver/ hooks/ state.txt
std::string s_library;    // the driver's file in driver/
bool s_failed;            // given up on in this process
void* s_loader;

std::string read_text(const std::string& path) {
    std::string t;
    if (FILE* f = fopen(path.c_str(), "r")) {
        char b[2048];
        const size_t n = fread(b, 1, sizeof b, f);
        fclose(f);
        t.assign(b, n);
    }
    return t;
}

// On the disk before the driver is loaded: a driver can take the whole device down, not only the app.
bool write_state(const std::string& text) {
    const std::string to = s_dir + "state.txt", tmp = to + ".tmp";
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    bool ok = write(fd, text.data(), text.size()) == (ssize_t)text.size() && fsync(fd) == 0;
    ok = close(fd) == 0 && ok;
    if (!ok || rename(tmp.c_str(), to.c_str()) != 0) return false;
    const int d = open(s_dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);   // the new name as well
    if (d >= 0) { fsync(d); close(d); }
    return true;
}

// "key=value" from driver/driver.txt (DriverPackage.java writes it last, once the package was found good)
std::string value(const std::string& text, const char* key) {
    const std::string k = std::string("\n") + key + "=", t = "\n" + text;
    const size_t a = t.find(k);
    if (a == std::string::npos) return "";
    return t.substr(a + k.size(), t.find('\n', a + 1) - a - k.size());
}

void say(const std::string& why) {
    const std::string m = why + " The system driver is used.";
    fprintf(stderr, "[android] graphics driver: %s\n", m.c_str());
    __android_log_print(ANDROID_LOG_WARN, "DeS", "graphics driver: %s", m.c_str());
    SDL_AndroidShowToast(m.c_str(), 1 /* LENGTH_LONG */, -1, 0, 0);
}

void* watch(void*) {   // the picture is there: this driver may be used again at the next start
    while (!s_failed && (ppu_boot_frames_presented() < gpu_driver::kFramesOk ||
                         rsx_vulkan_backend_custom_shown() < gpu_driver::kFramesOk)) usleep(250000);
    if (!s_failed && write_state(std::string(gpu_driver::kOk)))
        fprintf(stderr, "[android] graphics driver: %u frames shown, the custom driver works\n", gpu_driver::kFramesOk);
    return nullptr;
}

}  // namespace

extern "C" void ps3_vk_custom_failed(const char* why) {
    if (s_failed) return;
    s_failed = true;
    write_state(std::string(gpu_driver::kFailed) + ": " + why);
    say(std::string("The custom graphics driver was not used: ") + why + ".");
}

extern "C" void* ps3_vk_custom_open(void) {
    if (s_failed) return nullptr;
    if (s_loader) return s_loader;
    const char* option = getenv("DES_GPU_DRIVER");
    const char* files = SDL_AndroidGetInternalStoragePath();
    if (!option || !files) return nullptr;
    s_dir = std::string(files) + "/gpu_driver/";
    const std::string info = read_text(s_dir + "driver/driver.txt"), state = read_text(s_dir + "state.txt");
    s_library = value(info, "library");
    const std::string hooks = s_dir + "hooks/", driver = s_dir + "driver/";
    gpu_driver::Facts f;
    f.option = option;
    f.adreno = access("/dev/kgsl-3d0", F_OK) == 0;
    f.api = android_get_device_api_level();
    f.driver = !s_library.empty() && s_library.find('/') == std::string::npos && access((driver + s_library).c_str(), R_OK) == 0;
    f.hooks = access((hooks + "libhook_impl.so").c_str(), R_OK) == 0 && access((hooks + "libmain_hook.so").c_str(), R_OK) == 0;
    f.state = state;
    const gpu_driver::Use use = gpu_driver::decide(f);
    if (use != gpu_driver::Use::Custom) {
        s_failed = true;   // nothing more to decide in this process
        if (!gpu_driver::why_not(use).empty()) say(std::string(gpu_driver::why_not(use)));
        return nullptr;
    }
    if (!write_state(std::string(gpu_driver::kStarting))) {   // without it a crash would come back at every start
        s_failed = true;
        say("The app could not write to its own storage, so the custom graphics driver was not tried.");
        return nullptr;
    }
    fprintf(stderr, "[android] graphics driver: loading %s %s (%s)\n", value(info, "name").c_str(),
            value(info, "version").c_str(), s_library.c_str());
    void* tools = dlopen("libadrenotools.so", RTLD_NOW | RTLD_LOCAL);
    const auto open_libvulkan = tools ? (open_libvulkan_t)dlsym(tools, "adrenotools_open_libvulkan") : nullptr;
    if (!open_libvulkan) {
        const char* e = dlerror();
        fprintf(stderr, "[android] graphics driver: libadrenotools.so: %s\n", e ? e : "?");
        ps3_vk_custom_failed("libadrenotools could not be loaded");
        return nullptr;
    }
    s_loader = open_libvulkan(RTLD_NOW | RTLD_LOCAL, ADRENOTOOLS_DRIVER_CUSTOM, nullptr, hooks.c_str(), driver.c_str(),
                              s_library.c_str(), nullptr, nullptr);
    if (!s_loader) {
        const char* e = dlerror();
        fprintf(stderr, "[android] graphics driver: libadrenotools: %s\n", e ? e : "no message");
        ps3_vk_custom_failed("libadrenotools could not open it");
        return nullptr;
    }
    pthread_t th;
    if (pthread_create(&th, nullptr, watch, nullptr) == 0) pthread_detach(th);
    return s_loader;
}

// libadrenotools falls back to the device's own driver without telling when the file does not load, so look at what
// is mapped. By the end of the path: /data/user/0/... shows up as /data/data/...
extern "C" int ps3_vk_custom_in_use(void) {
    const std::string want = "/gpu_driver/driver/" + s_library;
    bool found = false;
    if (FILE* f = fopen("/proc/self/maps", "r")) {
        char line[1024];
        while (!found && fgets(line, sizeof line, f)) {
            size_t n = strcspn(line, "\r\n");
            found = n >= want.size() && !memcmp(line + n - want.size(), want.data(), want.size());
        }
        fclose(f);
    }
    return found;
}
