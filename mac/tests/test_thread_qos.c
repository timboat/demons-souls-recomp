/* include/ps3emu/thread_qos.h: which threads ask for user-interactive QoS (NOTES fix 346), and on macOS that
 * ps3_thread_name() really gives it to them and to no other thread, and that DES_MAC_QOS=0 turns it off. */
#include <stdio.h>
#include <stdlib.h>
#include "ps3emu/thread_qos.h"

static int bad;
#define CHECK(x) do { if (!(x)) { bad++; fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); } } while (0)

#if defined(__APPLE__)
#include "ps3emu/thread_name.h"
static void* named(void* name)
{
    ps3_thread_name("%s", (const char*)name);
    qos_class_t q = QOS_CLASS_UNSPECIFIED;
    int rel = 0;
    CHECK(pthread_get_qos_class_np(pthread_self(), &q, &rel) == 0);
    return (void*)(size_t)q;
}
static size_t qos_of(const char* name)
{
    pthread_t t;
    void* q = NULL;
    CHECK(pthread_create(&t, NULL, named, (void*)name) == 0);
    pthread_join(t, &q);
    return (size_t)q;
}
#endif

int main(void)
{
    static const char* const yes[] = { "ppu main", "ppu HighGraphics", "ppu ChrInsManThread::Thread",
        "ppu ChrProxyThreadMan::Thread", "ppu Havok PPU Thread", "ppu _cellsurMixerMain", "rsx render",
        "spu job", "spu group:0", "spurs jc 3", "spurs kernel", "spurs pm", "raw spu" };
    static const char* const no[] = { "", "main", "ppu ", "ppu main2", "ppu Core.Res.FileLoader",
        "ppu Core.Res.Decompressor", "ppu DsTrophyMan::AsyncUpdateThread", "ppu SLSession", "ppu HG_Watchdog",
        "audio mix", "lv2 timer", "rsx gpu warm", "spu-hle group:0" };
    for (size_t i = 0; i < sizeof yes / sizeof *yes; i++) CHECK(ps3_thread_frame_critical(yes[i]));
    for (size_t i = 0; i < sizeof no / sizeof *no; i++) CHECK(!ps3_thread_frame_critical(no[i]));
#if defined(__APPLE__)
    unsetenv("DES_MAC_QOS");
    CHECK(qos_of("ppu HighGraphics") == QOS_CLASS_USER_INTERACTIVE);
    CHECK(qos_of("spu job") == QOS_CLASS_USER_INTERACTIVE);
    CHECK(qos_of("ppu Core.Res.FileLoader") != QOS_CLASS_USER_INTERACTIVE);
    CHECK(qos_of("audio mix") != QOS_CLASS_USER_INTERACTIVE);
    setenv("DES_MAC_QOS", "0", 1);
    CHECK(qos_of("ppu HighGraphics") != QOS_CLASS_USER_INTERACTIVE);
#endif
    if (!bad) puts("thread_qos: ok");
    return bad != 0;
}
