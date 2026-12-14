// project/launcher/launcher_install.h on any machine: the '@@' parser and the eligibility rules against the same golden
// vectors as the Python tests (progress_vectors.txt, eligibility_vectors.txt), the line splitter, weighted progress and
// ETA, the install state, input checks and the report scrubber.
#include "launcher_install.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#ifndef DS_TEST_DIR
#define DS_TEST_DIR "."
#endif

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)
#define CHECK_EQ(a, b) do { auto va_ = (a); auto vb_ = (b); if (!(va_ == vb_)) { std::fprintf(stderr, "%s:%d: %s != %s\n", __FILE__, __LINE__, #a, #b); ++g_fail; } } while (0)

static std::vector<std::string> split_tabs(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    for (;;) {
        size_t j = s.find('\t', i);
        if (j == std::string::npos) { out.push_back(s.substr(i)); break; }
        out.push_back(s.substr(i, j - i));
        i = j + 1;
    }
    return out;
}

static std::vector<std::string> read_lines(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { std::fprintf(stderr, "cannot open %s\n", path.c_str()); std::exit(2); }
    std::vector<std::string> out;
    std::string ln;
    while (std::getline(f, ln)) {
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        if (ln.empty() || ln[0] == '#') continue;
        out.push_back(ln);
    }
    return out;
}

static li::Kind kind_from(const std::string& k) {
    for (li::Kind c : {li::Kind::Log, li::Kind::Progress, li::Kind::Step, li::Kind::Need, li::Kind::Error, li::Kind::Done})
        if (k == li::kind_name(c)) return c;
    std::fprintf(stderr, "bad kind %s\n", k.c_str());
    std::exit(2);
}

static void test_protocol_vectors() {
    auto lines = read_lines(std::string(DS_TEST_DIR) + "/progress_vectors.txt");
    CHECK(lines.size() > 25);
    for (const auto& ln : lines) {
        auto f = split_tabs(ln);
        while (f.size() < 5) f.push_back("");
        li::Record want;
        want.kind = kind_from(f[1]); want.a = f[2]; want.b = f[3]; want.c = f[4];
        li::Record got = li::parse_line(f[0]);
        if (!(got == want)) {
            std::fprintf(stderr, "vector failed: [%s]\n  got  %s|%s|%s|%s\n  want %s|%s|%s|%s\n", f[0].c_str(), li::kind_name(got.kind),
                         got.a.c_str(), got.b.c_str(), got.c.c_str(), li::kind_name(want.kind), want.a.c_str(), want.b.c_str(), want.c.c_str());
            ++g_fail;
        }
    }
    CHECK(li::parse_line("@@step game start 0\r\n") == li::parse_line("@@step game start 0"));
}

static void test_eligibility_vectors() {
    auto lines = read_lines(std::string(DS_TEST_DIR) + "/eligibility_vectors.txt");
    CHECK(lines.size() > 20);
    for (const auto& ln : lines) {
        auto f = split_tabs(ln);
        // name kind path realpath size mtime dev ino deleted verified kit | 13 state fields | expected
        CHECK_EQ(f.size(), (size_t)(11 + 1 + 13 + 1 + 1));
        if (f.size() != 27) continue;
        li::RecordedSource m;
        m.kind = f[1]; m.path = f[2]; m.realpath = f[3]; m.size = std::stoll(f[4]); m.mtime_ns = std::stoll(f[5]);
        m.dev = std::stoull(f[6]); m.ino = std::stoull(f[7]); m.deleted = f[8] == "1"; m.verified = f[9] == "1";
        std::string kit = f[10];
        li::FileState st;
        st.exists = f[12] == "1"; st.is_file = f[13] == "1"; st.is_symlink = f[14] == "1"; st.is_reparse = f[15] == "1";
        st.size = std::stoll(f[16]); st.mtime_ns = std::stoll(f[17]); st.dev = std::stoull(f[18]); st.ino = std::stoull(f[19]);
        st.realpath = f[20]; st.locked = f[21] == "1"; st.mounted = f[22] == "1"; st.network = f[23] == "1"; st.readonly = f[24] == "1";
        std::string want = f[26], got;
        for (const auto& r : li::delete_eligible(m, st, kit, false)) got += (got.empty() ? "" : ",") + r;
        if (got.empty()) got = "-";
        if (got != want) { std::fprintf(stderr, "eligibility [%s]: got %s, want %s\n", f[0].c_str(), got.c_str(), want.c_str()); ++g_fail; }
    }
}

static void test_windows_paths() {
    using namespace li;
    // on Windows the compare folds case and treats / and \ alike
    CHECK(is_inside("C:\\Games\\DS\\x.iso", "c:/games/ds", true));
    CHECK(is_inside("C:\\Games\\DS", "C:\\Games\\DS\\", true));
    CHECK(!is_inside("C:\\Games\\DS2\\x.iso", "C:\\Games\\DS", true));
    CHECK(!is_inside("C:\\Games\\ds\\x.iso", "C:\\Games\\DS", false));
    CHECK(is_drive_root("C:\\")); CHECK(is_drive_root("D:/")); CHECK(is_drive_root("/")); CHECK(!is_drive_root("C:\\a"));
    RecordedSource m; m.kind = "iso"; m.path = "D:\\Discs\\DS.ISO"; m.realpath = m.path; m.size = 5; m.mtime_ns = 1; m.verified = true;
    FileState s; s.exists = s.is_file = true; s.size = 5; s.mtime_ns = 1; s.realpath = "d:\\discs\\ds.iso";
    CHECK(delete_eligible(m, s, "C:\\Games\\DS", true).empty());
    CHECK(delete_eligible(m, s, "D:\\", true) == std::vector<std::string>{"inside_kit"});
    m.path = "E:\\"; CHECK(!delete_eligible(m, s, "C:\\Games\\DS", true).empty());
}

static void test_splitter() {
    li::LineSplitter sp;
    std::vector<std::string> got;
    auto cb = [&](const std::string& l) { got.push_back(l); };
    sp.feed("a\rb\r", 4, cb);
    sp.feed("\nc\n", 3, cb);
    sp.feed("d", 1, cb);
    sp.feed("e\r\nf", 4, cb);
    sp.finish(cb);
    CHECK((got == std::vector<std::string>{"a", "b", "c", "de", "f"}));
    // a UTF-8 character split across two reads comes out whole
    got.clear();
    li::LineSplitter u;
    const std::string s = "\xC3\xA4\xE6\x97\xA5\n";
    u.feed(s.data(), 2, cb);
    u.feed(s.data() + 2, s.size() - 2, cb);
    CHECK_EQ(got.size(), (size_t)1);
    CHECK_EQ(got[0], std::string("\xC3\xA4\xE6\x97\xA5"));
}

static void feed(li::Tracker& t, const char* line, double now) { t.feed(li::parse_line(line), now); }

static void test_bar_never_goes_back() {
    li::Tracker t;
    feed(t, "@@step lift start 0", 1);
    feed(t, "@@progress lift 80 recompiling", 2);
    const double p80 = t.percent();
    feed(t, "@@progress lift -1 merging", 3);   // "unknown" after a real percent of the same step
    CHECK(t.percent() >= p80);
    CHECK_EQ(t.pct(), 80);
    feed(t, "@@step lift done 5", 4);
    feed(t, "@@progress lift 10 late line", 5);   // a late line of a finished step changes nothing
    CHECK(t.percent() >= p80);
    CHECK_EQ(t.current(), std::string("lift"));
}

static void test_tracker() {
    li::Tracker t;
    int total = 0;
    for (const auto& s : li::steps()) total += s.weight;
    CHECK_EQ(total, 100);
    CHECK_EQ(li::step_label("lift"), std::string("Recompiling the game code, 5 of 8"));
    CHECK_EQ(li::step_label("nonsense"), std::string("nonsense"));
    feed(t, "@@step boot start 0", 0);
    CHECK(t.percent() == 0);
    CHECK(t.eta_seconds() < 0);
    feed(t, "@@step boot done 5", 5);
    CHECK(std::abs(t.percent() - 3) < 1e-9);
    feed(t, "@@step game start 0", 5);
    feed(t, "@@progress game 50 extracting", 20);
    CHECK(std::abs(t.percent() - (3 + 6)) < 1e-9);
    CHECK_EQ(t.text(), std::string("extracting"));
    // after a worked step the pace is known: 5 s for weight 3 -> 97 - 6 left (the remaining half of game)
    double eta = t.eta_seconds();
    CHECK(eta > 0);
    feed(t, "@@step game done 40", 45);
    feed(t, "@@step decrypt skip 0", 45);
    feed(t, "@@step toolkit skip 0", 45);
    CHECK(std::abs(t.percent() - (3 + 12 + 2 + 3)) < 1e-9);
    CHECK(t.is_finished("decrypt"));
    // a skipped step is not counted into the pace
    double e2 = t.eta_seconds();
    CHECK(e2 > 0);
    feed(t, "@@progress build 100 x", 99);  // not the current step but a valid one: shown, counted as its share
    CHECK(t.percent() > 20);
    feed(t, "@@progress unknownstep 50 x", 99);
    CHECK_EQ(t.current(), std::string("build"));
    feed(t, "@@need key give me the key", 100);
    CHECK_EQ(t.need(), std::string("key"));
    CHECK_EQ(t.need_text(), std::string("give me the key"));
    feed(t, "@@error build 1 it broke", 101);
    CHECK_EQ(t.error(), std::string("it broke"));
    CHECK_EQ(t.error_step(), std::string("build"));
    feed(t, "@@done installed ready", 102);
    CHECK_EQ(t.done(), std::string("installed"));
    // the run's own pace when no step has worked yet and it is 5 % through
    li::Tracker u;
    feed(u, "@@step boot start 0", 0);
    feed(u, "@@step boot skip 0", 0);
    feed(u, "@@step game start 0", 0);
    feed(u, "@@progress game 50 x", 60);
    double pace = u.eta_seconds();
    CHECK(pace > 0);
    CHECK(std::abs(pace - 60.0 * (100 - 9) / 9) < 1.0);
    // everything finished
    li::Tracker d;
    for (const auto& s : li::steps()) { feed(d, (std::string("@@step ") + s.name + " done 1").c_str(), 1); }
    CHECK(d.percent() == 100);
    CHECK(d.eta_seconds() == 0);
    CHECK_EQ(li::format_eta(-1), std::string(""));
    CHECK_EQ(li::format_eta(30), std::string("about a minute left"));
    CHECK_EQ(li::format_eta(600), std::string("about 10 minutes left"));
    CHECK_EQ(li::format_eta(4000), std::string("about 1 h 7 min left"));
}

static void test_state() {
    li::Flags f;
    CHECK(li::state_from(f) == li::State::Fresh);
    f.touched = true;
    CHECK(li::state_from(f) == li::State::Partial);
    f = li::Flags(); f.extracted = true;
    CHECK(li::state_from(f) == li::State::Partial);
    f.elf = f.toolkit = f.lifted = true;
    CHECK(li::state_from(f) == li::State::Partial);
    f.exe = true;
    CHECK(li::state_from(f) == li::State::Installed);
    f.elf = false;
    CHECK(li::state_from(f) == li::State::Partial);
    CHECK_EQ(std::string(li::state_name(li::State::Fresh)), std::string("fresh"));
}

static void test_validation() {
    using namespace li;
    CHECK_EQ(need_gb(false), 14);
    CHECK_EQ(need_gb(true), 6);
    CHECK_EQ(need_gb(false, true), 22);
    CHECK(enough_space(14ull << 30, false));
    CHECK(!enough_space((14ull << 30) - 1, false));
    CHECK(enough_space(6ull << 30, true));
    CHECK(classify_path("") == PathKind::Empty);
    CHECK(classify_path("C:\\Games") == PathKind::Local);
    CHECK(classify_path("d:/x") == PathKind::Local);
    CHECK(classify_path("\\\\srv\\share\\x") == PathKind::Unc);
    CHECK(classify_path("//srv/share") == PathKind::Unc);
    CHECK(classify_path("games\\x") == PathKind::Relative);
    CHECK_EQ(install_folder_problem("C:\\Games\\Demons Souls"), std::string(""));
    CHECK(!install_folder_problem("C:\\Games [x]").empty());
    CHECK(install_folder_problem("C:\\A&B").find("&") != std::string::npos);
    CHECK(install_folder_problem("C:\\[A]").find("[ ]") != std::string::npos);
    CHECK(!install_folder_problem("\\\\srv\\share").empty());
    CHECK(!install_folder_problem("").empty());
    CHECK(!install_folder_problem("rel\\path").empty());
}

static void test_validation2() {
    using namespace li;
    CHECK(long_path_warning(std::string(101, 'a')));
    CHECK(!long_path_warning(std::string(100, 'a')));
    CHECK(is_disc_key("0123456789abcdef0123456789ABCDEF"));
    CHECK(is_disc_key("01234567 89abcdef-0123456789ABCDEF\n"));
    CHECK(!is_disc_key("0123456789abcdef0123456789ABCDE"));
    CHECK(!is_disc_key("0123456789abcdef0123456789ABCDEFF"));
    CHECK(!is_disc_key(""));
    CHECK_EQ(normalize_disc_key("0123 4567 89ab cdef 0123 4567 89ab cdef"), std::string("0123456789ABCDEF0123456789ABCDEF"));
    CHECK_EQ(normalize_disc_key("nope"), std::string(""));
    CHECK(classify_source_file("D:\\x\\Demon.ISO") == SourceKind::Iso);
    CHECK(classify_source_file("redump.zip") == SourceKind::Zip);
    CHECK(classify_source_file("UP0700.PKG") == SourceKind::Pkg);
    CHECK(classify_source_file("notes.txt") == SourceKind::Unknown);
}

static void test_scrub() {
    using namespace li;
    std::string t = "C:\\Users\\Alice Smith\\Downloads\\x.iso failed\nopened /home/bob/game and C:\\USERS\\carol\\kit\nALICE logged in on DESKTOP-XY1";
    std::string s = scrub_report(t, {"alice", "carol"}, {"desktop-xy1"});
    CHECK(s.find("Alice") == std::string::npos);
    CHECK(s.find("bob") == std::string::npos);
    CHECK(s.find("carol") == std::string::npos);
    CHECK(s.find("DESKTOP-XY1") == std::string::npos);
    CHECK(s.find("C:\\Users\\<user>\\Downloads") != std::string::npos);
    CHECK(s.find("/home/<user>/game") != std::string::npos);
    CHECK(s.find("<pc>") != std::string::npos);
    CHECK_EQ(scrub_report("nothing here", {"x"}), std::string("nothing here"));   // a 1-letter name is not replaced everywhere
}

int main() {
    test_protocol_vectors();
    test_eligibility_vectors();
    test_windows_paths();
    test_splitter();
    test_tracker();
    test_bar_never_goes_back();
    test_state();
    test_validation();
    test_validation2();
    test_scrub();
    if (g_fail) { std::fprintf(stderr, "%d check(s) failed\n", g_fail); return 1; }
    std::puts("test_launcher_install: OK");
    return 0;
}
