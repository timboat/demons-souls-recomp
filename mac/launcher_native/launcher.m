// DemonsSoulsLauncher.app -- one window for the play options of the Demon's Souls port on macOS.
// Once the Mac counterpart of the classic Windows launcher (gone since NOTES fix 347): the same window, the
// same launcher.ini next to the port, the same Controls window and the same four buttons.
//
// It keeps the choices in launcher.ini in the port's folder, sets the environment variables
// mac/play.sh reads (DES_FPS, DES_GAME, DES_SIZE, ...) and runs mac/play.sh with them, so the window
// and mac/play.sh on its own always start the game the same way. A crash is reported here, with an
// offer to pack a report.
//
//   DemonsSoulsLauncher.app                                         the window
//   DemonsSoulsLauncher.app/Contents/MacOS/DemonsSoulsLauncher --play
//                                                                    starts the game with the saved settings
//
// Only what the Mac build has is offered: no texture dump, frame-timing recording
// or rates other than 60 / 30 yet (docs/MACOS.md). launcher.ini keeps the Windows launcher's keys and
// values where both have the setting, and [controls] is the same on both.
//
// Plain AppKit, nothing to install. mac/launcher_native/build.sh builds it (mac/rebuild.sh's build
// step runs that) into DemonsSoulsLauncher.app in the port's folder.
//
// For tests: DES_LAUNCHER_INI=<file> moves launcher.ini; --snapshot <png> / --snapshot-controls <png>
// draw the window into a file and quit (in Host, --snapshot waits up to 6 s for the router's answer); --report-only makes the report zip and prints its path.
#import <Cocoa/Cocoa.h>
#include <sys/sysctl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
// The router's public address for Host. A C header: ds_upnp.cpp is compiled and linked in by build.sh.
#include "../../project/ds_upnp.h"
// Join codes: the host's public address as four words (also C; ds_joincode.cpp is linked in the same way).
#include "../../project/ds_joincode.h"

static NSString* g_root;      // the port's folder (the one holding mac/play.sh)
static NSString* g_ini_path;
static NSString* const kIssues = @"https://github.com/timboat/demons-souls-recomp/issues/new/choose";
static NSString* const kReleases = @"https://github.com/timboat/demons-souls-recomp/releases";

static NSString* at(NSString* rel) { return [g_root stringByAppendingPathComponent:rel]; }
static BOOL exists(NSString* p) { return [NSFileManager.defaultManager fileExistsAtPath:p]; }

// The bundle sits in the port's folder (where build.sh puts it); a copy elsewhere is given DES_ROOT.
static BOOL find_root(void) {
    NSMutableArray<NSString*>* starts = [NSMutableArray array];
    const char* e = getenv("DES_ROOT");
    if (e && *e) [starts addObject:@(e)];
    [starts addObject:NSBundle.mainBundle.bundlePath];
    [starts addObject:NSFileManager.defaultManager.currentDirectoryPath];
    for (NSString* s in starts) {
        NSString* d = s.stringByStandardizingPath;
        for (int up = 0; up < 5 && d.length > 1; up++) {
            if (exists([d stringByAppendingPathComponent:@"mac/play.sh"])) { g_root = d; return YES; }
            d = d.stringByDeletingLastPathComponent;
        }
    }
    return NO;
}

// ---------------------------------------------------------------------------------------------
// launcher.ini: [section] key=value lines. Keys this launcher does not know (the Windows launcher's)
// are kept as they are.
// ---------------------------------------------------------------------------------------------
@interface Ini : NSObject
@property NSMutableArray<NSString*>* order;                                       // section names
@property NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* keys;       // section -> key order
@property NSMutableDictionary<NSString*, NSMutableDictionary<NSString*, NSString*>*>* vals;
@end
@implementation Ini
- (instancetype)init {
    if ((self = [super init])) { _order = [NSMutableArray array]; _keys = [NSMutableDictionary dictionary]; _vals = [NSMutableDictionary dictionary]; }
    return self;
}
+ (Ini*)load:(NSString*)path {
    Ini* ini = [Ini new];
    NSData* d = [NSData dataWithContentsOfFile:path];
    if (!d.length) return ini;
    const unsigned char* b = d.bytes;
    BOOL utf16 = d.length >= 2 && ((b[0] == 0xFF && b[1] == 0xFE) || (b[0] == 0xFE && b[1] == 0xFF));   // the Windows file
    NSString* text = [[NSString alloc] initWithData:d encoding:utf16 ? NSUTF16StringEncoding : NSUTF8StringEncoding];
    if (!text) text = [[NSString alloc] initWithData:d encoding:NSISOLatin1StringEncoding];
    NSString* sec = nil;
    for (NSString* raw in [text componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet]) {
        NSString* l = [raw stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        if (!l.length || [l hasPrefix:@";"] || [l hasPrefix:@"#"]) continue;
        if ([l hasPrefix:@"["] && [l hasSuffix:@"]"]) { sec = [l substringWithRange:NSMakeRange(1, l.length - 2)]; continue; }
        NSRange eq = [l rangeOfString:@"="];
        if (!sec || eq.location == NSNotFound || eq.location == 0) continue;
        NSString* k = [[l substringToIndex:eq.location] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        NSString* v = [[l substringFromIndex:eq.location + 1] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        [ini set:sec key:k value:v];
    }
    return ini;
}
- (NSString*)get:(NSString*)sec key:(NSString*)k { return _vals[sec][k]; }
- (void)set:(NSString*)sec key:(NSString*)k value:(NSString*)v {
    if (!_vals[sec]) { [_order addObject:sec]; _keys[sec] = [NSMutableArray array]; _vals[sec] = [NSMutableDictionary dictionary]; }
    if (!_vals[sec][k]) [_keys[sec] addObject:k];
    _vals[sec][k] = v;
}
- (BOOL)save:(NSString*)path {
    NSMutableString* s = [NSMutableString string];
    for (NSString* sec in _order) {
        [s appendFormat:@"[%@]\n", sec];
        for (NSString* k in _keys[sec]) [s appendFormat:@"%@=%@\n", k, _vals[sec][k]];
    }
    return [s writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:nil];
}
@end

// ---------------------------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------------------------
// fps keeps the Windows launcher's numbers (0 Auto, 1 30, 2 50, 3 60, 4 Unlimited, 5 Custom); the Mac
// build has 60 and 30, so everything but 1 is 60 here and is left as it was in the file unless changed.
enum { FPS_30 = 1, FPS_60 = 3, FPS_UNLIMITED = 4, FPS_CUSTOM = 5 };
// Game choices: the folder each plays (Boss rush and the Randomiser: mac/play.sh makes game_bossrush / game_random
// from game, so game must be there). The numbers are launcher.ini's, the same as the Windows launcher's.
static NSString* const GAME_DIRS[7] = {@"game", @"game_remaster", @"game_mod", @"game", @"game", @"game", @"game"};
enum { GAME_BOSS_RUSH = 3, GAME_RANDOM_ITEMS = 4, GAME_RANDOM_ENEMIES = 5, GAME_RANDOM_BOTH = 6, GAME_COUNT = 7 };
// The Randomiser (tools/make_random.py): DES_RANDOM for each of its three choices; the two with random enemies have
// the Enemy HP choice (DES_RANDOM_HP=own).
static BOOL game_random(int g) { return g >= GAME_RANDOM_ITEMS && g <= GAME_RANDOM_BOTH; }
static BOOL game_random_enemies(int g) { return g == GAME_RANDOM_ENEMIES || g == GAME_RANDOM_BOTH; }
static NSString* const RANDOM_ENV[3] = {@"items", @"enemies", @"both"};

// The Randomiser's runs, random/runs/<n>/ (tools/make_random.py): one world (seed) and its saves each.
static int run_number(NSString* t) {   // 1..9999, else 0
    t = [t stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (t.length < 1 || t.length > 4) return 0;
    for (NSUInteger i = 0; i < t.length; i++)
        if ([t characterAtIndex:i] < '0' || [t characterAtIndex:i] > '9') return 0;
    return t.intValue;
}
static NSString* run_file(NSString* rel) {
    return [NSString stringWithContentsOfFile:[at(@"random") stringByAppendingPathComponent:rel]
                                     encoding:NSUTF8StringEncoding error:nil] ?: @"";
}
// The runs there are (into runs), and the one played when none is picked: the last played, else 1. The single seed
// and saves of older versions are counted as the run make_random.py will move them to (the first free number).
static int scan_runs(NSMutableIndexSet* runs) {
    NSFileManager* fm = NSFileManager.defaultManager;
    NSString* state = at(@"random");
    NSString* dir = [state stringByAppendingPathComponent:@"runs"];
    [runs removeAllIndexes];
    for (NSString* name in [fm contentsOfDirectoryAtPath:dir error:nil]) {
        int n = run_number(name);
        BOOL isDir = NO;
        if (n && [name isEqualToString:[NSString stringWithFormat:@"%d", n]] &&
            [fm fileExistsAtPath:[dir stringByAppendingPathComponent:name] isDirectory:&isDir] && isDir)
            [runs addIndex:n];
    }
    if ([fm fileExistsAtPath:[state stringByAppendingPathComponent:@"seed.txt"]] ||
        [fm fileExistsAtPath:[dir stringByAppendingPathComponent:@"moving"]] ||
        [fm contentsOfDirectoryAtPath:[state stringByAppendingPathComponent:@"gamedata"] error:nil].count) {
        int n = 1;
        while ([runs containsIndex:n]) n++;
        [runs addIndex:n];
        return n;
    }
    int last = run_number(run_file(@"last.txt"));
    if (last && [runs containsIndex:last]) return last;
    return !runs.count || [runs containsIndex:1] ? 1 : (int)runs.firstIndex;
}
static NSString* run_setting(int n, NSString* key) {   // from the run's settings.txt (nil = not there)
    NSString* prefix = [key stringByAppendingString:@"="];
    for (NSString* line in [run_file([NSString stringWithFormat:@"runs/%d/settings.txt", n])
                               componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet])
        if ([line hasPrefix:prefix]) return [line substringFromIndex:prefix.length];
    return nil;
}
// Picking a run there is brings back the mode and enemy HP it was last played with.
static void restore_run(int n, int* game, int* random_hp) {
    NSString* mode = run_setting(n, @"mode");
    for (int i = 0; i < 3; i++)
        if ([mode isEqualToString:RANDOM_ENV[i]]) {
            *game = GAME_RANDOM_ITEMS + i;
            if (game_random_enemies(*game)) *random_hp = [run_setting(n, @"hp") isEqualToString:@"own"];
        }
}
static const int BR_SOULS[] = {1, 2, 3, 5, 10};   // DES_BR_SOULS: the boss rush souls multiplier
enum { BR_SOULS_N = 5 };
static NSString* const SIZES[] = {@"1280x720", @"1600x900", @"1920x1080", @"2560x1440", @"fit"};
enum { N_SIZES = 5 };
// Internal resolution, in the Windows launcher's terms: launcher.ini res_q is the scale in quarters
// (4 = 1x). The Mac offers these four; another saved value shows as the next one below it.
static const int RES_Q[] = {4, 6, 8, 12};
static NSString* const RES_ENV[] = {@"1", @"1.5", @"2", @"3"};   // DES_RES_SCALE
enum { N_RES = 4 };
static NSString* const INPUT_MODES[] = {@"both", @"controller", @"keyboard"};
// Co-op (docs/COOP.md): launcher.ini coop, the Windows launcher's numbers. mac/play.sh gets DES_COOP=host / join.
enum { COOP_OFF = 0, COOP_HOST = 1, COOP_JOIN = 2 };

typedef struct {
    int fps, fps_custom, size, res, game, input, br_souls, coop, random_hp;
    int random_run;   // DES_RANDOM_RUN: the Run box's choice; 0 = the last played (not kept in launcher.ini)
    BOOL movies, god, easy, skip_intro, omniroll, mana, log;
} Settings;
static Settings g_set;
static NSString* g_name = @"";    // DES_NAME
static NSString* g_coop_join = @"";   // DES_COOP_JOIN: the host's address (Join)
static NSString* g_extra = @"";   // NAME=value NAME=value ...
static Ini* g_ini;

// Key bindings: launcher.ini [controls] <action>=<KEY>[+<KEY>], the Windows launcher's action and key
// names (no line = the default, empty = unbound), so tools/kbm_icons.py draws the same button icons
// from them. The game gets them as a PS3_INPUT_MAP file written before Play (write_input_map).
typedef struct { const char* name; const char* label; const char* def; const char* ps3; } Action;
static const Action ACTIONS[] = {
    {"move_forward", "Move forward", "W", "ls_up"}, {"move_back", "Move back", "S", "ls_down"},
    {"move_left", "Move left", "A", "ls_left"}, {"move_right", "Move right", "D", "ls_right"},
    {"camera_up", "Camera up", "I", "rs_up"}, {"camera_down", "Camera down", "K", "rs_down"},
    {"camera_left", "Camera left", "J", "rs_left"}, {"camera_right", "Camera right", "L", "rs_right"},
    {"attack", "Attack (R1)", "LMB", "r1"}, {"strong_attack", "Strong attack (R2)", "SHIFT", "r2"},
    {"block", "Block (L1)", "RMB", "l1"}, {"parry", "Parry (L2)", "CTRL", "l2"},
    {"roll", "Roll / back (Circle)", "SPACE", "circle"}, {"interact", "Interact (Cross)", "E", "cross"},
    {"two_hand", "Two-hand (Triangle)", "F", "triangle"}, {"use_item", "Use item (Square)", "R", "square"},
    {"lock_on", "Lock on (R3)", "TAB+MMB", "r3"}, {"l3", "L3", "C", "l3"},
    {"dpad_up", "D-pad up", "UP", "up"}, {"dpad_down", "D-pad down", "DOWN", "down"},
    {"dpad_left", "D-pad left", "LEFT", "left"}, {"dpad_right", "D-pad right", "RIGHT", "right"},
    {"start", "Start (menu)", "ENTER", "start"}, {"select", "Select", "BACK", "select"},
};
enum { N_ACTIONS = (int)(sizeof ACTIONS / sizeof *ACTIONS) };
static NSString* g_keys[N_ACTIONS][2];   // key names; @"" = none
static BOOL g_keys_custom;               // launcher.ini has a [controls] section

// name = the Windows launcher's key name, code = the Mac key code (-1: a mouse button), toml = its name
// in libs/input/pad_input_map.h, label = what a slot shows.
typedef struct { const char* name; int code; const char* toml; const char* label; } KeyDef;
static const KeyDef KEYDEFS[] = {
    {"A", 0x00, "A", 0}, {"S", 0x01, "S", 0}, {"D", 0x02, "D", 0}, {"F", 0x03, "F", 0}, {"H", 0x04, "H", 0},
    {"G", 0x05, "G", 0}, {"Z", 0x06, "Z", 0}, {"X", 0x07, "X", 0}, {"C", 0x08, "C", 0}, {"V", 0x09, "V", 0},
    {"B", 0x0B, "B", 0}, {"Q", 0x0C, "Q", 0}, {"W", 0x0D, "W", 0}, {"E", 0x0E, "E", 0}, {"R", 0x0F, "R", 0},
    {"Y", 0x10, "Y", 0}, {"T", 0x11, "T", 0}, {"1", 0x12, "1", 0}, {"2", 0x13, "2", 0}, {"3", 0x14, "3", 0},
    {"4", 0x15, "4", 0}, {"6", 0x16, "6", 0}, {"5", 0x17, "5", 0}, {"9", 0x19, "9", 0}, {"7", 0x1A, "7", 0},
    {"8", 0x1C, "8", 0}, {"0", 0x1D, "0", 0}, {"O", 0x1F, "O", 0}, {"U", 0x20, "U", 0}, {"I", 0x22, "I", 0},
    {"P", 0x23, "P", 0}, {"L", 0x25, "L", 0}, {"J", 0x26, "J", 0}, {"K", 0x28, "K", 0}, {"N", 0x2D, "N", 0},
    {"M", 0x2E, "M", 0},
    {"SHIFT", 0x38, "Shift", "Shift"}, {"RSHIFT", 0x3C, "RightShift", "Right Shift"},
    {"CTRL", 0x3B, "Control", "Control"}, {"RCTRL", 0x3E, "RightControl", "Right Control"},
    {"ALT", 0x3A, "Option", "Option"}, {"RALT", 0x3D, "RightOption", "Right Option"},
    {"SPACE", 0x31, "Space", "Space"}, {"TAB", 0x30, "Tab", "Tab"}, {"ENTER", 0x24, "Return, KeypadEnter", "Return"},
    {"ENTER", 0x4C, "Return, KeypadEnter", "Return"}, {"BACK", 0x33, "Backspace", "Delete"},
    {"UP", 0x7E, "Up", "Up"}, {"DOWN", 0x7D, "Down", "Down"}, {"LEFT", 0x7B, "Left", "Left"}, {"RIGHT", 0x7C, "Right", "Right"},
    {"DEL", 0x75, "ForwardDelete", "Fwd Delete"}, {"HOME", 0x73, "Home", "Home"}, {"END", 0x77, "End", "End"},
    {"PGUP", 0x74, "PageUp", "Page Up"}, {"PGDN", 0x79, "PageDown", "Page Down"},
    {"F2", 0x78, "F2", 0}, {"F3", 0x63, "F3", 0}, {"F4", 0x76, "F4", 0}, {"F5", 0x60, "F5", 0},
    {"F6", 0x61, "F6", 0}, {"F7", 0x62, "F7", 0}, {"F10", 0x6D, "F10", 0},
    {"NUM0", 0x52, "Keypad0", "Num 0"}, {"NUM1", 0x53, "Keypad1", "Num 1"}, {"NUM2", 0x54, "Keypad2", "Num 2"},
    {"NUM3", 0x55, "Keypad3", "Num 3"}, {"NUM4", 0x56, "Keypad4", "Num 4"}, {"NUM5", 0x57, "Keypad5", "Num 5"},
    {"NUM6", 0x58, "Keypad6", "Num 6"}, {"NUM7", 0x59, "Keypad7", "Num 7"}, {"NUM8", 0x5B, "Keypad8", "Num 8"},
    {"NUM9", 0x5C, "Keypad9", "Num 9"},
    {"MINUS", 0x1B, "Minus", "-"}, {"EQUALS", 0x18, "Equal", "="}, {"LBRACKET", 0x21, "LeftBracket", "["},
    {"RBRACKET", 0x1E, "RightBracket", "]"}, {"BACKSLASH", 0x2A, "Backslash", "\\"}, {"SEMICOLON", 0x29, "Semicolon", ";"},
    {"QUOTE", 0x27, "Quote", "'"}, {"COMMA", 0x2B, "Comma", ","}, {"PERIOD", 0x2F, "Period", "."},
    {"SLASH", 0x2C, "Slash", "/"}, {"GRAVE", 0x32, "Grave", "`"},
    {"LMB", -1, "Left", "Left mouse"}, {"RMB", -1, "Right", "Right mouse"}, {"MMB", -1, "Middle", "Middle mouse"},
    {"MB4", -1, "Button4", "Mouse 4"}, {"MB5", -1, "Button5", "Mouse 5"},
};
enum { N_KEYDEFS = (int)(sizeof KEYDEFS / sizeof *KEYDEFS) };

static const KeyDef* keydef_named(NSString* name) {
    for (int i = 0; i < N_KEYDEFS; i++)
        if ([name isEqualToString:@(KEYDEFS[i].name)]) return &KEYDEFS[i];
    return NULL;
}
static NSString* key_name_of_code(int code) {   // nil = not a key the game takes
    for (int i = 0; i < N_KEYDEFS; i++)
        if (KEYDEFS[i].code == code) return @(KEYDEFS[i].name);
    return nil;
}
static NSString* key_label(NSString* name) {
    if (!name.length) return @"-";
    const KeyDef* k = keydef_named(name);
    return (k && k->label) ? @(k->label) : name;
}
static void split_keys(NSString* v, NSString* __strong out[2]) {
    out[0] = out[1] = @"";
    NSArray<NSString*>* parts = [v.uppercaseString componentsSeparatedByString:@"+"];
    int n = 0;
    for (NSString* p in parts) {
        NSString* t = [p stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
        if (t.length && n < 2 && keydef_named(t)) out[n++] = t;
    }
}
static NSString* join_keys(NSString* __strong k[2]) {
    if (!k[0].length) return k[1];
    return k[1].length ? [NSString stringWithFormat:@"%@+%@", k[0], k[1]] : k[0];
}
static void default_keys(void) {
    for (int a = 0; a < N_ACTIONS; a++) split_keys(@(ACTIONS[a].def), g_keys[a]);
}

static int ini_int(NSString* k, int def) {
    NSString* v = [g_ini get:@"launcher" key:k];
    return v.length ? v.intValue : def;
}
static void ini_put(NSString* k, NSString* v) { [g_ini set:@"launcher" key:k value:v]; }
static void ini_put_int(NSString* k, int v) { ini_put(k, [NSString stringWithFormat:@"%d", v]); }

static void load_settings(void) {
    g_ini = [Ini load:g_ini_path];
    Settings* s = &g_set;
    {   // 30, Unlimited and Custom as saved; Auto and 50 show as 60 (save_settings keeps them)
        int f = ini_int(@"fps", FPS_60);
        s->fps = (f == FPS_30 || f == FPS_UNLIMITED || f == FPS_CUSTOM) ? f : FPS_60;
        s->fps_custom = ini_int(@"custom_fps", 120);
        if (s->fps_custom < 31 || s->fps_custom > 240) s->fps_custom = 120;
    }
    s->game = MAX(0, MIN(GAME_COUNT - 1, ini_int(@"game", 0)));
    s->br_souls = MAX(1, MIN(100, ini_int(@"boss_rush_souls", 2)));   // 2x unless chosen, as the Windows launcher
    s->random_hp = ini_int(@"random_hp", 0) != 0;   // 0 Matched (the replaced enemy's HP), 1 Their own
    s->random_run = 0;
    if (game_random(s->game))   // the run that would be played says how it was last played (--play too)
        restore_run(scan_runs([NSMutableIndexSet indexSet]), &s->game, &s->random_hp);
    s->movies = ini_int(@"movies", 1) != 0;
    s->god = ini_int(@"god_mode", 0) != 0;
    s->easy = ini_int(@"easy_mode", 0) != 0;
    s->skip_intro = ini_int(@"skip_intro", 0) != 0;
    s->omniroll = ini_int(@"omniroll", 0) != 0;
    s->mana = ini_int(@"mana_regen", 0) != 0;
    s->log = ini_int(@"mac_log", 0) != 0;
    s->input = MAX(0, MIN(2, ini_int(@"mac_input", 0)));
    s->coop = MAX(COOP_OFF, MIN(COOP_JOIN, ini_int(@"coop", COOP_OFF)));
    {   // res_q (quarters); older launchers wrote only res_scale (1-4)
        int q = ini_int(@"res_q", 4 * MAX(1, MIN(4, ini_int(@"res_scale", 1))));
        s->res = 0;
        for (int i = 0; i < N_RES; i++) if (RES_Q[i] <= q) s->res = i;
    }
    s->size = 0;
    NSString* size = [g_ini get:@"launcher" key:@"mac_window"];
    for (int i = 0; i < N_SIZES; i++)
        if ([size isEqualToString:SIZES[i]]) s->size = i;
    g_name = [g_ini get:@"launcher" key:@"mac_name"] ?: @"";
    g_extra = [g_ini get:@"launcher" key:@"extra"] ?: @"";
    g_coop_join = [g_ini get:@"launcher" key:@"coop_join"] ?: @"";
    g_keys_custom = g_ini.vals[@"controls"] != nil;
    for (int a = 0; a < N_ACTIONS; a++) {
        NSString* v = [g_ini get:@"controls" key:@(ACTIONS[a].name)];
        split_keys(v ?: @(ACTIONS[a].def), g_keys[a]);
    }
}

static BOOL save_settings(void) {
    const Settings* s = &g_set;
    // 60 keeps a Windows choice the Mac shows as 60 (Auto, 50, Unlimited, Custom) as it was
    int was = ini_int(@"fps", FPS_60);
    if (s->fps != FPS_60 || was == FPS_30 || was == FPS_UNLIMITED || was == FPS_CUSTOM ||
        ![g_ini get:@"launcher" key:@"fps"]) ini_put_int(@"fps", s->fps);
    if (s->fps == FPS_CUSTOM) ini_put_int(@"custom_fps", s->fps_custom);
    ini_put_int(@"game", s->game);
    ini_put_int(@"boss_rush_souls", s->br_souls);
    ini_put_int(@"random_hp", s->random_hp);
    ini_put_int(@"movies", s->movies);
    ini_put_int(@"god_mode", s->god);
    ini_put_int(@"easy_mode", s->easy);
    ini_put_int(@"skip_intro", s->skip_intro);
    ini_put_int(@"omniroll", s->omniroll);
    ini_put_int(@"mana_regen", s->mana);
    ini_put_int(@"mac_log", s->log);
    ini_put_int(@"mac_input", s->input);
    ini_put(@"mac_window", SIZES[s->size]);
    ini_put_int(@"res_q", RES_Q[s->res]);
    ini_put_int(@"res_scale", RES_Q[s->res] / 4);   // older launchers: the whole part
    ini_put(@"mac_name", g_name);
    ini_put(@"extra", g_extra);
    ini_put_int(@"coop", s->coop);
    ini_put(@"coop_join", g_coop_join);
    if (g_keys_custom)
        for (int a = 0; a < N_ACTIONS; a++)
            [g_ini set:@"controls" key:@(ACTIONS[a].name) value:join_keys(g_keys[a])];
    return [g_ini save:g_ini_path];
}

static BOOL game_present(int g) {
    return exists([[g_root stringByAppendingPathComponent:GAME_DIRS[g]] stringByAppendingPathComponent:@"PS3_GAME/USRDIR/EBOOT.elf"]);
}
// Co-op is on unless Boss rush or the Randomiser is the game: they do not mix, and mac/play.sh ignores DES_COOP
// with either.
static BOOL coop_on(const Settings* s) { return s->coop != COOP_OFF && s->game != GAME_BOSS_RUSH && !game_random(s->game); }
// What Join passes on as DES_COOP_JOIN: the box's text, trimmed, with each run of spaces as one '-' (a join code
// typed with spaces between its words). The game turns a code back into the address.
static NSString* coop_address(void) {
    NSArray<NSString*>* parts = [g_coop_join componentsSeparatedByCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    return [[parts filteredArrayUsingPredicate:[NSPredicate predicateWithFormat:@"length > 0"]] componentsJoinedByString:@"-"];
}
// The text looks like a join code but one of its words is not a code word (a typo).
static BOOL coop_code_typo(void) {
    char ip[32];
    return ds_joincode_decode(coop_address().UTF8String, ip, sizeof ip) == -1;
}
// This Mac's IPv4 addresses, for the host to tell the other player: no loopback, and no 169.254 (a
// self-assigned address when there is no network, which nobody else can reach).
static NSArray<NSString*>* local_ipv4(void) {
    NSMutableArray<NSString*>* out = [NSMutableArray array];
    struct ifaddrs* list = NULL;
    if (getifaddrs(&list) != 0) return out;
    for (struct ifaddrs* i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
        if ((i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_UP)) continue;
        const struct in_addr* a = &((const struct sockaddr_in*)i->ifa_addr)->sin_addr;
        if ((ntohl(a->s_addr) >> 16) == 0xA9FE) continue;
        char buf[INET_ADDRSTRLEN];
        if (!inet_ntop(AF_INET, a, buf, sizeof buf)) continue;
        NSString* ip = @(buf);
        if (![out containsObject:ip]) [out addObject:ip];
    }
    freeifaddrs(list);
    return out;
}

static NSString* exe_path(void) { return at(@"port/build_mac/DemonsSoulsRecomp"); }
static BOOL built(void) { return exists(exe_path()) && exists(at(@"port/build_mac/DemonsSoulsRecomp_window")); }
static BOOL have_ffmpeg(void) {
    if (getenv("PS3RECOMP_FFMPEG_AVCODEC")) return YES;
    for (NSString* p in @[@"/opt/homebrew/lib", @"/usr/local/lib"])
        for (NSString* f in [NSFileManager.defaultManager contentsOfDirectoryAtPath:p error:nil] ?: @[])
            if ([f hasPrefix:@"libavcodec."] && [f hasSuffix:@".dylib"]) return YES;
    return NO;
}

// "NAME=value NAME=value": the extra settings box. Names are letters, digits and _.
static BOOL parse_extra(NSString* text, NSMutableArray<NSArray<NSString*>*>* out, NSString** bad) {
    NSCharacterSet* ok = [NSCharacterSet characterSetWithCharactersInString:@"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_"];
    for (NSString* tok in [text componentsSeparatedByCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]) {
        if (!tok.length) continue;
        NSRange eq = [tok rangeOfString:@"="];
        BOOL good = eq.location != NSNotFound && eq.location > 0 &&
                    [[tok substringToIndex:eq.location] stringByTrimmingCharactersInSet:ok].length == 0;
        if (!good) { if (bad) *bad = tok; return NO; }
        [out addObject:@[[tok substringToIndex:eq.location], [tok substringFromIndex:eq.location + 1]]];
    }
    return YES;
}

// The largest 16:9 window that fits the main screen under its title bar.
static NSString* fit_size(void) {
    NSRect v = NSScreen.mainScreen.visibleFrame;
    int w = (int)MIN(v.size.width, floor((v.size.height - 32) * 16.0 / 9.0));
    w -= w % 16;
    if (w < 640) w = 640;
    return [NSString stringWithFormat:@"%dx%d", w, w * 9 / 16];
}

// The bindings as a PS3_INPUT_MAP file (libs/input/pad_input_map.h). The [mouse] section (camera,
// sensitivity, invert) is taken from mac/input.toml as it is, so edits there still count.
static NSString* write_input_map(void) {
    NSMutableString* kb = [NSMutableString stringWithString:@"[keyboard]\n"], *mb = [NSMutableString stringWithString:@"\n[mouse_buttons]\n"];
    for (int a = 0; a < N_ACTIONS; a++) {
        NSMutableArray<NSString*>* keys = [NSMutableArray array], *buttons = [NSMutableArray array];
        for (int k = 0; k < 2; k++) {
            const KeyDef* d = keydef_named(g_keys[a][k]);
            if (d) [(d->code < 0 ? buttons : keys) addObject:@(d->toml)];
        }
        if (!strcmp(ACTIONS[a].ps3, "up")) [buttons addObject:@"WheelUp"];       // the wheel moves through
        if (!strcmp(ACTIONS[a].ps3, "down")) [buttons addObject:@"WheelDown"];   // the item slots, as mac/input.toml
        [kb appendFormat:@"%-8s = \"%@\"\n", ACTIONS[a].ps3, [keys componentsJoinedByString:@", "]];
        [mb appendFormat:@"%-8s = \"%@\"\n", ACTIONS[a].ps3, [buttons componentsJoinedByString:@", "]];
    }
    NSString* mouse = @"\n[mouse]\ncamera      = true\nsensitivity = 1.0\ninvert_x    = false\ninvert_y    = false\ndeadzone    = 30\ncapture     = true\n";
    NSString* base = [NSString stringWithContentsOfFile:at(@"mac/input.toml") encoding:NSUTF8StringEncoding error:nil];
    NSRange m = base ? [base rangeOfString:@"\n[mouse]"] : NSMakeRange(NSNotFound, 0);
    if (m.location != NSNotFound) {
        NSString* rest = [base substringFromIndex:m.location + 1];
        NSRange next = [rest rangeOfString:@"\n[" options:0 range:NSMakeRange(1, rest.length - 1)];
        mouse = [@"\n" stringByAppendingString:next.location == NSNotFound ? rest : [rest substringToIndex:next.location + 1]];
    }
    NSString* text = [NSString stringWithFormat:@"# Written by DemonsSoulsLauncher.app from launcher.ini [controls] before every Play. Change the keys in the\n"
                                                @"# launcher's Controls window; the mouse settings below come from mac/input.toml.\n\n%@%@%@", kb, mb, mouse];
    NSString* path = at(@"cache/launcher_input.toml");
    [NSFileManager.defaultManager createDirectoryAtPath:at(@"cache") withIntermediateDirectories:YES attributes:nil error:nil];
    return [text writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:nil] ? path : nil;
}

// The environment mac/play.sh gets: the launcher's own with the choices on top. Every one is set or
// cleared, so a variable left over in this session does not change what the window says.
static NSDictionary<NSString*, NSString*>* game_env(const Settings* s) {
    NSMutableDictionary<NSString*, NSString*>* e = [NSProcessInfo.processInfo.environment mutableCopy];
    e[@"DES_FPS"] = s->fps == FPS_30 ? @"30" : s->fps == FPS_UNLIMITED ? @"unlimited"
                  : s->fps == FPS_CUSTOM ? [NSString stringWithFormat:@"%d", s->fps_custom] : @"60";
    e[@"DES_SIZE"] = [SIZES[s->size] isEqualToString:@"fit"] ? fit_size() : SIZES[s->size];
    [e removeObjectForKey:@"LD_RES_SCALE"];   // it would win over DES_RES_SCALE
    e[@"DES_RES_SCALE"] = RES_ENV[s->res];
    if (s->game == GAME_BOSS_RUSH) {   // mac/play.sh picks game_bossrush and its own saves (bossrush/)
        [e removeObjectForKey:@"DES_GAME"];
        e[@"DES_BOSS_RUSH"] = @"1";
        if (s->br_souls > 1) e[@"DES_BR_SOULS"] = [NSString stringWithFormat:@"%d", s->br_souls]; else [e removeObjectForKey:@"DES_BR_SOULS"];
    } else {
        // the Randomiser: mac/play.sh picks game_random and its own saves (random/), so no DES_GAME either
        if (game_random(s->game)) [e removeObjectForKey:@"DES_GAME"]; else e[@"DES_GAME"] = GAME_DIRS[s->game];
        [e removeObjectForKey:@"DES_BOSS_RUSH"];
        [e removeObjectForKey:@"DES_BR_SOULS"];
    }
    if (game_random(s->game)) e[@"DES_RANDOM"] = RANDOM_ENV[s->game - GAME_RANDOM_ITEMS]; else [e removeObjectForKey:@"DES_RANDOM"];
    if (game_random_enemies(s->game) && s->random_hp) e[@"DES_RANDOM_HP"] = @"own"; else [e removeObjectForKey:@"DES_RANDOM_HP"];
    if (game_random(s->game) && s->random_run > 0) e[@"DES_RANDOM_RUN"] = [NSString stringWithFormat:@"%d", s->random_run];
    else [e removeObjectForKey:@"DES_RANDOM_RUN"];
    if (s->movies) [e removeObjectForKey:@"DES_MOVIES"]; else e[@"DES_MOVIES"] = @"0";   // on = when FFmpeg is found
    if (s->god) e[@"DES_GOD"] = @"1"; else [e removeObjectForKey:@"DES_GOD"];
    if (s->easy) e[@"DES_EASY"] = @"1"; else [e removeObjectForKey:@"DES_EASY"];
    if (s->skip_intro) e[@"DES_SKIP_INTRO"] = @"1"; else [e removeObjectForKey:@"DES_SKIP_INTRO"];
    if (s->omniroll) e[@"DES_OMNIROLL"] = @"1"; else [e removeObjectForKey:@"DES_OMNIROLL"];
    if (s->mana) e[@"DES_MANA_REGEN"] = @"1"; else [e removeObjectForKey:@"DES_MANA_REGEN"];
    if (s->log) e[@"DES_LOG"] = @"1"; else [e removeObjectForKey:@"DES_LOG"];
    e[@"PS3_INPUT_MODE"] = INPUT_MODES[s->input];
    NSString* name = [g_name stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
    if (name.length) e[@"DES_NAME"] = name; else [e removeObjectForKey:@"DES_NAME"];
    // Co-op: mac/play.sh makes game_coop and its saves (coop/); Host runs the matchmaking server in this game,
    // Join connects to the host's address.
    if (coop_on(s)) e[@"DES_COOP"] = s->coop == COOP_HOST ? @"host" : @"join"; else [e removeObjectForKey:@"DES_COOP"];
    if (coop_on(s) && s->coop == COOP_JOIN && coop_address().length) e[@"DES_COOP_JOIN"] = coop_address();
    else [e removeObjectForKey:@"DES_COOP_JOIN"];
    NSString* map = write_input_map();
    if (map) e[@"PS3_INPUT_MAP"] = map; else [e removeObjectForKey:@"PS3_INPUT_MAP"];
    NSMutableArray<NSArray<NSString*>*>* extra = [NSMutableArray array];
    parse_extra(g_extra, extra, NULL);
    for (NSArray<NSString*>* kv in extra) e[kv[0]] = kv[1];
    e[@"DES_LAUNCHER"] = @"1";
    return e;
}

// ---------------------------------------------------------------------------------------------
// Running things
// ---------------------------------------------------------------------------------------------
// A program run to its end; its output (stdout + stderr) in *out. NO = no start, a timeout or a non-zero exit.
static BOOL run_tool(NSString* exe, NSArray<NSString*>* args, NSDictionary* extra_env, NSTimeInterval timeout, NSString** out) {
    NSTask* t = [NSTask new];
    t.executableURL = [NSURL fileURLWithPath:exe];
    t.arguments = args;
    t.currentDirectoryURL = [NSURL fileURLWithPath:g_root];
    if (extra_env) {
        NSMutableDictionary* e = [NSProcessInfo.processInfo.environment mutableCopy];
        [e addEntriesFromDictionary:extra_env];
        t.environment = e;
    }
    NSPipe* pipe = [NSPipe pipe];
    t.standardOutput = pipe;
    t.standardError = pipe;
    t.standardInput = NSFileHandle.fileHandleWithNullDevice;
    if (![t launchAndReturnError:nil]) return NO;
    NSMutableData* data = [NSMutableData data];
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        [data appendData:[pipe.fileHandleForReading readDataToEndOfFile]];
        dispatch_semaphore_signal(done);
    });
    BOOL timed_out = dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(timeout * NSEC_PER_SEC))) != 0;
    if (timed_out) { [t terminate]; dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)); }
    [t waitUntilExit];
    if (out) *out = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] ?: @"";
    return !timed_out && t.terminationStatus == 0;
}

static NSString* venv_python(void) { return at(@".venv/bin/python"); }

static NSTask* start_game(const Settings* s) {
    // The keyboard / mouse button icons follow the bindings: kbm_icons.py --if-stale draws them again when they or
    // its art changed (a few seconds), else returns at once. No Python environment: the icons stay as they are.
    if (exists(venv_python()) && exists(at(@"tools/kbm_icons.py")) && exists(at(@"game/PS3_GAME/USRDIR")))
        run_tool(venv_python(), @[at(@"tools/kbm_icons.py"), at(@"game/PS3_GAME/USRDIR"), at(@"textures/kbm"), @"--if-stale"], nil, 60, NULL);
    NSTask* t = [NSTask new];
    t.executableURL = [NSURL fileURLWithPath:@"/bin/sh"];
    t.arguments = @[at(@"mac/play.sh")];
    t.currentDirectoryURL = [NSURL fileURLWithPath:g_root];
    t.environment = game_env(s);
    t.standardInput = NSFileHandle.fileHandleWithNullDevice;
    t.standardOutput = NSFileHandle.fileHandleWithNullDevice;
    t.standardError = NSFileHandle.fileHandleWithNullDevice;
    return [t launchAndReturnError:nil] ? t : nil;
}

static NSString* sysctl_string(const char* name) {
    char buf[256] = {0};
    size_t n = sizeof buf - 1;
    return sysctlbyname(name, buf, &n, NULL, 0) == 0 ? @(buf) : @"?";
}
static NSString* log_dir(void) {
    const char* e = getenv("DES_LOG_DIR");
    return (e && *e) ? @(e) : at(@"logs");
}

// Packs the last run (the two logs' first and last lines, this Mac, the port's version, the settings)
// into logs/report_<date>.zip. The user's name and home folder are taken out of everything.
static NSString* make_report(NSString** why) {
    NSString* err = [log_dir() stringByAppendingPathComponent:@"last_run_err.txt"];
    if (!exists(err)) { if (why) *why = @"There is no log yet: play once first (logs/last_run_err.txt)."; return nil; }
    NSDateFormatter* f = [NSDateFormatter new];
    f.dateFormat = @"yyyyMMdd_HHmmss";
    NSString* stamp = [f stringFromDate:NSDate.date];
    NSString* dir = [NSTemporaryDirectory() stringByAppendingPathComponent:[@"des_report_" stringByAppendingString:stamp]];
    [NSFileManager.defaultManager createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    NSString* (^scrub)(NSString*) = ^NSString*(NSString* s) {
        s = [s stringByReplacingOccurrencesOfString:NSHomeDirectory() withString:@"~"];
        return [s stringByReplacingOccurrencesOfString:NSUserName() withString:@"<user>"];
    };
    void (^put)(NSString*, NSString*) = ^(NSString* name, NSString* text) {
        [scrub(text) writeToFile:[dir stringByAppendingPathComponent:name] atomically:YES encoding:NSUTF8StringEncoding error:nil];
    };
    for (NSString* which in @[@"err", @"out"]) {
        NSData* d = [NSData dataWithContentsOfFile:[log_dir() stringByAppendingPathComponent:[NSString stringWithFormat:@"last_run_%@.txt", which]]];
        if (!d) continue;
        NSString* text = [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding] ?: [[NSString alloc] initWithData:d encoding:NSISOLatin1StringEncoding];
        NSArray<NSString*>* lines = [text componentsSeparatedByString:@"\n"];
        NSUInteger n = lines.count, keep = 400;
        put([NSString stringWithFormat:@"%@_head.txt", which], [[lines subarrayWithRange:NSMakeRange(0, MIN(n, keep))] componentsJoinedByString:@"\n"]);
        if (n > keep)
            put([NSString stringWithFormat:@"%@_tail.txt", which], [[lines subarrayWithRange:NSMakeRange(MAX(keep, n - keep), n - MAX(keep, n - keep))] componentsJoinedByString:@"\n"]);
    }
    NSMutableString* sys = [NSMutableString string];
    uint64_t mem = 0;
    size_t ml = sizeof mem;
    sysctlbyname("hw.memsize", &mem, &ml, NULL, 0);
    NSScreen* sc = NSScreen.mainScreen;
    [sys appendFormat:@"macOS %@\n", NSProcessInfo.processInfo.operatingSystemVersionString];
    [sys appendFormat:@"Mac: %@, %@, %llu GB\n", sysctl_string("hw.model"), sysctl_string("machdep.cpu.brand_string"), mem >> 30];
    [sys appendFormat:@"Screen: %.0fx%.0f points, scale %.0f, up to %ld Hz\n", sc.frame.size.width, sc.frame.size.height, sc.backingScaleFactor, (long)sc.maximumFramesPerSecond];
    NSString* v = [NSString stringWithContentsOfFile:at(@"VERSION") encoding:NSUTF8StringEncoding error:nil];
    [sys appendFormat:@"Port version: %@\n", [v stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] ?: @"?"];
    NSString* commit = nil;
    if (exists(at(@".git")) && run_tool(@"/usr/bin/git", @[@"rev-parse", @"--short", @"HEAD"], nil, 10, &commit))
        [sys appendFormat:@"Commit: %@", commit];
    NSString* ini = [NSString stringWithContentsOfFile:g_ini_path encoding:NSUTF8StringEncoding error:nil];
    if (ini) [sys appendFormat:@"\nlauncher.ini:\n%@", ini];
    put(@"system.txt", sys);
    [NSFileManager.defaultManager createDirectoryAtPath:log_dir() withIntermediateDirectories:YES attributes:nil error:nil];
    NSString* zip = [log_dir() stringByAppendingPathComponent:[NSString stringWithFormat:@"report_%@.zip", stamp]];
    NSArray<NSString*>* names = [NSFileManager.defaultManager contentsOfDirectoryAtPath:dir error:nil] ?: @[];
    NSMutableArray<NSString*>* args = [@[@"-j", @"-q", zip] mutableCopy];
    for (NSString* n in names) [args addObject:[dir stringByAppendingPathComponent:n]];
    BOOL ok = run_tool(@"/usr/bin/zip", args, nil, 60, NULL);
    [NSFileManager.defaultManager removeItemAtPath:dir error:nil];
    if (!ok) { if (why) *why = @"Could not make the zip."; return nil; }
    return zip;
}

// ---------------------------------------------------------------------------------------------
// The window
// ---------------------------------------------------------------------------------------------
@interface Flipped : NSView
@end
@implementation Flipped
- (BOOL)isFlipped { return YES; }
- (void)drawRect:(NSRect)r { [NSColor.windowBackgroundColor setFill]; NSRectFill(r); }   // so --snapshot has the window's colour
@end

@interface Banner : NSView
@property NSImage* image;
@end
@implementation Banner
- (BOOL)isFlipped { return YES; }
- (void)drawRect:(NSRect)r {
    [NSColor.blackColor setFill];
    NSRectFill(self.bounds);
    if (!_image) return;
    NSSize s = _image.size;
    CGFloat h = self.bounds.size.height, w = h * s.width / s.height;
    [_image drawInRect:NSMakeRect((self.bounds.size.width - w) / 2, 0, w, h) fromRect:NSZeroRect operation:NSCompositingOperationSourceOver
              fraction:1 respectFlipped:YES hints:@{NSImageHintInterpolation: @(NSImageInterpolationHigh)}];
}
@end

enum { WAN_NOT_ASKED = 0, WAN_ASKING = 1, WAN_DONE = 2 };

enum { K_SLOT = 1000 };   // a Controls slot button's tag: K_SLOT + action * 2 + 0/1

@interface App : NSObject <NSApplicationDelegate, NSWindowDelegate, NSTextFieldDelegate>
@property NSWindow* window;
@property NSPopUpButton* fps, *size, *res, *input, *brSouls, *coop, *randHp, *runPop;
@property NSTextField* randHpLabel, *runLabel, *brSoulsLabel;
@property NSButton* coopCopy;  // Host: copies the join code
@property NSString* coopCode;  // the join code shown, nil = none
@property NSTextField* fpsHint, *status, *name, *extra, *keysStatus, *coopJoin, *coopInfo, *coopWan, *coopHint;
@property NSMutableArray<NSButton*>* games;
@property NSButton* movies, *god, *easy, *skipIntro, *omniroll, *mana, *log, *play, *update, *folders;
@property NSTask* game;
@property BOOL checking;
@property NSString* updateNotice;
@property NSPanel* keysPanel;
@property int listen;          // slot waiting for a key, -1 = none
@property id keyMonitor;
@property BOOL keysChanged;
@property int wanState;        // the router's public address: WAN_NOT_ASKED / WAN_ASKING / WAN_DONE
@property NSString* wanIP;     // nil = no router said
@property int wanKind;         // ds_upnp_classify of wanIP
@property NSInteger coopShown; // what the Co-op row showed last, so Host asks the router once per pick
@end

@implementation App

- (NSTextField*)label:(NSString*)text x:(CGFloat)x y:(CGFloat)y w:(CGFloat)w h:(CGFloat)h in:(NSView*)v {
    NSTextField* t = [NSTextField wrappingLabelWithString:text];
    t.frame = NSMakeRect(x, y, w, h);
    t.font = [NSFont systemFontOfSize:NSFont.systemFontSize];
    [v addSubview:t];
    return t;
}
- (NSButton*)check:(NSString*)text x:(CGFloat)x y:(CGFloat)y w:(CGFloat)w tip:(NSString*)tip in:(NSView*)v {
    NSButton* b = [NSButton checkboxWithTitle:text target:self action:@selector(changed:)];
    b.frame = NSMakeRect(x, y, w, 22);
    b.toolTip = tip;
    [v addSubview:b];
    return b;
}
- (NSButton*)button:(NSString*)text x:(CGFloat)x y:(CGFloat)y w:(CGFloat)w h:(CGFloat)h action:(SEL)a tip:(NSString*)tip in:(NSView*)v {
    NSButton* b = [NSButton buttonWithTitle:text target:self action:a];
    b.frame = NSMakeRect(x, y, w, h);
    b.toolTip = tip;
    [v addSubview:b];
    return b;
}
- (NSPopUpButton*)popup:(NSArray<NSString*>*)items x:(CGFloat)x y:(CGFloat)y w:(CGFloat)w tip:(NSString*)tip in:(NSView*)v {
    NSPopUpButton* p = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(x, y, w, 26) pullsDown:NO];
    [p addItemsWithTitles:items];
    p.target = self;
    p.action = @selector(changed:);
    p.toolTip = tip;
    [v addSubview:p];
    return p;
}

- (void)buildWindow {
    const CGFloat L = 16, X = 112, W = 428;   // left edge, control column, full width (the Windows launcher's)
    NSImage* icon = [[NSImage alloc] initWithContentsOfFile:at(@"game/PS3_GAME/ICON0.PNG")];   // the game's own banner
    const CGFloat bh = icon ? 132 : 44;
    Flipped* v = [[Flipped alloc] initWithFrame:NSMakeRect(0, 0, W + 2 * L, 100)];
    if (icon) {
        Banner* b = [[Banner alloc] initWithFrame:NSMakeRect(L, 12, W, bh)];
        b.image = icon;
        [v addSubview:b];
    } else {
        NSTextField* t = [self label:@"Demon's Souls" x:L y:12 w:W h:bh in:v];
        t.font = [NSFont systemFontOfSize:26 weight:NSFontWeightSemibold];
    }
    CGFloat y = 12 + bh + 12;

    [self label:@"Frame rate" x:L y:y + 4 w:92 h:20 in:v];
    _fps = [self popup:@[@"60 fps", @"30 fps (the original game)", [NSString stringWithFormat:@"%d fps", g_set.fps_custom], @"Unlimited"] x:X y:y w:240
                   tip:@"How many frames a second the game runs at. The game runs at real speed at both." in:v];
    y += 30;
    _fpsHint = [self label:@"" x:X y:y w:W - (X - L) h:34 in:v];
    _fpsHint.textColor = NSColor.secondaryLabelColor;
    y += 40;

    [self label:@"Window" x:L y:y + 4 w:92 h:20 in:v];
    _size = [self popup:@[@"1280 x 720 (the original)", @"1600 x 900", @"1920 x 1080", @"2560 x 1440", @"As big as fits my screen"] x:X y:y w:240
                    tip:@"The size of the game's window, always at 16:9. How sharp the picture in it is, is Resolution below." in:v];
    y += 32;

    [self label:@"Resolution" x:L y:y + 4 w:92 h:20 in:v];
    _res = [self popup:@[@"1x  1280 x 720 (the original)", @"1.5x  1920 x 1080", @"2x  2560 x 1440", @"3x  3840 x 2160"] x:X y:y w:240
                   tip:@"The resolution the game is drawn at, before it is scaled to the window. Higher is sharper and shimmers less; "
                       @"it costs GPU time (an M2 Pro holds 60 fps at the Boletarian Palace start up to 3x). Textures and the HUD keep their detail." in:v];
    y += 38;

    [self label:@"Game" x:L y:y + 3 w:92 h:20 in:v];
    _games = [NSMutableArray array];
    NSArray* gt = @[@"Normal", @"PC Remaster", @"My models", @"Boss rush", @"Items", @"Enemies", @"Items + enemies"];
    NSString* const RANDOM_TIP = @"Its own saves (random/), so start a new character. The seed is kept in random/seed.txt; "
                                 @"spoilers are in game_random/RANDOM_SPOILER.txt. Not with co-op.";
    NSArray* gtip = @[@"Your game as on the disc.",
                      @"The \"Demon's Souls PC Remaster\" mod by fromsoftserve (game_remaster). Install it with tools/install_remaster.py, see README.md.",
                      @"The copy with your imported models (game_mod, made by tools/flver_tool.py import).",
                      (@"Boss rush mode: a new character starts in the Nexus with 3,000 souls; each archstone takes you to its "
                       @"world's next boss, a timer runs from the first boss fog to King Allant. Its own saves (bossrush/)."),
                      [@"Randomiser (items): the items lying in the world and the bosses' demon's souls are shuffled (keys stay "
                       @"where they are). " stringByAppendingString:RANDOM_TIP],
                      [@"Randomiser (enemies): every ordinary enemy becomes a random one from anywhere in the game (bosses and "
                       @"NPCs stay). " stringByAppendingString:RANDOM_TIP],
                      [@"Randomiser (items + enemies): the items lying in the world and the bosses' demon's souls are shuffled "
                       @"(keys stay where they are), and every ordinary enemy becomes a random one from anywhere in the game "
                       @"(bosses and NPCs stay). " stringByAppendingString:RANDOM_TIP]];
    // the Randomiser's three choices have a row of their own under the others
    const CGFloat gx[] = {X - 2, X + 66, X + 162, X + 248, X - 2, X + 66, X + 162}, gw[] = {68, 96, 86, 86, 68, 96, 130};
    [self label:@"Randomiser" x:L y:y + 29 w:92 h:20 in:v].font = [NSFont systemFontOfSize:12];
    for (int g = 0; g < GAME_COUNT; g++) {
        NSButton* b = [NSButton radioButtonWithTitle:gt[g] target:self action:@selector(gameChosen:)];
        b.frame = NSMakeRect(gx[g], game_random(g) ? y + 26 : y, gw[g], 22);
        b.tag = g;
        b.font = [NSFont systemFontOfSize:12];
        b.toolTip = gtip[g];
        [v addSubview:b];
        [_games addObject:b];
    }
    y += 56;
    _brSoulsLabel = [self label:@"Boss rush souls" x:L y:y + 4 w:96 h:20 in:v];
    _brSoulsLabel.font = [NSFont systemFontOfSize:12];
    _brSouls = [self popup:@[@"1x (the game's own)", @"2x", @"3x", @"5x", @"10x"] x:X y:y w:160
                       tip:@"Boss rush only: every enemy and boss gives this many times its souls. The timer shows it when it is not 1x, for videos and runs." in:v];
    // the Randomiser's Run, in Boss rush souls' place
    _runLabel = [self label:@"Run" x:L y:y + 4 w:96 h:20 in:v];
    _runLabel.font = [NSFont systemFontOfSize:12];
    _runPop = [self popup:@[] x:X y:y w:160
                   tip:@"Randomiser: each run is its own world (seed) with its own saves. Pick one to go on with it: its mode and "
                       @"enemy HP come back with it. New run: a fresh world, made when you press PLAY (start a new character)." in:v];
    _runPop.action = @selector(runChosen:);
    // Enemy HP, on the same row: only with the Randomiser's two choices that have random enemies. fillRuns
    // places both in what the Run box leaves of the row, so the label is the short one.
    _randHpLabel = [self label:@"HP" x:X + 168 y:y + 4 w:24 h:20 in:v];
    _randHpLabel.font = [NSFont systemFontOfSize:12];
    _randHpLabel.toolTip = @"Enemy HP";
    _randHp = [self popup:@[@"Matched", @"Their own"] x:X + 194 y:y w:W - (X - L) - 194
                      tip:@"Enemy HP, for the Randomiser with random enemies: Matched gives each random enemy the HP of the enemy it replaced; Their own "
                          @"keeps each enemy's own HP, so a weak enemy's place can hold a very tough one." in:v];
    y += 36;

    // Co-op: Host shows this Mac's addresses in the place where Join has the box for the host's address, and the
    // router's public one on the two lines below, where the others have their hint.
    [self label:@"Co-op" x:L y:y + 4 w:92 h:20 in:v];
    _coop = [self popup:@[@"Off", @"Host", @"Join"] x:X y:y w:80
                    tip:@"Play together over the network (docs/COOP.md). Host: your game is the session, tell the other player your address. "
                        @"Join: type the host's address. Co-op plays your game as on the disc, with saves of its own (coop/, a copy of "
                        @"your saves the first time). Not with Boss rush or the Randomiser." in:v];
    _coopJoin = [[NSTextField alloc] initWithFrame:NSMakeRect(X + 88, y + 2, W - (X - L) - 88, 22)];
    _coopJoin.placeholderString = @"Join code or address";
    _coopJoin.delegate = self;
    _coopJoin.toolTip = @"The host's join code (four words, as the host's launcher shows it; spaces between the words are fine), or the "
                        @"host's IPv4 address (not IPv6) or host name: on the same network the one after \"On your network\", or a Tailscale address. "
                        @"Add :port only if the host's router forwards another outside port to 36100.";
    [v addSubview:_coopJoin];
    _coopInfo = [self label:@"" x:X + 88 y:y + 4 w:W - (X - L) - 88 h:20 in:v];
    _coopInfo.selectable = YES;   // so the address can be copied into a message
    _coopInfo.font = [NSFont systemFontOfSize:12];
    _coopInfo.maximumNumberOfLines = 1;
    _coopInfo.lineBreakMode = NSLineBreakByTruncatingTail;
    y += 30;
    _coopHint = [self label:@"" x:X y:y w:W - (X - L) h:30 in:v];   // two lines: the Host one does not fit in one
    _coopHint.textColor = NSColor.secondaryLabelColor;
    _coopHint.font = [NSFont systemFontOfSize:11];
    _coopWan = [self label:@"" x:X y:y - 2 w:W - (X - L) h:34 in:v];   // Host only, in the hint's place
    _coopWan.selectable = YES;
    _coopWan.font = [NSFont systemFontOfSize:12];
    _coopWan.maximumNumberOfLines = 2;
    _coopWan.hidden = YES;
    _coopCopy = [self button:@"Copy" x:X + W - (X - L) - 64 y:y + 11 w:64 h:22 action:@selector(copyCode:)
                         tip:@"Copies your join code, to paste into a message to the other player." in:v];
    _coopCopy.controlSize = NSControlSizeSmall;
    _coopCopy.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    _coopCopy.hidden = YES;
    y += 36;

    const CGFloat C2 = L + W / 2;
    _movies = [self check:@"Play movies" x:L y:y w:200
                      tip:@"The title logo, intro, story and ending movies. Untick to skip them. They need FFmpeg (brew install ffmpeg); without it they are skipped." in:v];
    _god = [self check:@"God mode at start" x:C2 y:y w:200 tip:@"You cannot die and HP, MP and stamina stay full." in:v];
    y += 26;
    _skipIntro = [self check:@"Skip the intro (straight to PRESS START)" x:L y:y w:320
                         tip:@"Confirms the autosave notice, fast-forwards the logos and skips the opening movie, so the game starts at the "
                             @"title screen in a few seconds. The story movies later on still play." in:v];
    y += 26;
    _log = [self check:@"Detailed log (slower)" x:L y:y w:320
                   tip:@"Writes the runtime's per-event lines to logs/last_run_err.txt (DES_LOG=1). Only when asked in an issue: it costs frames and grows fast." in:v];
    y += 34;

    // QoL fixes: options that change how the original game plays (off by default), kept apart from the rest.
    [self label:@"QoL Fixes (these change the original game)" x:L y:y w:W h:20 in:v].font =
        [NSFont boldSystemFontOfSize:NSFont.systemFontSize];
    y += 24;
    _easy = [self check:@"Easy mode at start" x:L + 10 y:y w:300
                    tip:@"Attacks that hit you take half as much HP. Falls, lava and poison may still do full damage. "
                        @"With god mode also on, god mode wins." in:v];
    y += 26;
    _omniroll = [self check:@"Locked-on rolls follow the stick (OmniRoll mod)" x:L + 10 y:y w:360
                        tip:@"Locked on, you roll exactly where the stick points instead of in one of 4 directions; unlocked diagonal rolls "
                            @"no longer go the mirrored way. \"Omnidirectional Roll\" by hamzafallahi (Nexus Mods, Demon's Souls mod 192), "
                            @"built into the port." in:v];
    y += 26;
    _mana = [self check:@"Mana regen (MP comes back over time)" x:L + 10 y:y w:360
                    tip:@"You slowly get MP back over time (3 MP a second of game time), like a mana-regenerating ring that is always on. DES_MANA_REGEN_RATE in Extra settings changes the rate (1-600 MP a minute)." in:v];
    y += 34;

    [self label:@"Input" x:L y:y + 4 w:92 h:20 in:v];
    _input = [self popup:@[@"Controller, keyboard and mouse", @"Controller only", @"Keyboard and mouse only"] x:X y:y w:240
                     tip:@"What the game listens to. A DualSense, DualShock 4 or Xbox controller works when connected; the button prompts follow what you last used." in:v];
    y += 36;

    [self label:@"Name" x:L y:y + 3 w:92 h:20 in:v];
    _name = [[NSTextField alloc] initWithFrame:NSMakeRect(X, y, 160, 22)];
    _name.placeholderString = @"Slayer";
    _name.delegate = self;
    _name.toolTip = @"The Mac build has no text box for the game's on-screen keyboard yet: the name you make a new character with comes from here. "
                    @"In co-op it is also the name the other player sees over you. Letters, digits and spaces, up to 16.";
    [v addSubview:_name];
    y += 34;

    [self label:@"Extra settings" x:L y:y + 3 w:92 h:20 in:v];
    _extra = [[NSTextField alloc] initWithFrame:NSMakeRect(X, y, W - (X - L), 22)];
    _extra.delegate = self;
    _extra.toolTip = @"For testing, or when asked in an issue: NAME=value pairs separated by spaces, e.g. RSX_ENGINE_VCACHE=0. "
                     @"They are set last, so they win over the choices above.";
    [v addSubview:_extra];
    y += 36;

    _play = [self button:@"PLAY" x:L y:y w:W h:46 action:@selector(onPlay:) tip:nil in:v];
    _play.bezelStyle = NSBezelStyleRegularSquare;
    _play.font = [NSFont systemFontOfSize:18 weight:NSFontWeightSemibold];
    _play.keyEquivalent = @"\r";
    y += 56;
    const CGFloat bw = (W - 3 * 8) / 4;
    _update = [self button:@"Check for updates" x:L - 4 y:y w:bw + 8 h:30 action:@selector(onUpdate:)
                       tip:@"Asks GitHub whether there is a newer version, shows what changed and, if you want, installs and rebuilds it in Terminal (mac/rebuild.sh)." in:v];
    [self button:@"Report a problem" x:L + (bw + 8) - 4 y:y w:bw + 8 h:30 action:@selector(onReport:)
             tip:@"Packs the log of your last run and this Mac's specs into a zip and opens a GitHub issue to attach it to." in:v];
    [self button:@"Controls" x:L + 2 * (bw + 8) - 4 y:y w:bw + 8 h:30 action:@selector(onControls:)
             tip:@"Change the keyboard and mouse keys. The game's button prompts follow them." in:v];
    _folders = [self button:@"Folders ▾" x:L + 3 * (bw + 8) - 4 y:y w:bw + 8 h:30 action:@selector(onFolders:)
                        tip:@"Saves, logs and the port's folder." in:v];
    for (NSView* b in v.subviews)
        if ([b isKindOfClass:NSButton.class] && b.frame.size.height == 30) ((NSButton*)b).font = [NSFont systemFontOfSize:11];
    y += 38;
    _status = [self label:@"" x:L y:y w:W h:20 in:v];
    _status.textColor = NSColor.secondaryLabelColor;
    _status.font = [NSFont systemFontOfSize:11];
    _status.maximumNumberOfLines = 1;
    _status.lineBreakMode = NSLineBreakByTruncatingTail;
    y += 20 + 12;

    v.frame = NSMakeRect(0, 0, W + 2 * L, y);
    _window = [[NSWindow alloc] initWithContentRect:v.frame
                                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
                                            backing:NSBackingStoreBuffered defer:NO];
    _window.title = @"Demon's Souls - Mac port launcher";
    _window.contentView = v;
    _window.delegate = self;
    [_window center];
}

- (void)writeControls {
    const Settings* s = &g_set;
    [_fps selectItemAtIndex:s->fps == FPS_30 ? 1 : s->fps == FPS_CUSTOM ? 2 : s->fps == FPS_UNLIMITED ? 3 : 0];
    [_size selectItemAtIndex:s->size];
    [_res selectItemAtIndex:s->res];
    int game = game_present(s->game) ? s->game : 0;
    for (int g = 0; g < GAME_COUNT; g++) {
        _games[g].state = g == game ? NSControlStateValueOn : NSControlStateValueOff;
        if (g) _games[g].enabled = game_present(g);
    }
    int sel = 0;
    for (int i = 0; i < BR_SOULS_N; i++) if (BR_SOULS[i] <= s->br_souls) sel = i;
    [_brSouls selectItemAtIndex:sel];
    _brSouls.enabled = game == GAME_BOSS_RUSH;
    [_randHp selectItemAtIndex:s->random_hp ? 1 : 0];
    [self fillRuns];
    [self showRandomRow:game];
    [_coop selectItemAtIndex:s->coop];
    _coopJoin.stringValue = g_coop_join;
    [self updateCoop];
    _movies.state = s->movies;
    _god.state = s->god;
    _easy.state = s->easy;
    _skipIntro.state = s->skip_intro;
    _omniroll.state = s->omniroll;
    _mana.state = s->mana;
    _log.state = s->log;
    [_input selectItemAtIndex:s->input];
    _name.stringValue = g_name;
    _extra.stringValue = g_extra;
    [self updateHint];
}
- (void)readControls {
    Settings* s = &g_set;
    { static const int codes[] = { FPS_60, FPS_30, FPS_CUSTOM, FPS_UNLIMITED };
      s->fps = codes[MAX(0, MIN(3, (int)_fps.indexOfSelectedItem))]; }
    s->size = (int)_size.indexOfSelectedItem;
    s->res = MAX(0, MIN(N_RES - 1, (int)_res.indexOfSelectedItem));
    for (int g = 0; g < GAME_COUNT; g++)
        if (_games[g].state == NSControlStateValueOn) s->game = g;
    s->br_souls = BR_SOULS[MAX(0, MIN(BR_SOULS_N - 1, (int)_brSouls.indexOfSelectedItem))];
    s->random_hp = _randHp.indexOfSelectedItem == 1;
    s->random_run = (int)_runPop.selectedItem.tag;
    s->movies = _movies.state == NSControlStateValueOn;
    s->god = _god.state == NSControlStateValueOn;
    s->easy = _easy.state == NSControlStateValueOn;
    s->skip_intro = _skipIntro.state == NSControlStateValueOn;
    s->omniroll = _omniroll.state == NSControlStateValueOn;
    s->mana = _mana.state == NSControlStateValueOn;
    s->log = _log.state == NSControlStateValueOn;
    s->input = (int)_input.indexOfSelectedItem;
    g_name = [_name.stringValue copy];
    g_extra = [_extra.stringValue copy];
    s->coop = MAX(COOP_OFF, MIN(COOP_JOIN, (int)_coop.indexOfSelectedItem));
    g_coop_join = [_coopJoin.stringValue copy];
}
- (void)changed:(id)sender { [self updateHint]; [self updateCoop]; [self readControls]; save_settings(); }
- (void)gameChosen:(NSButton*)sender {
    // switched to the Randomiser (g_set.game: the choice before): Game stands, the selected run's enemy HP comes back
    if (game_random((int)sender.tag) && !game_random(g_set.game)) {
        int game = (int)sender.tag, hp = _randHp.indexOfSelectedItem == 1;
        restore_run((int)_runPop.selectedItem.tag, &game, &hp);
        [_randHp selectItemAtIndex:hp];
    }
    for (NSButton* b in _games) b.state = b == sender ? NSControlStateValueOn : NSControlStateValueOff;
    _brSouls.enabled = sender.tag == GAME_BOSS_RUSH;
    [self showRandomRow:(int)sender.tag];
    [self changed:sender];
}
// Under Game: Boss rush souls, or with the Randomiser its Run (and Enemy HP with random enemies).
- (void)showRandomRow:(int)game {
    _runPop.hidden = _runLabel.hidden = !game_random(game);
    _brSouls.hidden = _brSoulsLabel.hidden = game_random(game);
    _randHp.hidden = _randHpLabel.hidden = !game_random_enemies(game);
}
- (void)fillRuns {   // keeps the run chosen in the box; the first time, the last played one
    NSMutableIndexSet* runs = [NSMutableIndexSet indexSet];
    int last = scan_runs(runs);
    int chosen = (int)_runPop.selectedItem.tag;   // 0 = nothing yet
    [_runPop removeAllItems];
    [runs enumerateIndexesUsingBlock:^(NSUInteger n, BOOL* stop) {
        NSString* mode = run_setting((int)n, @"mode");
        if ([mode isEqualToString:@"both"]) mode = @"items + enemies";
        [self->_runPop addItemWithTitle:mode.length ? [NSString stringWithFormat:@"Run %lu (%@)", (unsigned long)n, mode]
                                                 : [NSString stringWithFormat:@"Run %lu", (unsigned long)n]];
        self->_runPop.lastItem.tag = n;
    }];
    int next = runs.count ? (int)runs.lastIndex + 1 : 1;
    if (next <= 9999) {
        [_runPop addItemWithTitle:[NSString stringWithFormat:@"New run (%d)", next]];
        _runPop.lastItem.tag = next;
    }
    // a run that failed to build is not last.txt's: going back to that one would give it the new run's choices
    if (![_runPop selectItemWithTag:chosen] || !chosen) [_runPop selectItemWithTag:last];
    // The box is as wide as its longest name ("Run 12 (items + enemies)" was cut off at 160), and Enemy HP
    // has the rest of the row.
    const CGFloat right = NSMaxX(_randHp.frame);
    NSRect r = _runPop.frame;
    [_runPop sizeToFit];
    r.size.width = MIN(MAX(ceil(_runPop.frame.size.width), 160), 210);
    _runPop.frame = r;
    NSRect lr = _randHpLabel.frame;
    lr.origin.x = NSMaxX(r) + 8;
    _randHpLabel.frame = lr;
    NSRect pr = _randHp.frame;
    pr.origin.x = NSMaxX(lr) + 2;
    pr.size.width = right - pr.origin.x;
    _randHp.frame = pr;
}
- (void)runChosen:(id)sender {
    int game = 0, hp = _randHp.indexOfSelectedItem == 1;
    for (int g = 0; g < GAME_COUNT; g++)
        if (_games[g].state == NSControlStateValueOn) game = g;
    restore_run((int)_runPop.selectedItem.tag, &game, &hp);   // a new run has no settings: the choices stay
    for (NSButton* b in _games) b.state = b.tag == game ? NSControlStateValueOn : NSControlStateValueOff;
    [_randHp selectItemAtIndex:hp];
    [self showRandomRow:game];
    [self changed:sender];
}
- (void)controlTextDidEndEditing:(NSNotification*)n { [self readControls]; save_settings(); }

// The line under the frame rate: what the choice does on this screen.
- (void)updateHint {
    long hz = NSScreen.mainScreen.maximumFramesPerSecond;
    if (_fps.indexOfSelectedItem == 1) _fpsHint.stringValue = @"The game's original frame rate.";
    else if (_fps.indexOfSelectedItem >= 2)
        _fpsHint.stringValue = _fps.indexOfSelectedItem == 3
            ? @"As fast as the Mac runs it. Not paced to the screen: it can look uneven."
            : [NSString stringWithFormat:@"Smooth where the Mac holds it and it divides your screen's %ld Hz; heavy areas drop to an even lower rate.", hz];
    else if (hz % 60 == 0)
        _fpsHint.stringValue = [NSString stringWithFormat:@"Twice the original, at real game speed. Your screen goes up to %ld Hz, a multiple of 60.", hz];
    else
        _fpsHint.stringValue = [NSString stringWithFormat:@"Twice the original, at real game speed. May look uneven on your %ld Hz screen.", hz];
}

// The Co-op row: the address box for Join, this Mac's addresses for Host, and a line under them. Boss rush
// greys it out, as mac/play.sh ignores co-op then.
- (void)updateCoop {
    NSInteger c = _coop.indexOfSelectedItem;
    BOOL rnd = NO;   // the Randomiser greys Co-op out as Boss rush does
    for (int g = GAME_RANDOM_ITEMS; g <= GAME_RANDOM_BOTH; g++) rnd = rnd || _games[g].state == NSControlStateValueOn;
    BOOL rush = rnd || _games[GAME_BOSS_RUSH].state == NSControlStateValueOn;
    _coop.enabled = !rush;
    _coopJoin.hidden = c != COOP_JOIN;
    _coopJoin.enabled = !rush;
    _coopInfo.hidden = rush || c != COOP_HOST;
    _coopWan.hidden = _coopInfo.hidden;
    _coopHint.hidden = !_coopWan.hidden;   // Host: the internet lines take the hint's place
    // Asked again on each pick of Host (the Mac may have changed networks since), never twice at once.
    if (c == COOP_HOST && !rush && _coopShown != COOP_HOST && _wanState != WAN_ASKING) [self askWan];
    _coopShown = rush ? COOP_OFF : c;
    _coopCode = nil;
    if (c == COOP_HOST) {
        NSArray<NSString*>* ips = local_ipv4();
        NSString* lan = ips.count ? [@"On your network: " stringByAppendingString:[ips componentsJoinedByString:@", "]]
                                  : @"On your network: this Mac is not on one";
        // A private or shared address from the router means another NAT sits in front of it: opening ports on this
        // router cannot let a friend in, so say that instead of showing an address that will not work.
        NSString* wan, *wanTip;
        // Over the internet the other player can host instead: the same for every reason this Mac cannot (the
        // tooltip has the reason, and port forwarding / Tailscale for who wants them).
        NSString* const CANT_HOST = @"Your connection can't host over the internet. Ask your friend to host, then pick Join and type their code.";
        if (_wanState != WAN_DONE) {
            wan = @"Over the internet: asking the router...";
            wanTip = @"Asking your router for its public address.";
        } else if (!_wanIP) {
            wan = CANT_HOST;
            wanTip = @"No router answered (UPnP or NAT-PMP is off, or not there). Over the internet, forward TCP+UDP 36100 "
                     @"and UDP 3658 on your router to this Mac and tell the other player your public address, or use Tailscale.";
        } else if (_wanKind == DS_UPNP_ADDR_SHARED) {
            wan = CANT_HOST;
            wanTip = [NSString stringWithFormat:@"Your router's outside address is %@, an address your internet provider shares "
                      @"between customers (carrier-grade NAT). Nobody outside can reach this Mac through it, even with the ports "
                      @"open: use Tailscale, or ask your provider for a public IPv4 address.", _wanIP];
        } else if (_wanKind != DS_UPNP_ADDR_PUBLIC) {
            wan = CANT_HOST;
            wanTip = [NSString stringWithFormat:@"Your router's outside address is %@, a private one: it is behind another "
                      @"router (double NAT), and ports opened on this one do not reach the internet. Use Tailscale, or set the "
                      @"first router to bridge mode.", _wanIP];
        } else {
            char code[80] = "";
            if (ds_joincode_encode(_wanIP.UTF8String, code, sizeof code) == 1 && code[0]) _coopCode = @(code);
            wan = _coopCode ? [NSString stringWithFormat:@"Your join code: %@\nYour friend picks Join and types it.", _coopCode]
                            : [NSString stringWithFormat:@"Over the internet: %@\nThe game opens its ports on your router by itself.", _wanIP];
            wanTip = [NSString stringWithFormat:@"The join code is %@, your router's public address, as four words: over the "
                      @"internet the other player types the code (or that address) under Join. While you host, the game asks the "
                      @"router to forward TCP+UDP 36100 and UDP 3658 to this Mac and closes them when it quits.", _wanIP];
        }
        // one line for each, so both can be read and copied; the tooltip explains them
        _coopInfo.stringValue = lan;
        _coopWan.stringValue = wan;
        _coopWan.toolTip = wanTip;
        _coopInfo.toolTip = [NSString stringWithFormat:@"%@\n\nThis Mac: %@. On the same network tell the other player your "
                             @"home network's address (often 192.168.x.x or 10.x.x.x), or from anywhere your Tailscale address "
                             @"(100.x.x.x).", wanTip, ips.count ? [ips componentsJoinedByString:@", "] : @"no address"];
    }
    _coopCopy.hidden = _coopWan.hidden || !_coopCode;
    _coopHint.stringValue = rnd ? @"Not with the Randomiser: pick Normal to play co-op."
                          : rush ? @"Not with Boss rush: pick another game to play co-op."
                          : c == COOP_HOST ? @""
                          : c == COOP_JOIN ? @"Type the host's join code (e.g. amber-tiger-lake-moon), or its address on the same network."
                          : @"Play together: one of you hosts, the other joins with the host's join code.";
}

- (void)copyCode:(id)sender {
    if (!_coopCode) return;
    [NSPasteboard.generalPasteboard clearContents];
    [NSPasteboard.generalPasteboard setString:_coopCode forType:NSPasteboardTypeString];
}

// The router's public address, off the main thread: finding the router and its answer can take a few seconds.
- (void)askWan {
    _wanState = WAN_ASKING;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        char buf[64] = "";
        BOOL found = ds_upnp_external_ip(buf, sizeof buf, 0) == 1;
        NSString* ip = found && buf[0] ? @(buf) : nil;
        int kind = ip ? ds_upnp_classify(buf) : DS_UPNP_ADDR_INVALID;
        dispatch_async(dispatch_get_main_queue(), ^{
            self.wanIP = ip;
            self.wanKind = kind;
            self.wanState = WAN_DONE;
            [self updateCoop];
        });
    });
}

- (void)updateStatus {
    NSString* s;
    if (!built()) s = @"Not built yet: see docs/MACOS.md (mac/install.sh).";
    else {
        s = [NSString stringWithFormat:@"%@  ·  %@", sysctl_string("machdep.cpu.brand_string"),
             game_present(0) ? @"ready to play" : @"game files missing: see docs/MACOS.md"];
        NSString* v = [[NSString stringWithContentsOfFile:at(@"VERSION") encoding:NSUTF8StringEncoding error:nil]
                       stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        if (v.length && v.length < 40) s = [s stringByAppendingFormat:@"  ·  %@", v];
        if (g_set.movies && !have_ffmpeg()) s = [s stringByAppendingString:@"  ·  no FFmpeg: movies are skipped"];
    }
    if (_updateNotice.length && built()) s = [NSString stringWithFormat:@"%@ newer change(s) on GitHub: press Check for updates.", _updateNotice];
    if (_game) s = @"Playing. The logos and the first load take about a minute.";
    _status.stringValue = s;
}

- (void)message:(NSString*)text info:(NSString*)info {
    NSAlert* a = [NSAlert new];
    a.messageText = text;
    a.informativeText = info ?: @"";
    [a runModal];
}

// Checks before a start; NO = a message was shown.
- (BOOL)canPlay {
    if (!built()) {
        NSAlert* a = [NSAlert new];
        a.messageText = @"The game is not built yet (port/build_mac).";
        a.informativeText = @"mac/install.sh builds it from your disc image. docs/MACOS.md has the steps.";
        [a addButtonWithTitle:@"Open the guide"];
        [a addButtonWithTitle:@"Cancel"];
        if ([a runModal] == NSAlertFirstButtonReturn) [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:at(@"docs/MACOS.md")]];
        return NO;
    }
    if (!game_present(g_set.game)) {
        NSArray* how = @[@"The game files are not in the game folder. See docs/MACOS.md (mac/install.sh).",
                         @"The PC Remaster mod is not installed (game_remaster). See \"Optional: PC Remaster mod\" in README.md.",
                         @"No models imported yet (game_mod). See models/README.txt.",
                         @"The game files are not in the game folder. See docs/MACOS.md (mac/install.sh)."];
        [self message:how[g_set.game < 4 ? g_set.game : 0] info:nil];   // the Randomiser plays from game too
        return NO;
    }
    if (coop_on(&g_set) && g_set.coop == COOP_JOIN) {
        NSString* host = coop_address();
        if (!host.length) { [self message:@"Co-op: Join needs the host's join code or address." info:@"Type it in the box next to Co-op. The host's launcher shows it when Co-op is set to Host."]; return NO; }
        // spaces are fine (coop_address made them '-'): only a list of several is turned away
        if ([host rangeOfCharacterFromSet:[NSCharacterSet characterSetWithCharactersInString:@",;"]].location != NSNotFound) {
            [self message:@"Co-op: type one join code or address in the Join box (no commas or semicolons)."
                     info:host];
            return NO;
        }
        if (coop_code_typo()) {
            [self message:@"That join code has a word that isn't a code word: check the spelling." info:host];
            return NO;
        }
    }
    NSString* bad = nil;
    if (!parse_extra(g_extra, [NSMutableArray array], &bad)) {
        [self message:@"Extra settings are NAME=value pairs separated by spaces; this one is not:" info:bad];
        return NO;
    }
    return YES;
}

- (void)onPlay:(id)sender {
    if (_game) return;
    [_window makeFirstResponder:nil];
    [self readControls];
    if (!save_settings()) { [self message:@"Could not write launcher.ini." info:g_ini_path]; return; }
    if (![self canPlay]) return;
    _game = start_game(&g_set);
    if (!_game) { [self message:@"Could not start mac/play.sh." info:nil]; return; }
    _play.enabled = NO;
    _update.enabled = NO;
    _play.title = @"Playing...";
    [self updateStatus];
    __weak App* me = self;
    _game.terminationHandler = ^(NSTask* t) {
        int code = t.terminationReason == NSTaskTerminationReasonExit ? t.terminationStatus : 128 + t.terminationStatus;
        dispatch_async(dispatch_get_main_queue(), ^{ [me gameDone:code]; });
    };
    [_window miniaturize:nil];
}
- (void)gameDone:(int)code {
    _game = nil;
    [self fillRuns];   // a new run is one of them now
    _play.enabled = YES;
    _update.enabled = YES;
    _play.title = @"PLAY";
    [self updateStatus];
    [_window deminiaturize:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (code == 0) return;
    NSAlert* a = [NSAlert new];
    a.alertStyle = NSAlertStyleWarning;
    a.messageText = [NSString stringWithFormat:@"Demon's Souls stopped with an error (exit code %d).", code];
    a.informativeText = @"The log of this run is in logs/last_run_err.txt.\n\nMake a report now? It packs the log and this Mac's specs into a zip for a GitHub issue.";
    [a addButtonWithTitle:@"Make a report"];
    [a addButtonWithTitle:@"Not now"];
    if ([a runModal] == NSAlertFirstButtonReturn) [self onReport:nil];
}

- (void)onReport:(id)sender {
    NSString* why = nil;
    NSString* zip = make_report(&why);
    if (!zip) { [self message:@"Report a problem" info:why]; return; }
    [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:zip]]];
    NSAlert* a = [NSAlert new];
    a.messageText = @"The report is ready.";
    a.informativeText = [NSString stringWithFormat:@"%@ is shown in Finder. Open a new GitHub issue and drag it in?", zip.lastPathComponent];
    [a addButtonWithTitle:@"Open GitHub"];
    [a addButtonWithTitle:@"Not now"];
    if ([a runModal] == NSAlertFirstButtonReturn) [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:kIssues]];
}

- (void)openFolder:(NSMenuItem*)item {
    NSString* p = item.representedObject;
    if (!exists(p)) { [self message:@"There is nothing here yet:" info:p]; return; }
    [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:p]];
}
- (void)onFolders:(NSButton*)sender {
    NSMenu* m = [NSMenu new];
    const char* gd = getenv("PS3_GAMEDATA_ROOT");
    NSString* saves = [(gd && *gd) ? @(gd) : at(@"gamedata") stringByAppendingPathComponent:@"dev_hdd0/home/00000001/savedata"];
    NSArray* items = @[@[@"Saves", saves], @[@"Boss rush: saves, splits and results (bossrush)", at(@"bossrush")],
                       @[@"Co-op: saves (coop)", at(@"coop")],
                       @[@"Randomiser: saves and seed (random)", at(@"random")],
                       @[@"Logs of the last run", log_dir()], @[@"-", @""],
                       @[@"Keyboard and mouse button icons (textures/kbm)", at(@"textures/kbm")], @[@"-", @""], @[@"The port's folder", g_root]];
    for (NSArray* it in items) {
        if ([it[0] isEqualToString:@"-"]) { [m addItem:NSMenuItem.separatorItem]; continue; }
        NSMenuItem* mi = [m addItemWithTitle:it[0] action:@selector(openFolder:) keyEquivalent:@""];
        mi.target = self;
        mi.representedObject = it[1];
    }
    [m popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, sender.bounds.size.height + 4) inView:sender];
}

// "Check for updates" asks GitHub (git fetch) off the main thread, so a slow network never freezes the
// window. quiet = the check at start: only the status line.
- (void)checkUpdates:(BOOL)quiet {
    if (_checking) return;
    if (!exists(at(@".git"))) {
        if (quiet) return;
        NSAlert* a = [NSAlert new];
        a.messageText = @"This copy was not made with git, so it cannot update itself.";
        a.informativeText = @"The newest version is on the GitHub releases page.";
        [a addButtonWithTitle:@"Open GitHub"];
        [a addButtonWithTitle:@"Cancel"];
        if ([a runModal] == NSAlertFirstButtonReturn) [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:kReleases]];
        return;
    }
    _checking = YES;
    if (!quiet) { _update.enabled = NO; _status.stringValue = @"Asking GitHub..."; }
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        // no prompt nobody could answer; give up on a connection that stalls under 1 KB/s for 20 s
        NSDictionary* env = @{@"GIT_TERMINAL_PROMPT": @"0", @"GIT_HTTP_LOW_SPEED_LIMIT": @"1000", @"GIT_HTTP_LOW_SPEED_TIME": @"20"};
        NSString* out = nil, *count = nil, *log = nil, *dirty = nil, *ahead = nil;
        BOOL fetched = run_tool(@"/usr/bin/git", @[@"fetch", @"--quiet", @"origin", @"main"], env, 90, &out);
        BOOL counted = fetched && run_tool(@"/usr/bin/git", @[@"rev-list", @"--count", @"HEAD..origin/main"], nil, 20, &count);
        if (counted && count.intValue > 0) {
            run_tool(@"/usr/bin/git", @[@"log", @"--format=- %s", @"-n", @"12", @"HEAD..origin/main"], nil, 20, &log);
            run_tool(@"/usr/bin/git", @[@"status", @"--porcelain", @"--untracked-files=no"], nil, 20, &dirty);
            run_tool(@"/usr/bin/git", @[@"rev-list", @"--count", @"origin/main..HEAD"], nil, 20, &ahead);
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            self.checking = NO;
            self.update.enabled = self.game == nil;
            int behind = counted ? count.intValue : 0;
            self.updateNotice = behind > 0 ? [NSString stringWithFormat:@"%d", behind] : nil;
            [self updateStatus];
            if (quiet) return;
            if (!fetched) { [self message:@"Could not reach GitHub." info:[out stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]]; return; }
            if (behind <= 0) { [self message:@"You have the newest version." info:nil]; return; }
            BOOL own = [dirty stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet].length || ahead.intValue > 0;
            NSAlert* a = [NSAlert new];
            a.messageText = [NSString stringWithFormat:@"%d newer change%s on GitHub", behind, behind == 1 ? "" : "s"];
            a.informativeText = [NSString stringWithFormat:@"%@%@%@", log ?: @"", behind > 12 ? @"...\n" : @"",
                                 own ? @"\nThis folder has changes of its own (edited files or commits GitHub does not have), so the launcher will not update it: "
                                       @"use git yourself."
                                     : @"\nUpdate now? Terminal opens, gets them (git pull) and rebuilds what changed (mac/rebuild.sh)."];
            if (!own) [a addButtonWithTitle:@"Update and rebuild"];
            [a addButtonWithTitle:own ? @"OK" : @"Not now"];
            if (!own && [a runModal] == NSAlertFirstButtonReturn) [self runUpdate];
            else if (own) [a runModal];
        });
    });
}
- (void)onUpdate:(id)sender { [self checkUpdates:NO]; }
- (void)runUpdate {
    NSString* script = [NSString stringWithFormat:@"#!/bin/zsh\ncd %@ || exit 1\n"
                        @"git pull --ff-only origin main && mac/rebuild.sh toolkit lift build && echo && echo 'Updated. You can close this window and press PLAY.'\n",
                        [NSString stringWithFormat:@"'%@'", [g_root stringByReplacingOccurrencesOfString:@"'" withString:@"'\\''"]]];
    NSString* path = at(@"cache/launcher_update.command");
    [NSFileManager.defaultManager createDirectoryAtPath:at(@"cache") withIntermediateDirectories:YES attributes:nil error:nil];
    if (![script writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:nil]) { [self message:@"Could not write the update script." info:path]; return; }
    [NSFileManager.defaultManager setAttributes:@{NSFilePosixPermissions: @0755} ofItemAtPath:path error:nil];
    [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:path]];
    _updateNotice = nil;
    [self updateStatus];
}

// ----- the Controls window -----
- (NSButton*)slotButton:(int)slot { return [_keysPanel.contentView viewWithTag:K_SLOT + slot]; }
- (void)keysRefresh {
    for (int a = 0; a < N_ACTIONS; a++)
        for (int k = 0; k < 2; k++) {
            int slot = a * 2 + k;
            [self slotButton:slot].title = slot == _listen ? @"press a key..." : key_label(g_keys[a][k]);
        }
}
- (void)keysSay:(NSString*)t { _keysStatus.stringValue = t; }
- (void)keysChangedNow {
    _keysChanged = YES;
    g_keys_custom = YES;
    save_settings();
}
- (void)bind:(NSString*)name {
    int a = _listen / 2, k = _listen % 2;
    _listen = -1;
    NSMutableArray<NSString*>* moved = [NSMutableArray array];
    for (int b = 0; b < N_ACTIONS; b++)
        for (int j = 0; j < 2; j++)
            if ([g_keys[b][j] isEqualToString:name] && !(b == a && j == k)) {
                g_keys[b][j] = @"";
                if (b != a) [moved addObject:@(ACTIONS[b].label)];
            }
    g_keys[a][k] = name;
    if (!g_keys[a][0].length) { g_keys[a][0] = g_keys[a][1]; g_keys[a][1] = @""; }
    [self keysChangedNow];
    [self keysRefresh];
    [self keysSay:moved.count ? [NSString stringWithFormat:@"%@ is now %s (taken off %@).", key_label(name), ACTIONS[a].label, [moved componentsJoinedByString:@", "]]
                              : [NSString stringWithFormat:@"%@ is now %s.", key_label(name), ACTIONS[a].label]];
}
- (void)slotClicked:(NSButton*)b {
    _listen = (int)b.tag - K_SLOT;
    [self keysRefresh];
    [self keysSay:[NSString stringWithFormat:@"Press the key or mouse button for %s (Esc cancels).", ACTIONS[_listen / 2].label]];
}
- (void)keysReset:(id)sender {
    _listen = -1;
    default_keys();
    [self keysChangedNow];
    [self keysRefresh];
    [self keysSay:@"Back to the default keys."];
}
- (void)keysDone:(id)sender { [_keysPanel close]; }

// Keys and mouse buttons while the Controls window is up: nil = the event was used here.
- (NSEvent*)keysEvent:(NSEvent*)e {
    if (e.window != _keysPanel) return e;
    BOOL mouse = e.type == NSEventTypeLeftMouseDown || e.type == NSEventTypeRightMouseDown || e.type == NSEventTypeOtherMouseDown;
    if (_listen < 0) {
        if (e.type == NSEventTypeRightMouseDown) {   // right-click a slot: clear it
            NSView* hit = [_keysPanel.contentView hitTest:[_keysPanel.contentView.superview convertPoint:e.locationInWindow fromView:nil]];
            if ([hit isKindOfClass:NSButton.class] && hit.tag >= K_SLOT) {
                int slot = (int)hit.tag - K_SLOT, a = slot / 2;
                g_keys[a][slot % 2] = @"";
                if (!g_keys[a][0].length) { g_keys[a][0] = g_keys[a][1]; g_keys[a][1] = @""; }
                [self keysChangedNow];
                [self keysRefresh];
                [self keysSay:[NSString stringWithFormat:@"%s%@", ACTIONS[a].label, g_keys[a][0].length ? @": one key less." : @" has no key now."]];
                return nil;
            }
        }
        return e;
    }
    NSString* name = nil;
    if (mouse) {
        static NSString* const btn[] = {@"LMB", @"RMB", @"MMB", @"MB4", @"MB5"};
        if (e.buttonNumber >= 0 && e.buttonNumber < 5) name = btn[e.buttonNumber];
    } else if (e.type == NSEventTypeKeyDown) {
        if (e.keyCode == 0x35) { _listen = -1; [self keysRefresh]; [self keysSay:@"Cancelled."]; return nil; }
        name = key_name_of_code(e.keyCode);
    } else if (e.type == NSEventTypeFlagsChanged) {
        NSEventModifierFlags f = e.modifierFlags & (NSEventModifierFlagShift | NSEventModifierFlagControl | NSEventModifierFlagOption);
        if (!f) return nil;                          // a modifier going up
        name = key_name_of_code(e.keyCode);
        if (!name) return e;                         // Command, Caps Lock, fn
    }
    if (!name) { [self keysSay:@"That key cannot be used (Command frees the mouse in the game). Pick another one."]; return nil; }
    [self bind:name];
    return nil;
}

- (void)buildKeysPanel {
    const CGFloat CW = 316, RH = 28, TOP = 64;
    const int ROWS = (N_ACTIONS + 1) / 2;
    const CGFloat cw = 12 + 2 * CW + 8 + 12;
    Flipped* v = [[Flipped alloc] initWithFrame:NSMakeRect(0, 0, cw, TOP + ROWS * RH + 8 + 42 + 40)];
    NSTextField* help = [self label:@"Click a slot, then press the key or mouse button for it. Right-click a slot to clear it. Two keys per action; a key goes to "
                                    @"one action only. Fixed: Esc and Command free the mouse; the wheel moves through the item slots. In menus the left / right mouse "
                                    @"buttons always confirm / go back. A DualSense, DualShock 4 or Xbox controller always works too."
                                  x:12 y:8 w:cw - 24 h:TOP - 14 in:v];
    help.font = [NSFont systemFontOfSize:11];
    for (int a = 0; a < N_ACTIONS; a++) {
        int col = a / ROWS, row = a % ROWS;
        CGFloat x = 12 + col * (CW + 8), y = TOP + row * RH;
        [self label:@(ACTIONS[a].label) x:x y:y + 4 w:128 h:20 in:v];
        for (int k = 0; k < 2; k++) {
            NSButton* b = [self button:@"" x:x + 126 + k * 94 y:y - 2 w:96 h:28 action:@selector(slotClicked:) tip:nil in:v];
            b.tag = K_SLOT + a * 2 + k;
            b.font = [NSFont systemFontOfSize:11];
        }
    }
    CGFloat y = TOP + ROWS * RH + 8;
    _keysStatus = [self label:@"" x:12 y:y w:cw - 24 h:36 in:v];
    _keysStatus.textColor = NSColor.secondaryLabelColor;
    y += 42;
    [self button:@"Reset to defaults" x:8 y:y w:150 h:30 action:@selector(keysReset:) tip:nil in:v];
    NSButton* done = [self button:@"Done" x:cw - 8 - 100 y:y w:100 h:30 action:@selector(keysDone:) tip:nil in:v];
    done.keyEquivalent = @"\r";
    _keysPanel = [[NSPanel alloc] initWithContentRect:v.frame styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                              backing:NSBackingStoreBuffered defer:NO];
    _keysPanel.title = @"Controls - keyboard and mouse";
    _keysPanel.contentView = v;
    _keysPanel.releasedWhenClosed = NO;
    _keysPanel.delegate = self;
    _listen = -1;
    _keysChanged = NO;
    [self keysRefresh];
    [self keysSay:@"The button prompts in the game follow these keys."];
}
- (void)onControls:(id)sender {
    if (_keysPanel.visible) { [_keysPanel makeKeyAndOrderFront:nil]; return; }
    [self buildKeysPanel];
    NSRect f = _window.frame;
    [_keysPanel setFrameTopLeftPoint:NSMakePoint(f.origin.x + 20, NSMaxY(f) - 20)];
    __weak App* me = self;
    _keyMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown | NSEventMaskFlagsChanged | NSEventMaskLeftMouseDown |
                                                                NSEventMaskRightMouseDown | NSEventMaskOtherMouseDown
                                                        handler:^NSEvent*(NSEvent* e) { return [me keysEvent:e]; }];
    [_keysPanel makeKeyAndOrderFront:nil];
}
- (void)windowWillClose:(NSNotification*)n {
    if (n.object == _keysPanel) {
        if (_keyMonitor) { [NSEvent removeMonitor:_keyMonitor]; _keyMonitor = nil; }
        _listen = -1;
    } else if (n.object == _window) {
        [self readControls];
        save_settings();
    }
}

// ----- the application -----
- (void)buildMenu {
    NSMenu* bar = [NSMenu new], *app = [NSMenu new], *edit = [NSMenu new];
    [bar addItemWithTitle:@"" action:nil keyEquivalent:@""].submenu = app;
    [app addItemWithTitle:@"Hide Demon's Souls Launcher" action:@selector(hide:) keyEquivalent:@"h"];
    [app addItemWithTitle:@"Quit Demon's Souls Launcher" action:@selector(terminate:) keyEquivalent:@"q"];
    NSMenuItem* e = [bar addItemWithTitle:@"Edit" action:nil keyEquivalent:@""];
    edit.title = @"Edit";
    e.submenu = edit;
    [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    NSApp.mainMenu = bar;
}
- (void)snapshot:(NSView*)v to:(NSString*)path {
    [v layoutSubtreeIfNeeded];
    NSBitmapImageRep* rep = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
    [v cacheDisplayInRect:v.bounds toBitmapImageRep:rep];
    [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:path atomically:YES];
}
- (void)applicationDidFinishLaunching:(NSNotification*)n {
    [self buildMenu];
    [self buildWindow];
    [self writeControls];
    [self updateStatus];
    NSArray<NSString*>* args = NSProcessInfo.processInfo.arguments;
    NSUInteger si = [args indexOfObject:@"--snapshot"], sk = [args indexOfObject:@"--snapshot-controls"];
    if (si != NSNotFound && si + 1 < args.count) {
        // Host: the router is asked off the main thread, so wait for its answer (6 s at most; DES_SNAPSHOT_WAIT_MS=0
        // draws at once, with "asking the router...")
        const char* w = getenv("DES_SNAPSHOT_WAIT_MS");
        NSDate* end = [NSDate dateWithTimeIntervalSinceNow:(w ? atoi(w) : 6000) / 1000.0];
        while (_wanState == WAN_ASKING && end.timeIntervalSinceNow > 0)
            [NSRunLoop.currentRunLoop runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        [self snapshot:_window.contentView to:args[si + 1]];
        exit(0);
    }
    if (sk != NSNotFound && sk + 1 < args.count) { [self buildKeysPanel]; [self snapshot:_keysPanel.contentView to:args[sk + 1]]; exit(0); }
    [_window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (built()) [self checkUpdates:YES];
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)a { return _game == nil; }
- (BOOL)applicationSupportsSecureRestorableState:(NSApplication*)a { return YES; }
@end

int main(int argc, const char** argv) {
    @autoreleasepool {
        BOOL play = NO, report = NO;
        for (int i = 1; i < argc; i++) {
            if (!strcmp(argv[i], "--play")) play = YES;
            if (!strcmp(argv[i], "--report-only")) report = YES;
        }
        if (!find_root()) {
            if (play || report) { fprintf(stderr, "DemonsSoulsLauncher: mac/play.sh not found next to the app (set DES_ROOT)\n"); return 2; }
            [NSApplication sharedApplication];
            NSAlert* a = [NSAlert new];
            a.messageText = @"The port's folder was not found.";
            a.informativeText = @"Keep DemonsSoulsLauncher.app in the folder that holds mac/play.sh (mac/rebuild.sh build puts it there).";
            [a runModal];
            return 2;
        }
        const char* ini = getenv("DES_LAUNCHER_INI");
        g_ini_path = (ini && *ini) ? @(ini) : at(@"launcher.ini");
        default_keys();
        load_settings();
        if (report) {
            NSString* why = nil, *zip = make_report(&why);
            if (!zip) { fprintf(stderr, "%s\n", why.UTF8String); return 1; }
            printf("%s\n", zip.UTF8String);
            return 0;
        }
        if (play) {   // for a Dock shortcut or a script: the saved settings, no window
            NSString* bad = nil;
            if (!built() || !game_present(g_set.game) || !parse_extra(g_extra, [NSMutableArray array], &bad) ||
                (coop_on(&g_set) && g_set.coop == COOP_JOIN && (!coop_address().length || coop_code_typo()))) {
                fprintf(stderr, "DemonsSoulsLauncher: not ready to play (open the launcher for the reason)\n");
                return 1;
            }
            NSTask* t = start_game(&g_set);
            if (!t) return 1;
            [t waitUntilExit];
            return t.terminationStatus;
        }
        NSApplication* app = [NSApplication sharedApplication];
        app.activationPolicy = NSApplicationActivationPolicyRegular;
        App* d = [App new];
        app.delegate = d;
        [app run];
    }
    return 0;
}
