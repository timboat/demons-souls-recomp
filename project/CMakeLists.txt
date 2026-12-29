cmake_minimum_required(VERSION 3.20)
project(DemonsSoulsRecomp
    VERSION 0.1.0
    LANGUAGES C CXX
    DESCRIPTION "Recompiled PS3 game project (ps3recomp)"
)

# ---------------------------------------------------------------------------
# Standards
# ---------------------------------------------------------------------------
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Prefer Ninja if available
if(NOT CMAKE_GENERATOR MATCHES "Ninja" AND NOT DEFINED ENV{CMAKE_GENERATOR})
    message(STATUS "Tip: use -G Ninja for faster builds")
endif()

# ---------------------------------------------------------------------------
# The two directories this project is built from
# ---------------------------------------------------------------------------
# PS3RECOMP_DIR is the toolkit checkout: include/, runtime/, libs/, tools/.
# RECOMP_DIR is where the lifter's output for THIS game lives. They are
# separate on purpose -- a port keeps its generated code in its own tree and
# points at whatever toolkit checkout it is building against:
#
#   cmake -B build -G Ninja \
#         -DPS3RECOMP_DIR=/path/to/ps3recomp \
#         -DRECOMP_DIR=/path/to/my_game/recompiled
#
if(NOT DEFINED PS3RECOMP_DIR)
    # Default: this project is still sitting inside ps3recomp/templates/project/
    get_filename_component(PS3RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../" ABSOLUTE)
endif()
get_filename_component(PS3RECOMP_DIR "${PS3RECOMP_DIR}" ABSOLUTE)

set(RECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/recompiled" CACHE PATH
    "Directory holding the lifter's output: ppu_recomp.h and the lifted sources")
get_filename_component(RECOMP_DIR "${RECOMP_DIR}" ABSOLUTE)

message(STATUS "ps3recomp SDK:   ${PS3RECOMP_DIR}")
message(STATUS "Lifted output:   ${RECOMP_DIR}")

if(NOT EXISTS "${RECOMP_DIR}/ppu_recomp.h")
    message(FATAL_ERROR
        "No ppu_recomp.h in ${RECOMP_DIR}.\n"
        "That header and the lifted sources beside it are what "
        "tools/ppu_lifter.py writes. Run the lifter, drop its output there, "
        "or point -DRECOMP_DIR= at wherever it already is.")
endif()

# DS_LIFT_OPT: build from tools/lift_opt.py's rewrite of the lifted PPU code (a copy under the build
# folder, so port/recompiled stays what the lifter plus patches/lifted-code*.patch made, for
# patch_sync). The passes are listed in that script; DS_LIFT_OPT_PASSES picks a subset.
# On for a Windows host (NOTES fix 324) and for macOS on arm64 (fix 346); setup/build.py and mac/rebuild.sh pass the same
# values, DES_LIFT_OPT=0 turns it off.
set(DS_MAC_ARM64 OFF)
if(APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$")
    set(DS_MAC_ARM64 ON)
endif()
if((CMAKE_HOST_WIN32 AND WIN32 AND NOT ANDROID) OR DS_MAC_ARM64)
    set(DS_LIFT_OPT_DEFAULT ON)
else()
    set(DS_LIFT_OPT_DEFAULT OFF)
endif()
option(DS_LIFT_OPT "Optimise the lifted PPU code with tools/lift_opt.py" ${DS_LIFT_OPT_DEFAULT})
# The passes added for Android (NOTES fix 240: vscr, vbyte, nan, tail) are its default only; native Linux keeps the
# set it was tested with until they have been checked there.
if(ANDROID)   # vsse with NEON since fix 446
    set(DS_LIFT_OPT_PASSES_DEFAULT "drain,mem,so,cs,cr,noalias,vscr,vbyte,vsse,nan,tail")
elseif(CMAKE_HOST_WIN32 AND WIN32)   # without noalias, which gained nothing (fix 394); the same list as in setup/build.py
    set(DS_LIFT_OPT_PASSES_DEFAULT "drain,mem,so,cs,cr,vscr,vsse,nan")
elseif(DS_MAC_ARM64)   # Android's arm64 passes without noalias (fix 346)
    set(DS_LIFT_OPT_PASSES_DEFAULT "drain,mem,so,cs,cr,vscr,vbyte,nan,tail")
else()
    set(DS_LIFT_OPT_PASSES_DEFAULT "drain,mem,so,cs,cr,noalias")
endif()
set(DS_LIFT_OPT_PASSES "${DS_LIFT_OPT_PASSES_DEFAULT}" CACHE STRING "tools/lift_opt.py --passes")
set(DS_LIFT_OPT_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/../tools/lift_opt.py")
if(DS_LIFT_OPT)
    if(NOT EXISTS "${DS_LIFT_OPT_SCRIPT}")
        message(FATAL_ERROR "DS_LIFT_OPT: ${DS_LIFT_OPT_SCRIPT} is missing")
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    file(GLOB DS_LIFT_OPT_IN CONFIGURE_DEPENDS "${RECOMP_DIR}/*")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${DS_LIFT_OPT_IN} "${DS_LIFT_OPT_SCRIPT}")
    set(DS_LIFT_OPT_DIR "${CMAKE_BINARY_DIR}/lift_opt")
    # A Windows host runs it in one process: multiprocessing's workers died there at start-up (NOTES fix 240).
    set(DS_LIFT_OPT_JOBS)
    if(CMAKE_HOST_WIN32)
        set(DS_LIFT_OPT_JOBS -j 1)
    endif()
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${DS_LIFT_OPT_SCRIPT}" "${RECOMP_DIR}" "${DS_LIFT_OPT_DIR}"
                            --passes "${DS_LIFT_OPT_PASSES}" ${DS_LIFT_OPT_JOBS}
                    RESULT_VARIABLE DS_LIFT_OPT_RC OUTPUT_VARIABLE DS_LIFT_OPT_OUT ERROR_VARIABLE DS_LIFT_OPT_ERR)
    if(NOT DS_LIFT_OPT_RC EQUAL 0)
        message(FATAL_ERROR "tools/lift_opt.py failed:\n${DS_LIFT_OPT_OUT}${DS_LIFT_OPT_ERR}")
    endif()
    string(REGEX MATCH "lift_opt: [0-9]+ files, [0-9]+ written" DS_LIFT_OPT_SUMMARY "${DS_LIFT_OPT_OUT}")
    message(STATUS "Lift optimiser: ${DS_LIFT_OPT_SUMMARY} (${DS_LIFT_OPT_PASSES}) -> ${DS_LIFT_OPT_DIR}")
    set(RECOMP_DIR "${DS_LIFT_OPT_DIR}")
endif()

# The lifted translation units. A game's lift is hundreds of generated files,
# so they are globbed rather than listed; re-run CMake after a fresh lift.
file(GLOB RECOMP_SOURCES CONFIGURE_DEPENDS
    "${RECOMP_DIR}/*.c"
    "${RECOMP_DIR}/*.cpp"
)
if(NOT RECOMP_SOURCES)
    message(FATAL_ERROR
        "${RECOMP_DIR} has a ppu_recomp.h but no .c or .cpp beside it. The "
        "lifted functions and the function table live in those; without them "
        "there is nothing to run.")
endif()
list(LENGTH RECOMP_SOURCES RECOMP_SOURCE_COUNT)
message(STATUS "Lifted sources:  ${RECOMP_SOURCE_COUNT} file(s)")

# No on-demand TLS initialisation guards in C++ (docs/NOTES.md fix 123). clang-cl, like MSVC since
# VS 2019, puts a check of the CRT's __tls_guard -- and a call to __dyn_tls_on_demand_init -- in front
# of every access to an extern thread_local; the lifted code reads g_trampoline_fn after every guest
# call, so the exe carried ~870k of them. The guard is for DLLs loaded after their threads started;
# this is an exe, whose TLS callback initialises every thread when it starts.
if(MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/Zc:tlsGuards->)
endif()
# 64-byte function and loop alignment (docs/NOTES.md fix 131). Without it the speed of the SPU dispatcher and
# the lifted code moved by several percent with unrelated edits (fixes 129 + 130 together: -4 to -6% at Latria,
# each alone about -1%), from where the linker happened to place hot code. Costs ~3.6 MB of padding.
if(MSVC AND CMAKE_C_COMPILER_ID MATCHES "Clang")
    add_compile_options(/clang:-falign-functions=64 /clang:-falign-loops=64)
endif()
# The native Linux build (clang driver) gets the same alignment, and so does Android (the NDK's clang;
# CMAKE_SYSTEM_NAME is "Android" there).
if((CMAKE_SYSTEM_NAME STREQUAL "Linux" OR ANDROID) AND CMAKE_C_COMPILER_ID MATCHES "Clang")
    add_compile_options(-falign-functions=64 -falign-loops=64)
endif()

# ---------------------------------------------------------------------------
# ps3recomp runtime library
# ---------------------------------------------------------------------------
# Built from source as a subdirectory rather than imported as a prebuilt
# archive. A static library carries none of its own link requirements, so an
# imported one arrives without SDL2, pthreads, the Metal frameworks or the
# Winsock/XInput imports -- the link then fails on every platform for a
# different reason. add_subdirectory hands all of that over with the target.
# Android: the game is a shared library SDLActivity loads, so only SDL_main (android/android_main.cpp)
# is exported; everything else, the runtime library's objects included, stays hidden.
if(ANDROID)
    set(CMAKE_C_VISIBILITY_PRESET hidden)
    set(CMAKE_CXX_VISIBILITY_PRESET hidden)
    set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
endif()
add_subdirectory("${PS3RECOMP_DIR}" "${CMAKE_BINARY_DIR}/ps3recomp_sdk"
                 EXCLUDE_FROM_ALL)

# ---------------------------------------------------------------------------
# The HLE NID table
# ---------------------------------------------------------------------------
# Maps each firmware import NID onto the handler in the runtime that answers
# it. A port may keep a hand-curated one beside its lift; otherwise generate
# the canonical every-module table, which is what the toolkit's own boot
# harness uses.
if(EXISTS "${RECOMP_DIR}/ppu_hle_nids.cpp")
    set(HLE_NID_TABLE "${RECOMP_DIR}/ppu_hle_nids.cpp")
    message(STATUS "HLE NID table:   ${HLE_NID_TABLE}")
else()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(HLE_NID_TABLE "${CMAKE_CURRENT_BINARY_DIR}/ppu_hle_nids.cpp")
    # The generator discovers handlers from library definitions. Rebuild when
    # an existing module changes, and reconfigure when a new module is added.
    file(GLOB_RECURSE HLE_NID_SOURCES CONFIGURE_DEPENDS
        "${PS3RECOMP_DIR}/libs/*.c")
    # A removed input cannot make the output older than a remaining dependency.
    # Track the list itself so deletions also remove stale handler references.
    set(HLE_NID_SOURCE_LIST "${CMAKE_CURRENT_BINARY_DIR}/hle_nid_sources.txt")
    file(GENERATE OUTPUT "${HLE_NID_SOURCE_LIST}" CONTENT "${HLE_NID_SOURCES}\n")
    add_custom_command(
        OUTPUT "${HLE_NID_TABLE}"
        COMMAND "${Python3_EXECUTABLE}"
                "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                --out "${HLE_NID_TABLE}" --all
        DEPENDS "${PS3RECOMP_DIR}/tools/gen_hle_nids.py"
                "${PS3RECOMP_DIR}/tools/nid_database.py"
                ${HLE_NID_SOURCES} "${HLE_NID_SOURCE_LIST}"
        COMMENT "Generating the HLE NID -> handler table")
    message(STATUS "HLE NID table:   generated (every module)")
endif()

# ---------------------------------------------------------------------------
# The game executable
# ---------------------------------------------------------------------------
# The PPU boot scaffold is compiled here rather than taken from the runtime
# library: every one of these files #includes the lifter's per-game
# ppu_recomp.h, so they can only be built against a particular lift.
set(PS3RECOMP_SCAFFOLD
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_loader.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_hle.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_fs.cpp"
    "${PS3RECOMP_DIR}/runtime/ppu/ppu_sysprx.cpp"
)

# ---------------------------------------------------------------------------
# Lifted SPU images (optional)
# ---------------------------------------------------------------------------
# A title that runs SPU work gets its images lifted into <SPU_DIR>/<image>/ by
# tools/spu_lifter.py, with a registration TU generated by
# tools/build_spu_workloads.py. cellSpurs dispatches them by content
# fingerprint, so the generated table is keyed to the images THIS build ships:
# a table generated from another release registers signatures that can never
# match, which is worse than shipping none. Both the table and the job-module
# registry self-register from constructors and are therefore optional -- a tree
# that has not lifted its SPU images yet configures and links without them.
set(SPU_DIR "${CMAKE_CURRENT_SOURCE_DIR}/spu" CACHE PATH
    "Directory holding the lifted SPU images (<SPU_DIR>/<image>/spu_recomp.c)")
option(PORT_ENABLE_SPU "Compile and register the title's lifted SPU images" ON)

set(PORT_SPU_INPUTS "" CACHE STRING
    "Input files to scan for all embedded SPU ELF programs (semicolon-separated decrypted ELF/PRX/data paths)")
set(SPU_SOURCES "")
if(PORT_ENABLE_SPU AND PORT_SPU_INPUTS)
    include("${PS3RECOMP_DIR}/cmake/PS3RecompSPU.cmake")
    ps3recomp_generate_spu("${CMAKE_CURRENT_BINARY_DIR}/generated_spu" ${PORT_SPU_INPUTS})
    list(APPEND SPU_SOURCES ${SPU_GENERATED_SOURCES}
         "${PS3RECOMP_DIR}/runtime/spu/spu_dispatch_mt.c")
elseif(PORT_ENABLE_SPU)
    file(GLOB SPU_LIFTED CONFIGURE_DEPENDS "${SPU_DIR}/*/spu_recomp.c")
    # NOTES fix 374: DS_SPU_REGIONS = ON (the physics images 6, 7 and 8) or a list of image numbers: those images are
    # compiled from tools/spu_regions.py's copy under the build folder (their loops with the SPU registers in locals).
    # Read at configure time, so run CMake again after a fresh lift. OFF until it is measured.
    set(DS_SPU_REGIONS "OFF" CACHE STRING "SPU images whose loops tools/spu_regions.py rewrites: OFF, ON or e.g. 6,7,8")
    set(DS_SPU_REGIONS_BLOCKS "0" CACHE STRING "also rewrite straight SPU blocks of this many statements or more (0 = none)")
    option(DS_SPU_REGIONS_CHECK "a test build: compare the rewritten SPU loops with the lifted ones while playing" OFF)
    if(SPU_LIFTED AND DS_SPU_REGIONS AND NOT DS_SPU_REGIONS STREQUAL "OFF")
        if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
            message(FATAL_ERROR "DS_SPU_REGIONS needs clang (musttail)")
        endif()
        set(DS_RG_IMAGES "${DS_SPU_REGIONS}")
        if(DS_RG_IMAGES MATCHES "^(ON|1|TRUE|YES)$")
            set(DS_RG_IMAGES "6,7,8")
        endif()
        string(REPLACE ";" "," DS_RG_IMAGES "${DS_RG_IMAGES}")
        set(DS_RG_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/../tools/spu_regions.py")
        set(DS_RG_DIR "${CMAKE_BINARY_DIR}/spu_opt")
        set(DS_RG_CHECK)
        if(DS_SPU_REGIONS_CHECK)
            set(DS_RG_CHECK --check)
        endif()
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        execute_process(COMMAND "${Python3_EXECUTABLE}" "${DS_RG_SCRIPT}" "${SPU_DIR}" "${DS_RG_DIR}"
                                --images "${DS_RG_IMAGES}" --blocks "${DS_SPU_REGIONS_BLOCKS}" ${DS_RG_CHECK}
                        RESULT_VARIABLE DS_RG_RC OUTPUT_VARIABLE DS_RG_OUT ERROR_VARIABLE DS_RG_ERR)
        if(NOT DS_RG_RC EQUAL 0)
            message(FATAL_ERROR "tools/spu_regions.py failed:\n${DS_RG_OUT}${DS_RG_ERR}")
        endif()
        string(STRIP "${DS_RG_OUT}" DS_RG_OUT)
        message(STATUS "${DS_RG_OUT}")
        set(DS_RG_LIST "")
        foreach(f IN LISTS SPU_LIFTED)
            get_filename_component(d "${f}" DIRECTORY)
            get_filename_component(d "${d}" NAME)
            if(EXISTS "${DS_RG_DIR}/${d}/spu_recomp.c")
                set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${f}" "${DS_RG_SCRIPT}")
                list(APPEND DS_RG_LIST "${DS_RG_DIR}/${d}/spu_recomp.c")
            else()
                list(APPEND DS_RG_LIST "${f}")
            endif()
        endforeach()
        set(SPU_LIFTED ${DS_RG_LIST})
    endif()
    if(SPU_LIFTED)
        list(LENGTH SPU_LIFTED SPU_IMAGE_COUNT)
        message(STATUS "Lifted SPU:      ${SPU_IMAGE_COUNT} image(s)")
        # The musttail indirect-branch fast path. Excluded from the runtime
        # library on purpose (see the SDK root CMakeLists): it must be built
        # here, by clang, or the tail call degrades to a plain call and a guest
        # loop that branches indirectly walks the thread stack off its guard
        # page a few thousand iterations in.
        list(APPEND SPU_SOURCES ${SPU_LIFTED}
             "${PS3RECOMP_DIR}/runtime/spu/spu_dispatch_mt.c")
        # Generated beside the lift; each is present only once its generator
        # has been run, so each is included only if it is actually here.
        foreach(gen IN ITEMS spu_workloads.c jobmods_register.c taskset_policy_bytes.c)
            if(EXISTS "${SPU_DIR}/${gen}")
                list(APPEND SPU_SOURCES "${SPU_DIR}/${gen}")
            else()
                message(STATUS "  (no ${gen} -- not registered)")
            endif()
        endforeach()
    else()
        message(STATUS "Lifted SPU:      none found in ${SPU_DIR}")
    endif()
endif()

# The toolkit's fully-instrumented runner (hang watchdog that dumps every
# thread's stack at 8s/15s -- WATCHDOG_AT="a,b" moves them -- crash filter,
# PS3_GUEST_PROF sampler) instead of the template's lean main.cpp.
option(DS_BOOT_HARNESS "Build with runtime/ppu/tests/boot_main.cpp" OFF)
option(DS_AVX2 "Build the lifted SPU code for AVX2 (setup/build.py turns it off on CPUs without it)" ON)
# NOTES fix 324: optional (off by default, setup/build.py DES_MARCH=1): the lifted PPU + SPU code (clang-cl on Windows) is
# compiled for x86-64-v3 (AVX2, BMI1/2, FMA, F16C, LZCNT, MOVBE) and without errno from libm calls. It measured the same
# as the baseline build. -ffp-contract=off stays: v3 turns FMA on, and a fused a*b+c would round
# once where the guest rounds twice.
# boot_main.cpp then refuses to start the exe on a CPU without it (DS_REQUIRE_V3). Only the lifted code and the SPU code
# get it, never project/ or the runtime library, so that start-up check always runs on any x86-64 CPU first.
option(DS_MARCH_V3 "Build the lifted PPU/SPU code for x86-64-v3 (clang-cl)" OFF)
set(DS_V3_FLAGS "")
if(DS_MARCH_V3 AND DS_AVX2 AND MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(DS_V3_FLAGS "/clang:-march=x86-64-v3;/clang:-ffp-contract=off;/clang:-fno-math-errno")
    message(STATUS "x86-64-v3:       lifted PPU + SPU code")
endif()
# NOTES fix 374: SPU single precision with the CPU at round toward zero (runtime/spu/spu_x86_rz.h) in place of the
# widened exact forms; the same bits, fewer instructions. x86-64 with AVX2 + FMA3 only; boot_main.cpp then refuses to
# start on a CPU without FMA (DS_REQUIRE_FMA). All off until measured; at most one of them:
#   DS_SPU_RZ_ONLY    the build to ship: only the new forms are in the SPU code
#   DS_SPU_RZ_SELECT  both forms in one exe, SPU_FLOAT_RZ=1 at run time picks the new ones (a branch at every op, so
#                     this is for finding a fault, not for timing)
#   DS_SPU_RZ_CHECK   the new forms, every 7th op of a thread also done the exact way and compared (slow)
option(DS_SPU_RZ_ONLY "SPU floats: round toward zero mode only" OFF)
option(DS_SPU_RZ_SELECT "SPU floats: both forms, SPU_FLOAT_RZ=1 at run time" OFF)
option(DS_SPU_RZ_CHECK "SPU floats: round toward zero mode, compared with the exact forms while playing" OFF)
set(DS_SPU_RZ_DEF "")
if(DS_SPU_RZ_CHECK)
    set(DS_SPU_RZ_DEF SPU_FLOAT_RZ_CHECK)
elseif(DS_SPU_RZ_SELECT)
    set(DS_SPU_RZ_DEF SPU_X86_RZ)
elseif(DS_SPU_RZ_ONLY)
    set(DS_SPU_RZ_DEF SPU_FLOAT_RZ_ONLY)
endif()
if(DS_SPU_RZ_DEF AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$" AND CMAKE_C_COMPILER_ID MATCHES "Clang")
    # NOTES fix 443: arm64 (runtime/spu/spu_helpers.h). FPCR does what MXCSR does there and fused multiply-add is in the
    # base instruction set, so no option and no start-up check. Both forms are in every normal build (SPU_FLOAT_RZ=1), so
    # _SELECT is that. Only the lifted images get the define: the interpreter keeps both forms and follows the mode.
    if(DS_SPU_RZ_SELECT)
        set(DS_SPU_RZ_DEF "")
    endif()
    set(DS_SPU_RZ_OPTS "")
    message(STATUS "SPU floats:      round toward zero mode, arm64 (${DS_SPU_RZ_DEF})")
elseif(DS_SPU_RZ_DEF)
    if(NOT DS_AVX2 OR NOT CMAKE_C_COMPILER_ID MATCHES "Clang" OR NOT (MSVC OR CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$"))
        message(WARNING "DS_SPU_RZ_*: needs clang, x86-64 and DS_AVX2=ON; the exact forms are built")
        set(DS_SPU_RZ_DEF "")
    else()
        if(MSVC)
            set(DS_SPU_RZ_OPTS "-mavx2;-mfma;/clang:-ffp-contract=off")
        else()
            set(DS_SPU_RZ_OPTS "-mavx2;-mfma;-ffp-contract=off")
        endif()
        message(STATUS "SPU floats:      round toward zero mode (${DS_SPU_RZ_DEF})")
        # The mode switch and the interpreter live in the runtime library: they must be built the same way.
        set_property(SOURCE "${PS3RECOMP_DIR}/runtime/spu/spu_channels.c" "${PS3RECOMP_DIR}/runtime/spu/spu_interp.c"
                     DIRECTORY "${PS3RECOMP_DIR}" APPEND PROPERTY COMPILE_OPTIONS ${DS_SPU_RZ_OPTS})
        set_property(SOURCE "${PS3RECOMP_DIR}/runtime/spu/spu_channels.c" "${PS3RECOMP_DIR}/runtime/spu/spu_interp.c"
                     DIRECTORY "${PS3RECOMP_DIR}" APPEND PROPERTY COMPILE_DEFINITIONS ${DS_SPU_RZ_DEF})
    endif()
endif()
# NOTES fix 442: the lifted SPU code without the local store's debug probes (SPU_LS_WATCH, SPU_LS_LOWREAD, SPU_SMC_WATCH,
# SPU_WWS_PROBE): a load and a branch less at every local store access. The runtime library's own accesses keep them.
if(ANDROID)
    set(DS_SPU_LS_NODIAG_DEFAULT ON)
else()
    set(DS_SPU_LS_NODIAG_DEFAULT OFF)
endif()
option(DS_SPU_LS_NODIAG "No local store debug probes in the lifted SPU code" ${DS_SPU_LS_NODIAG_DEFAULT})
set(DS_SPU_LS_DEF "")
if(DS_SPU_LS_NODIAG)
    set(DS_SPU_LS_DEF SPU_LS_NODIAG)
endif()
# The short arm64 forms of the SPU helpers (spu_helpers.h SPU_NEON_LEAN) and the direct way to the local store
# (SPU_LS_OWN_STORE: no lifted code runs on a raw SPU, the game creates none; spu_raw.c refuses to start one). OFF = as before.
option(DS_SPU_LEAN "arm64: short forms of the SPU helpers in the lifted SPU code" ON)
if(ANDROID AND DS_SPU_LEAN AND DS_SPU_LS_NODIAG)
    list(APPEND DS_SPU_LS_DEF SPU_LS_OWN_STORE)
    set_property(SOURCE "${PS3RECOMP_DIR}/runtime/spu/spu_raw.c" DIRECTORY "${PS3RECOMP_DIR}"
                 APPEND PROPERTY COMPILE_DEFINITIONS SPU_LS_OWN_STORE)
elseif(NOT DS_SPU_LEAN)
    list(APPEND DS_SPU_LS_DEF SPU_NEON_FULL)
endif()
if(DS_BOOT_HARNESS)
    set(DS_RUNNER "${PS3RECOMP_DIR}/runtime/ppu/tests/boot_main.cpp")
else()
    set(DS_RUNNER main.cpp)
endif()

# Android: a shared library (libmain.so, the name SDLActivity loads) instead of an executable, entered
# through SDL_main in android/android_main.cpp, which sets up the environment play.sh would and calls the
# runner's main -- renamed ds_boot_main there so SDL_main is the only entry point.
set(DS_SOURCES
    ${DS_RUNNER}
    stubs.cpp
    ds_guest_setjmp.cpp   # fix 101: guest setjmp/longjmp through host setjmp/longjmp
    ds_boss_rush.cpp   # boss rush mode: timer, splits, starting souls (DES_BOSS_RUSH)
    ds_trophies.cpp    # the trophy popup and the Platinum award (fix 227)
    ds_modmenu.cpp   # in-game mod menu (DES_MODMENU=1): settings, menu state machine, CPU overlay
    ds_modmenu_ui.cpp   # the mod menu's UI toolkit: TrueType text (stb_truetype) + panel drawing, pure CPU
    ds_modmenu_world.cpp   # the mod menu's Teleport page: guest calls, safe-to-act, queue (pure part: ds_modmenu_world.h)
    ds_modmenu_items.cpp   # the mod menu's Items page: give via AddInventoryItem, inventory read-back (pure part: ds_modmenu_items.h)
    ds_modmenu_spawnpage.cpp   # the mod menu's Spawn page: clone a placed enemy part with the game's creators (pure part: ds_modmenu_spawnpage.h)
    ds_debugmenu.cpp   # the game's own debug menus (DES_DEBUG_MENU, DES_DEBUG_TITLE), no saving in developer maps
    ds_modmenu_spawn.cpp   # spawn research spike: live character list dump (DES_MODMENU_TEST_SPAWN)
    ds_settings.cpp   # in-game Settings menu (NOTES 497): state, start rule, menu_settings.ini (pure part: ds_settings_model.h)
    ds_settings_ui.cpp   # its look: layout, drawing, hit test, pure CPU
    ds_settings_art.cpp   # its art and font, read from the player's own game files
    ds_settings_play.cpp   # rate and play switches between the menu and the lifted code
    ds_break_test.cpp   # fixes 363, 366: breakable objects: debris lines in the perf log, DES_DEBRIS_LOD, DES_BREAK_AT and DES_BOOM_AT (tests); effects in the test area 99
    ds_break_native.cpp   # fix 373: native code for the costly parts of a big break (DES_BREAK_NATIVE, DES_BREAK_SPREAD), off by default
    ds_phys_native.cpp   # fix 376: Havok's broadphase update and the sort of the pairs natively (DES_PHYS_NATIVE)
    ds_mopp_native.cpp   # fix 462: Havok's query of a mesh natively (DES_PHYS_MOPP, off)
    ds_draw_native.cpp   # fix 372: HighGraphics' bone palette, pose and constant upload natively (DES_DRAW_NATIVE, off)
    ds_pc_defaults.cpp   # fix 482: the speed switches a player on Windows or native Linux gets without setting them (DES_SPEED=0 = none)
    ds_freeze.cpp   # the freeze recorder: who waits for what when the game stands still (DES_FREEZE_LOG, on for Android)
    ds_lock_native.cpp   # fix 375: the lock of Havok's job queue in turn, waking its SPU threads (DES_LOCK_TICKET, DES_JOBS_WAKE; DES_JOBS_ORDER, off)
    ds_fx_spu.cpp   # fix 377: the two hot particle functions of SPU images 2 to 5 natively (DES_FX_SPU, off)
    ds_fx_native.cpp   # fix 377: HighGraphics' own particle vertices natively (DES_FX_NATIVE, off)
    ds_coop.cpp   # co-op step 1: summon between two copies through a key file (DES_COOP)
    ds_coop_server.cpp   # co-op Host / Join: the host's built-in server, the guest's line to it
    ds_upnp.cpp   # co-op Host / Join: ask the host's router to forward the co-op ports (UPnP IGD / NAT-PMP)
    ds_joincode.cpp   # co-op join codes: the host's address as four words
    ${PS3RECOMP_SCAFFOLD}
    ${HLE_NID_TABLE}
    ${RECOMP_SOURCES}
    ${SPU_SOURCES}
)
if(DS_V3_FLAGS)   # boot_main.cpp's start-up check for the CPU the lifted code needs
    set_property(SOURCE ${DS_RUNNER} APPEND PROPERTY COMPILE_DEFINITIONS DS_REQUIRE_V3)
endif()
if(DS_SPU_RZ_DEF AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")   # and for the FMA the round-toward-zero SPU code needs
    set_property(SOURCE ${DS_RUNNER} APPEND PROPERTY COMPILE_DEFINITIONS DS_REQUIRE_FMA)
endif()
# the mod menu's text uses stb_truetype.h (public domain), which lives with the font library
set_source_files_properties(ds_modmenu_ui.cpp PROPERTIES INCLUDE_DIRECTORIES "${PS3RECOMP_DIR}/libs/font")
# the Settings menu: the same, and stb_image.h (public domain) of the codec library
set_source_files_properties(ds_settings_ui.cpp ds_settings_art.cpp PROPERTIES INCLUDE_DIRECTORIES "${PS3RECOMP_DIR}/libs/font;${PS3RECOMP_DIR}/libs/codec")
if(ANDROID)
    add_library(${PROJECT_NAME} SHARED "${CMAKE_CURRENT_SOURCE_DIR}/../android/android_main.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../android/perf_recorder.cpp"               # fix 364
        "${CMAKE_CURRENT_SOURCE_DIR}/../android/gpu_driver.cpp" ${DS_SOURCES})   # gpu_driver: fix 365
    set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME main)
    set_source_files_properties(${DS_RUNNER} PROPERTIES COMPILE_DEFINITIONS "main=ds_boot_main")
else()
    add_executable(${PROJECT_NAME} ${DS_SOURCES})
endif()
# The mod menu calls a few US-lift functions through weak references (null when the lift has none: another region).
# ELF takes that as it is; ld64 refuses an undefined weak symbol unless it is named with -U.
if(APPLE)
    foreach(a 004142A8 0033BBB8 00451430 00273BE0 00720F80 00447748 0043FC58 004449F8 002997A8 002999C8 00272E28 00295EC0 00296008)
        target_link_options(${PROJECT_NAME} PRIVATE "LINKER:-U,__Z13func_${a}P11ppu_context")
    endforeach()
endif()

# The lifted SPU sources use bare #include "spu_context.h". Scope that include
# directory (and their flags) to those TUs alone: adding it to the whole target
# changes the compile command of every lifted PPU TU, and those are large enough
# that the needless rebuild is measured in tens of minutes.
#   SPU_USE_DISPATCH_MT -- route SPU_IB_DISPATCH through the musttail path.
#   -O2                 -- the target-wide -O1 exists for the huge PPU TUs; the
#                          SPU sources are small and decode-hot, so they get
#                          full optimization. The last -O on the line wins.
if(SPU_SOURCES)
    set_source_files_properties(${SPU_SOURCES} PROPERTIES
        INCLUDE_DIRECTORIES "${PS3RECOMP_DIR}/runtime/spu"
        COMPILE_DEFINITIONS "SPU_USE_DISPATCH_MT;${DS_SPU_RZ_DEF};${DS_SPU_LS_DEF}")
    if(NOT MSVC OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        # /GS-: no stack cookies in the lifted SPU code (355 checks in the
        # command dispatcher alone). -msse4.1: the runtime library is built
        # with it, these sources were not, so every SPU helper with an SSE
        # form (shufb above all) compiled to its byte-loop fallback here.
        # NOTES fix 34. -mavx2 (fix 36): spu_helpers.h's vector paths for the
        # SPU float ops (fa/fm/fma..., estimates, conversions) need __AVX2__;
        # without it every lane went through the exact scalar emulation. No
        # -mfma, so no new multiply-add contraction. DS_AVX2=OFF (build.py picks
        # it on a CPU without AVX2) keeps the exact scalar paths: ~2 fps slower
        # in the heaviest area, otherwise the same. An AVX2 build stops with a
        # message on a CPU without it (PS3_REQUIRE_AVX2 in PLAY.bat).
        # The native macOS / Linux build (clang or gcc driver) spells /GS- as
        # -fno-stack-protector and gets the x86 flags only on an x86 host:
        # on arm64, spu_helpers.h takes its exact scalar paths.
        if(MSVC)
            set(DS_SPU_OPTS "-O2;/GS-;-msse4.1")
        else()
            set(DS_SPU_OPTS "-O2;-fno-stack-protector")
        endif()
        set(DS_SPU_X86 OFF)
        if(MSVC OR CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
            set(DS_SPU_X86 ON)
        endif()
        if(DS_SPU_X86 AND NOT MSVC)
            list(APPEND DS_SPU_OPTS "-msse4.1")
        endif()
        if(DS_AVX2 AND DS_SPU_X86)
            list(APPEND DS_SPU_OPTS "-mavx2")
        endif()
        list(APPEND DS_SPU_OPTS ${DS_V3_FLAGS})
        if(DS_SPU_RZ_DEF)
            list(APPEND DS_SPU_OPTS ${DS_SPU_RZ_OPTS})
        endif()
        set_source_files_properties(${SPU_SOURCES} PROPERTIES COMPILE_OPTIONS "${DS_SPU_OPTS}")
    endif()
endif()

# app.rc carries the icon, the version block and the manifest, and needs a
# resource compiler. Listing it as a source on a host that has none is not a
# link error, it is a "no rule to make" for a file nothing can consume.
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/app.rc")
    target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/app.rc")
endif()

target_include_directories(${PROJECT_NAME} PRIVATE
    "${RECOMP_DIR}"                            # the generated ppu_recomp.h
    "${PS3RECOMP_DIR}/include"
    "${PS3RECOMP_DIR}/runtime/ppu"
    "${PS3RECOMP_DIR}/runtime/spu"
    "${PS3RECOMP_DIR}/runtime/memory"
    "${PS3RECOMP_DIR}/runtime/syscalls"
    "${PS3RECOMP_DIR}/runtime/platform"        # win32_compat.h and friends
    "${PS3RECOMP_DIR}/libs/video"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ps3recomp_runtime
)

# Android: liblog (__android_log_print) and libandroid; 16 KB pages (Android 15+ devices may run with
# them, and Play requires it); no undefined symbols left for the loader to find at run time.
if(ANDROID)
    find_package(SDL2 REQUIRED)   # android_main.cpp: SDL_AndroidGetExternalStoragePath
    target_link_libraries(${PROJECT_NAME} PRIVATE SDL2::SDL2 android log)
    target_link_options(${PROJECT_NAME} PRIVATE
        -Wl,-z,max-page-size=16384 -Wl,--no-undefined -Wl,--exclude-libs,ALL)
endif()

# The runtime is C++, and on Apple also Objective-C. Letting CMake infer the
# link language from the generated C would leave the C++ standard library out.
set_target_properties(${PROJECT_NAME} PROPERTIES LINKER_LANGUAGE CXX)

# Windows system import libraries. dbghelp symbolizes crash-handler addresses
# against the PDB, user32 and gdi32 are what the backend's window and its GDI
# present are made of, and winmm is timeBeginPeriod. None of the four names
# anything a POSIX linker can find; the D3D12 backend's own imports come in
# through the #pragma comment(lib) in libs/video/rsx_d3d12_backend.c.
if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE
        dbghelp
        user32
        gdi32
        winmm
    )
endif()

# ---------------------------------------------------------------------------
# Compiler-specific flags
# ---------------------------------------------------------------------------
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(${PROJECT_NAME} PRIVATE
        -Wall -Wextra -Wno-unused-parameter
        -fno-strict-aliasing
        # The lift spells PPC arithmetic as signed C arithmetic, which must wrap;
        # without this, clang exploits overflow UB (e.g. folds "x*x < 0" to false).
        -fwrapv
        # The target-wide -O1 the SPU note above relies on, for a build whose
        # configuration sets no optimisation level (no CMAKE_BUILD_TYPE, or one
        # CMake has no defaults for). Without it every lifted PPU TU compiled at
        # -O0: each static inline helper (ppc_rlw64, vmx_w, vm_read32_inl) is a
        # real call that spills to the stack, and those calls were most of the
        # PPU thread's profile. -O1 keeps the huge TUs' build time sane. Debug
        # and the optimised configurations keep their own levels.
        $<$<NOT:$<CONFIG:Debug,Release,RelWithDebInfo,MinSizeRel>>:-O1>
    )
elseif(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE
        /W3 /wd4100 /wd4244 /wd4267
        /Zc:__cplusplus         # report correct __cplusplus value
        # ppu_recomp.h defines PPU_FENCE, the lowering of the guest's
        # sync/lwsync/eieio/isync, and in C that is <stdatomic.h>. The lifter
        # writes C++ by default, but --single-file writes ppu_recomp.c, and a
        # port that took it would not compile without this. The runtime's own
        # build already carries the same flag for the same reason.
        /experimental:c11atomics
    )
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        _CRT_SECURE_NO_WARNINGS
    )
endif()

# The lifted translation units are machine-generated and can run to hundreds of
# thousands of lines each, so they get their own flags:
#
#   - warnings off. They are about generated code and nobody will act on them,
#     and at this volume they bury the diagnostics that matter.
#   - no floating-point contraction. arm64 fuses a multiply and an add by
#     default; a PPC fmadd is spelt as one where the lifter means one.
#   - /bigobj on MSVC. A single lifted file routinely passes the 65,536-section
#     limit of the default object format.
# clang-cl (docs/NOTES.md fix 66): the lifted PPU code also gets SSE4.1 (and with DS_AVX2, AVX2 +
# FMA), so ppu_vmx.h's fast paths inline instead of being out-of-line target() calls and fma() /
# trunc() / nearbyint() become single instructions (same results) -- and no stack cookies.
# -ffp-contract=off is required with -mfma: clang would otherwise fuse a multiply and an add the
# PPC code does separately (different rounding).
set(DS_PPU_SIMD "")
if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(DS_PPU_SIMD ";-msse4.1;/GS-;/clang:-ffp-contract=off")
    if(DS_AVX2)
        set(DS_PPU_SIMD "${DS_PPU_SIMD};-mavx2;-mfma")
    endif()
    if(DS_V3_FLAGS)
        set(DS_PPU_SIMD "${DS_PPU_SIMD};${DS_V3_FLAGS}")
    endif()
endif()
# The native Linux build on x86-64 (clang driver): the same fix 66 flags, spelt for it. Its
# non-MSVC COMPILE_OPTIONS below already carry -ffp-contract=off, which -mfma needs.
if(NOT MSVC AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    set(DS_PPU_SIMD ";-msse4.1;-fno-stack-protector")
    if(DS_AVX2)
        set(DS_PPU_SIMD "${DS_PPU_SIMD};-mavx2;-mfma")
    endif()
endif()
# Android arm64 (NOTES fix 240): no stack cookies in the lifted code, as the x86 builds above (-fno-stack-protector
# there; the NDK turns -fstack-protector-strong on). The lifted functions' char arrays are register images and
# byte-loop temporaries, never a host buffer sized by guest data.
if(ANDROID)
    set(DS_PPU_SIMD ";-fno-stack-protector")
endif()
# Lifted code reads a few globals of the executable (vm_base, ppu_pgcls) on every function entry: direct
# RIP-relative accesses instead of a GOT load per access, and no 256-bit moves (their vzeroupper ahead of
# every call) for the _cs_ register copies.
if(DS_LIFT_OPT AND NOT MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
   AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    set(DS_PPU_OPT_FLAGS_SEMI ";-fdirect-access-external-data;-mprefer-vector-width=128")
endif()
if(MSVC)
    set_source_files_properties(${RECOMP_SOURCES} PROPERTIES
        COMPILE_OPTIONS "/w;/bigobj${DS_PPU_SIMD}")
else()
    set_source_files_properties(${RECOMP_SOURCES} PROPERTIES
        COMPILE_OPTIONS "-w;-ffp-contract=off${DS_PPU_SIMD}${DS_PPU_OPT_FLAGS_SEMI}")
endif()

# The lifted PPU units HighGraphics spends ~90% of its lifted-code time in
# (Boletarian Palace stack samples, NOTES fix 36) get -O2 (the last -O wins);
# the rest stay at the target-wide -O1 so a full build stays affordable. Has to
# come after the block above, which replaces each file's options.
set(DS_PPU_O2_UNITS 013 014 015 016 040 056 061 074 075 116 126 CACHE STRING
    "ppu_recomp_NNN.cpp units built at -O2")
# Fix 363 (off: not measured yet): the Havok units a break of many objects runs in as well -- 092 collision agents,
# 105 broadphase and islands, 106 MOPP, 107 continuous simulation (stack samples of fix 223, on Android).
# cmake -DDS_PPU_HAVOK_O2=ON; DS_PPU_HAVOK_O2_UNITS for another list (102 103 104 = bodies, world, contacts).
option(DS_PPU_HAVOK_O2 "Also build the Havok PPU units at -O2 (NOTES fix 363)" OFF)
set(DS_PPU_HAVOK_O2_UNITS 092 105 106 107 CACHE STRING "The units DS_PPU_HAVOK_O2 adds")
# Fix 373 (off: not measured yet): the units a big break runs in -- 020 022 the clones and the queue, 097 098 101 Havok's memory and
# lists, 091 mesh and convex shapes, 093 job queue, 102 103 104 bodies, world and contacts, 105 broadphase, 123 pair filter. The two lists may be on together.
option(DS_PPU_BREAK_O2 "Also build the PPU units of a big break at -O2 (NOTES fix 373)" OFF)
set(DS_PPU_BREAK_O2_UNITS 020 022 091 093 097 098 101 102 103 104 105 123 CACHE STRING "The units DS_PPU_BREAK_O2 adds")
# Fix 382 (off): the units of particles and draw calls that HighGraphics runs in besides the list above while hundreds of
# pieces and the effects of an explosion are drawn -- 036 067 draw queue, 112 113 115 117 125 particle shapes; and those the main
# thread makes and moves the effects in -- 086 111 114 119 124.
option(DS_PPU_DRAW_O2 "Also build the PPU units of particles and draw calls at -O2 (NOTES fix 382)" OFF)
set(DS_PPU_DRAW_O2_UNITS 036 067 086 111 112 113 114 115 117 119 124 125 CACHE STRING "The units DS_PPU_DRAW_O2 adds")
set(DS_PPU_O2_ALL ${DS_PPU_O2_UNITS})
# Android (fix 474): every unit with 0.1 % or more of the samples of a walk, a big break and an explosion on the AYN Thor. At
# -O1 clang leaves the small helpers (vm_read32_mm) as calls. Same compile time and memory per unit. -DDS_PPU_ANDROID_O2=OFF: as before.
if(ANDROID)
    option(DS_PPU_ANDROID_O2 "Build the PPU units that are busy on a phone at -O2 (NOTES fix 474)" ON)
    if(DS_PPU_ANDROID_O2)
        list(APPEND DS_PPU_O2_ALL
        012 019 020 021 022 023 024 025 026 027 028 029 030 031 034 036 038 043 044 045
        046 062 064 066 067 076 077 078 083 085 086 087 089 090 091 092 093 102 103 104
        105 106 107 109 111 112 114 115 117 120 123 124 125)
        list(REMOVE_DUPLICATES DS_PPU_O2_ALL)
        message(STATUS "PPU units busy on a phone at -O2 (DS_PPU_ANDROID_O2)")
    endif()
endif()
if(DS_PPU_DRAW_O2)
    list(APPEND DS_PPU_O2_ALL ${DS_PPU_DRAW_O2_UNITS})
    list(REMOVE_DUPLICATES DS_PPU_O2_ALL)
    message(STATUS "PPU units of particles and draw calls at -O2 (DS_PPU_DRAW_O2): ${DS_PPU_DRAW_O2_UNITS}")
endif()
if(DS_PPU_HAVOK_O2)
    list(APPEND DS_PPU_O2_ALL ${DS_PPU_HAVOK_O2_UNITS})
    list(REMOVE_DUPLICATES DS_PPU_O2_ALL)
    message(STATUS "Havok PPU units at -O2 (DS_PPU_HAVOK_O2): ${DS_PPU_HAVOK_O2_UNITS}")
endif()
if(DS_PPU_BREAK_O2)
    list(APPEND DS_PPU_O2_ALL ${DS_PPU_BREAK_O2_UNITS})
    list(REMOVE_DUPLICATES DS_PPU_O2_ALL)
    message(STATUS "PPU units of a big break at -O2 (DS_PPU_BREAK_O2): ${DS_PPU_BREAK_O2_UNITS}")
endif()
# Fix 486: the lists go by the unit numbers of the USA disc. On the first Asian and Japanese programs (1.00, DS_DISC 2 and 3) 3 to 4 % of
# that code, the job queue among it, stands in these units instead or as well; on the other discs the numbers fit.
set(DS_PPU_HEAD)
if(EXISTS "${RECOMP_DIR}/ppu_recomp.h")
    file(STRINGS "${RECOMP_DIR}/ppu_recomp.h" DS_PPU_HEAD REGEX "^#define DS_DISC [23]$")
endif()
if(DS_PPU_HEAD)
    list(APPEND DS_PPU_O2_ALL 012 039 057 062 076 117)
    if(DS_PPU_HAVOK_O2 OR DS_PPU_BREAK_O2 OR ANDROID)
        list(APPEND DS_PPU_O2_ALL 023 092 093 094 099 106)
    endif()
    if(DS_PPU_DRAW_O2 OR ANDROID)
        list(APPEND DS_PPU_O2_ALL 068 087 116 118 120)
    endif()
    if(ANDROID AND DS_PPU_ANDROID_O2)
        list(APPEND DS_PPU_O2_ALL 011 037 042 063 079 084 088 113 121)
    endif()
    list(REMOVE_DUPLICATES DS_PPU_O2_ALL)
    message(STATUS "PPU units at -O2: also where the 1.00 programs of Asia and Japan have that code")
endif()
foreach(u IN LISTS DS_PPU_O2_ALL)
    if(MSVC)
        set_source_files_properties("${RECOMP_DIR}/ppu_recomp_${u}.cpp" PROPERTIES COMPILE_OPTIONS "/w;/bigobj${DS_PPU_SIMD};-O2")
    else()
        set_source_files_properties("${RECOMP_DIR}/ppu_recomp_${u}.cpp" PROPERTIES COMPILE_OPTIONS "-w;-ffp-contract=off${DS_PPU_SIMD}${DS_PPU_OPT_FLAGS_SEMI};-O2")
    endif()
endforeach()
# Fix 372: the native forms of three HighGraphics functions; intrinsics, so -O2 (its SSE4.1 / FMA functions carry their
# own target attribute) and no contraction of a multiply and an add into one rounding.
if(MSVC)
    set_source_files_properties(ds_draw_native.cpp PROPERTIES COMPILE_OPTIONS "/clang:-ffp-contract=off;-O2")
else()
    set_source_files_properties(ds_draw_native.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off;-O2")
endif()

# Fix 373: a hand-written loop over thousands of bodies; no AVX2, it has to run on every PC.
if(MSVC)
    set_source_files_properties(ds_break_native.cpp PROPERTIES COMPILE_OPTIONS "-O2;/clang:-ffp-contract=off")
else()
    set_source_files_properties(ds_break_native.cpp PROPERTIES COMPILE_OPTIONS "-O2;-ffp-contract=off")
endif()

# Fix 376: the same for the walks through the end points; integers only.
set_source_files_properties(ds_phys_native.cpp PROPERTIES COMPILE_OPTIONS "-O2")
# Fix 462: the walk through a tree of bytes; its few floats are one operation each.
set_source_files_properties(ds_mopp_native.cpp PROPERTIES COMPILE_OPTIONS "-O2")
# Fix 375: a handler asked at every cellSyncMutexTryLock.
set_source_files_properties(ds_lock_native.cpp PROPERTIES COMPILE_OPTIONS "-O2")
# fix 482: the switches of the quicker parts are set only if the lifted code has their hooks (all discs since fix 486; lifted code from
# before that has none). The function with this one is in the same unit in all six programs.
set(DS_SPEED_HOOKS "")
if(EXISTS "${RECOMP_DIR}/ppu_recomp_060.cpp")
    file(STRINGS "${RECOMP_DIR}/ppu_recomp_060.cpp" DS_SPEED_HOOKS LIMIT_COUNT 1 REGEX "DES_LATE_FRAME")
endif()
if(DS_SPEED_HOOKS)
    set_source_files_properties(ds_pc_defaults.cpp PROPERTIES COMPILE_DEFINITIONS DS_SPEED_HOOKS=1)
endif()
# Fix 377: hand-written loops with intrinsics (their functions carry their own target attribute, no AVX2) and exact
# rounding. ds_fx_spu.cpp reads the SPU context.
foreach(f IN ITEMS ds_fx_spu.cpp ds_fx_native.cpp)
    if(MSVC)
        set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "/clang:-ffp-contract=off;-O2")
    else()
        set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "-ffp-contract=off;-O2")
    endif()
endforeach()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION bin LIBRARY DESTINATION lib)

# ---------------------------------------------------------------------------
# The window launcher (macOS)
# ---------------------------------------------------------------------------
# A title that replaces its executable (sys_game_process_exitspawn, done by a
# port as an exec) loses its window with the old process image. The launcher
# holds the window for the whole session instead: it runs the port with
# PS3RECOMP_HOST_SURFACES set, the Metal backend renders into IOSurfaces it
# shares (libs/video/rsx_host_surface.h), and the image an exec brings up
# attaches to the same window again. One Objective-C file and no runtime
# library, so it builds in seconds:
#
#   ./MyGameRecomp_window [--title T] [--size WxH] -- ./MyGameRecomp <args>
if(APPLE)
    enable_language(OBJC)
    add_executable(${PROJECT_NAME}_window "${PS3RECOMP_DIR}/tools/host_window/host_window.m")
    target_include_directories(${PROJECT_NAME}_window PRIVATE "${PS3RECOMP_DIR}/libs/video")
    target_compile_definitions(${PROJECT_NAME}_window PRIVATE HOST_WINDOW_TITLE="${PROJECT_NAME}")
    target_compile_options(${PROJECT_NAME}_window PRIVATE -fobjc-arc -Wall -Wextra -Wno-unused-parameter)
    target_link_libraries(${PROJECT_NAME}_window PRIVATE
        "-framework AppKit" "-framework Metal" "-framework QuartzCore" "-framework IOSurface")
    install(TARGETS ${PROJECT_NAME}_window RUNTIME DESTINATION bin)
endif()
