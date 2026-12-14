// launcher_install.h -- the logic of the launcher's Install page that needs no Windows: the '@@' progress protocol of
// setup/steps.py, the install state (fresh / partial / installed), the weighted progress and ETA, input checks, the
// "may the disc image be offered for deletion" rules and the report scrubber. Plain C++17 on UTF-8 std::string, so it is
// compiled and tested on any machine (mac/tests/test_launcher_install.cpp); launcher.cpp does the Win32 around it.
//
// Mirrors, and must stay equal to:
//   setup/progress.py   parse() and weighted_percent()     (golden vectors: mac/tests/progress_vectors.txt)
//   setup/steps.py      STEPS weights, NEED_GB, path_problem(), install_state()
//   setup/disc_cleanup.py delete_eligible()                (golden vectors: mac/tests/eligibility_vectors.txt)
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace li {

// ---------------------------------------------------------------------------------------------------------------
// The '@@' line protocol
// ---------------------------------------------------------------------------------------------------------------
enum class Kind { Log, Progress, Step, Need, Error, Done };

struct Record {
    Kind kind = Kind::Log;
    std::string a, b, c;   // fields as in the golden vectors: progress step/pct/text, step name/state/secs, need what//text,
                           // error step/code/text, done state//text, log ///whole line
    bool operator==(const Record& o) const { return kind == o.kind && a == o.a && b == o.b && c == o.c; }
};

constexpr int NEED_EXIT = 10;   // exit code of steps.py after an @@need (progress.NEED_EXIT)

inline const char* kind_name(Kind k) {
    switch (k) {
        case Kind::Progress: return "progress";
        case Kind::Step: return "step";
        case Kind::Need: return "need";
        case Kind::Error: return "error";
        case Kind::Done: return "done";
        default: return "log";
    }
}

namespace detail {
inline bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r'; }
inline std::string rstrip(std::string s) { while (!s.empty() && is_space(s.back())) s.pop_back(); return s; }
inline std::string strip(std::string s) {
    s = rstrip(std::move(s));
    size_t i = 0;
    while (i < s.size() && is_space(s[i])) ++i;
    return s.substr(i);
}
// Python's str.split(None, n): up to n whitespace-separated words, the rest of the line (leading blanks removed) last.
inline std::vector<std::string> split_words(const std::string& s, int n) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size() && is_space(s[i])) ++i;
    while ((int)out.size() < n && i < s.size()) {
        size_t j = i;
        while (j < s.size() && !is_space(s[j])) ++j;
        out.push_back(s.substr(i, j - i));
        i = j;
        while (i < s.size() && is_space(s[i])) ++i;
    }
    if (i < s.size()) out.push_back(s.substr(i));
    return out;
}
// progress.py _int(): optional sign and digits, nothing else (no blanks), and in range for a record.
inline bool parse_int(const std::string& s, long long& v) {
    if (s.empty()) return false;
    size_t i = (s[0] == '-' || s[0] == '+') ? 1 : 0;
    if (i == s.size() || s.size() - i > 18) return false;
    for (size_t k = i; k < s.size(); ++k) if (!std::isdigit((unsigned char)s[k])) return false;
    v = std::stoll(s);
    return true;
}
}  // namespace detail

// One output line of steps.py -> a Record. Anything that is not a well-formed '@@' record is Kind::Log with the whole
// line in c (progress.parse).
inline Record parse_line(const std::string& line_in) {
    std::string raw = line_in;
    while (!raw.empty() && (raw.back() == '\n' || raw.back() == '\r')) raw.pop_back();
    Record log;
    log.c = raw;
    if (raw.compare(0, 2, "@@") != 0) return log;
    std::vector<std::string> head = detail::split_words(raw.substr(2), 1);
    if (head.empty()) return log;
    const std::string& kind = head[0];
    std::string rest = head.size() > 1 ? head[1] : "";
    auto take = [&](int n) {
        std::vector<std::string> f = detail::split_words(rest, n);
        while ((int)f.size() < n + 1) f.push_back("");
        return f;
    };
    Record r;
    long long v = 0;
    if (kind == "progress") {
        auto f = take(2);
        if (f[0].empty() || !detail::parse_int(f[1], v) || v < -1 || v > 100) return log;
        r.kind = Kind::Progress; r.a = f[0]; r.b = std::to_string(v); r.c = detail::strip(f[2]);
    } else if (kind == "step") {
        auto f = take(3);
        if (f[0].empty() || !(f[1] == "start" || f[1] == "done" || f[1] == "skip") || !detail::parse_int(f[2], v) || v < 0)
            return log;
        r.kind = Kind::Step; r.a = f[0]; r.b = f[1]; r.c = std::to_string(v);
    } else if (kind == "need") {
        auto f = take(1);
        if (f[0].empty()) return log;
        r.kind = Kind::Need; r.a = f[0]; r.c = detail::strip(f[1]);
    } else if (kind == "error") {
        auto f = take(2);
        if (f[0].empty() || !detail::parse_int(f[1], v)) return log;
        r.kind = Kind::Error; r.a = f[0]; r.b = std::to_string(v); r.c = detail::strip(f[2]);
    } else if (kind == "done") {
        auto f = take(1);
        if (f[0].empty()) return log;
        r.kind = Kind::Done; r.a = f[0]; r.c = detail::strip(f[1]);
    } else {
        return log;
    }
    return r;
}

// Bytes from the child's pipe -> lines, split on LF, CR and CRLF (ninja redraws its progress with a bare CR). Empty lines
// are dropped. Splitting bytes is safe for UTF-8: 0x0A and 0x0D never occur inside a multi-byte character.
class LineSplitter {
public:
    template <class F>
    void feed(const char* p, size_t n, F&& on_line) {
        for (size_t i = 0; i < n; ++i) {
            if (p[i] == '\n' || p[i] == '\r') {
                if (!buf_.empty()) { on_line(buf_); buf_.clear(); }
            } else {
                buf_.push_back(p[i]);
            }
        }
    }
    template <class F>
    void finish(F&& on_line) { if (!buf_.empty()) { on_line(buf_); buf_.clear(); } }
private:
    std::string buf_;
};

// ---------------------------------------------------------------------------------------------------------------
// Steps, weights, percent, ETA
// ---------------------------------------------------------------------------------------------------------------
struct StepInfo { const char* name; int weight; const char* label; };
// setup/steps.py STEPS. The weights are GUESSES until real installs have been timed.
inline const std::vector<StepInfo>& steps() {
    static const std::vector<StepInfo> s = {
        {"boot", 3, "Checking this PC"},
        {"game", 12, "Copying the game files from your disc image"},
        {"decrypt", 2, "Unlocking the game program"},
        {"toolkit", 3, "Getting the recompiler"},
        {"lift", 15, "Recompiling the game code"},
        {"sdk", 12, "Getting the compiler and the Windows SDK"},
        {"build", 52, "Building the game"},
        {"verify", 1, "Checking the install"},
    };
    return s;
}
inline int step_index(const std::string& name) {
    const auto& s = steps();
    for (size_t i = 0; i < s.size(); ++i) if (name == s[i].name) return (int)i;
    return -1;
}

// "Recompiling the game code, 5 of 8"
inline std::string step_label(const std::string& name) {
    int i = step_index(name);
    if (i < 0) return name;
    return std::string(steps()[(size_t)i].label) + ", " + std::to_string(i + 1) + " of " + std::to_string(steps().size());
}

class Tracker {
public:
    // Feeds one record; returns true when something shown changed.
    bool feed(const Record& r, double now_seconds) {
        if (t0_ < 0) t0_ = now_seconds;
        now_ = now_seconds;
        switch (r.kind) {
            case Kind::Progress: {
                if (step_index(r.a) < 0) return false;
                if (is_finished(r.a)) return false;   // a late line of a step that already ended (the verify re-runs them)
                int p = std::stoi(r.b);
                // the bar never goes backwards: "unknown" (-1) after a real percent of the same step keeps the percent
                if (p < 0 && cur_ == r.a && pct_ > 0) { text_ = r.c; return true; }
                cur_ = r.a; pct_ = p; text_ = r.c;
                return true;
            }
            case Kind::Step: {
                if (step_index(r.a) < 0) return false;
                if (r.b == "start") { cur_ = r.a; pct_ = -1; step_t0_ = now_seconds; }
                else {
                    finished_.push_back(r.a);
                    if (r.b == "done") { work_weight_ += weight(r.a); work_secs_ += std::stod(r.c); }
                    if (cur_ == r.a) { pct_ = -1; }
                }
                return true;
            }
            case Kind::Need: need_ = r.a; need_text_ = r.c; return true;
            case Kind::Error: error_ = r.c; error_step_ = r.a; return true;
            case Kind::Done: done_ = r.a; return true;
            default: return false;
        }
    }
    bool is_finished(const std::string& s) const { return std::find(finished_.begin(), finished_.end(), s) != finished_.end(); }
    // 0..100: the weights of the finished steps plus the running step's share (an unknown share counts as 0).
    double percent() const {
        int total = 0;
        double done = 0;
        for (const auto& s : steps()) {
            total += s.weight;
            if (is_finished(s.name)) done += s.weight;
            else if (cur_ == s.name && pct_ > 0) done += s.weight * std::min(100, pct_) / 100.0;
        }
        return total ? std::min(100.0, 100.0 * done / total) : 0;
    }
    // Seconds left, or -1 when there is nothing to base it on: the pace of the steps that really worked (skipped ones
    // took no time), else the whole run's pace once it is over 5 % through.
    double eta_seconds() const {
        double p = percent();
        if (p >= 100) return 0;
        double remaining = 0;
        for (const auto& s : steps()) {
            if (is_finished(s.name)) continue;
            double share = (cur_ == s.name && pct_ > 0) ? 1.0 - std::min(100, pct_) / 100.0 : 1.0;
            remaining += s.weight * share;
        }
        if (work_weight_ > 0 && work_secs_ > 0) return remaining * work_secs_ / work_weight_;
        if (p >= 5 && now_ > t0_) return (now_ - t0_) * (100.0 - p) / p;
        return -1;
    }
    const std::string& current() const { return cur_; }
    const std::string& text() const { return text_; }
    const std::string& need() const { return need_; }
    const std::string& need_text() const { return need_text_; }
    const std::string& error() const { return error_; }
    const std::string& error_step() const { return error_step_; }
    const std::string& done() const { return done_; }
    int pct() const { return pct_; }
private:
    static int weight(const std::string& s) { int i = step_index(s); return i < 0 ? 0 : steps()[(size_t)i].weight; }
    std::string cur_, text_, need_, need_text_, error_, error_step_, done_;
    std::vector<std::string> finished_;
    int pct_ = -1;
    double t0_ = -1, now_ = 0, step_t0_ = 0, work_weight_ = 0, work_secs_ = 0;
};

inline std::string format_eta(double secs) {
    if (secs < 0) return "";
    long s = (long)(secs + 0.5);
    char b[64];
    if (s < 90) std::snprintf(b, sizeof b, "about a minute left");
    else if (s < 3600) std::snprintf(b, sizeof b, "about %ld minutes left", (s + 30) / 60);
    else std::snprintf(b, sizeof b, "about %ld h %ld min left", s / 3600, (s % 3600 + 30) / 60);
    return b;
}

// ---------------------------------------------------------------------------------------------------------------
// The install state
// ---------------------------------------------------------------------------------------------------------------
enum class State { Fresh, Partial, Installed };
struct Flags { bool extracted = false, elf = false, toolkit = false, lifted = false, exe = false, touched = false; };

// steps.install_state(): installed when every step's output is there, fresh when nothing is, else partial.
inline State state_from(const Flags& f) {
    if (f.extracted && f.elf && f.toolkit && f.lifted && f.exe) return State::Installed;
    if (f.extracted || f.elf || f.toolkit || f.lifted || f.exe || f.touched) return State::Partial;
    return State::Fresh;
}
inline const char* state_name(State s) { return s == State::Installed ? "installed" : s == State::Partial ? "partial" : "fresh"; }

// ---------------------------------------------------------------------------------------------------------------
// Input checks
// ---------------------------------------------------------------------------------------------------------------
// One honest disk figure (setup/steps.py): a finished install is about 11 GB (game 8, recompiled code 0.5, a build 1-1.4,
// compiler 0.25, SDK 0.7, Python environment 0.2); the peak while the SDK downloads is higher.
constexpr int NEED_GB = 14;
constexpr int NEED_GB_CONTAINER = 8;   // a distrobox container (SteamOS) on top
constexpr int KNOWN_EXTRACTED_GB = 8;  // game/ is there already: the image's part is not needed

inline int need_gb(bool extracted, bool container = false) {
    int n = NEED_GB - (extracted ? KNOWN_EXTRACTED_GB : 0);
    return std::max(2, n) + (container ? NEED_GB_CONTAINER : 0);
}
inline bool enough_space(uint64_t free_bytes, bool extracted, bool container = false) {
    return free_bytes >= (uint64_t)need_gb(extracted, container) * (1ull << 30);
}

enum class PathKind { Empty, Local, Unc, Relative };
inline PathKind classify_path(const std::string& p) {
    if (p.empty()) return PathKind::Empty;
    if (p.compare(0, 2, "\\\\") == 0 || p.compare(0, 2, "//") == 0) return PathKind::Unc;
    bool drive = p.size() >= 3 && std::isalpha((unsigned char)p[0]) && p[1] == ':' && (p[2] == '\\' || p[2] == '/');
    if (drive || p[0] == '/') return PathKind::Local;
    return PathKind::Relative;
}
// steps.path_problem(path, windows=True): why the build cannot live in this folder; "" when it can.
inline std::string install_folder_problem(const std::string& p) {
    switch (classify_path(p)) {
        case PathKind::Empty: return "Choose a folder.";
        case PathKind::Unc: return "A network path (\\\\server\\share) cannot be used: the build tools need a local drive.";
        case PathKind::Relative: return "Choose a full folder path, starting with a drive letter.";
        default: break;
    }
    std::string bad;
    for (char c : std::string("[]&")) if (p.find(c) != std::string::npos) { if (!bad.empty()) bad += ' '; bad += c; }
    if (!bad.empty()) return "The build tools cannot handle " + bad + " in a path. Choose another folder.";
    return "";
}
inline bool long_path_warning(const std::string& p) { return p.size() > 100; }   // setup.long_path_warning(): over 100 characters

// A disc key: 32 hex digits, other characters ignored (iso_extract.parse_key).
inline bool is_disc_key(const std::string& text) {
    int n = 0;
    for (char c : text) if (std::isxdigit((unsigned char)c)) ++n;
    return n == 32;
}
inline std::string normalize_disc_key(const std::string& text) {
    std::string h;
    for (char c : text) if (std::isxdigit((unsigned char)c)) h.push_back((char)std::toupper((unsigned char)c));
    return h.size() == 32 ? h : "";
}

enum class SourceKind { Unknown, Iso, Zip, Pkg, Folder };
inline std::string lower(std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; }
inline bool ends_with(const std::string& s, const std::string& suf) {
    return s.size() >= suf.size() && lower(s).compare(s.size() - suf.size(), suf.size(), suf) == 0;
}
// By the file name (a folder is told by the file system, launcher.cpp).
inline SourceKind classify_source_file(const std::string& p) {
    if (ends_with(p, ".iso")) return SourceKind::Iso;
    if (ends_with(p, ".zip")) return SourceKind::Zip;
    if (ends_with(p, ".pkg")) return SourceKind::Pkg;
    return SourceKind::Unknown;
}

// ---------------------------------------------------------------------------------------------------------------
// May the disc image be offered for deletion?  (disc_cleanup.delete_eligible)
// ---------------------------------------------------------------------------------------------------------------
struct RecordedSource {
    std::string kind, path, realpath;   // kind: iso | zip | folder | ...
    int64_t size = -1, mtime_ns = -1;
    uint64_t dev = 0, ino = 0;
    bool deleted = false, verified = false;
};
struct FileState {
    bool exists = false, is_file = false, is_symlink = false, is_reparse = false;
    int64_t size = -1, mtime_ns = -1;
    uint64_t dev = 0, ino = 0;
    std::string realpath;
    bool locked = false, mounted = false, network = false, readonly = false;
};

// A path as comparable components: separators unified, trailing ones dropped, case folded when the file system does.
inline std::string norm_path(std::string p, bool fold_case) {
    for (auto& c : p) if (c == '\\') c = '/';
    std::string out;
    for (char c : p) { if (c == '/' && !out.empty() && out.back() == '/') continue; out.push_back(c); }
    while (out.size() > 1 && out.back() == '/' && !(out.size() == 3 && out[1] == ':')) out.pop_back();
    return fold_case ? lower(out) : out;
}
inline bool is_inside(const std::string& path, const std::string& parent, bool fold_case) {
    std::string a = norm_path(path, fold_case), b = norm_path(parent, fold_case);
    if (a == b) return true;
    if (b.empty()) return false;
    if (b.back() != '/') b.push_back('/');
    return a.compare(0, b.size(), b) == 0;
}
inline bool is_drive_root(const std::string& path) {
    std::string p = norm_path(path, false);
    return p == "/" || (p.size() == 3 && p[1] == ':' && p[2] == '/') || (p.size() == 2 && p[1] == ':');
}

// Reasons, in the order of disc_cleanup.delete_eligible; an empty result means: it may be offered.
inline std::vector<std::string> delete_eligible(const RecordedSource& m, const FileState& st, const std::string& kit_root,
                                                bool fold_case) {
    std::vector<std::string> r;
    if (m.deleted) return {"already_deleted"};
    if (m.kind == "folder") return {"kind_folder"};
    if (m.kind != "iso" && m.kind != "zip") return {"kind_unsupported"};
    if (!m.verified) r.push_back("not_verified");
    if (!ends_with(m.path, m.kind == "iso" ? ".iso" : ".zip")) r.push_back("ext");
    if (!st.exists) {
        r.push_back("gone");
    } else {
        if (st.is_symlink) r.push_back("symlink");
        if (st.is_reparse) r.push_back("reparse");
        if (!st.is_file && !st.is_symlink && !st.is_reparse) r.push_back("not_file");
        if (st.size != m.size) r.push_back("size_changed");
        if (st.mtime_ns != m.mtime_ns) r.push_back("mtime_changed");
        bool ident = m.dev && m.ino && st.dev && st.ino && (m.dev != st.dev || m.ino != st.ino);
        if (ident || (!m.realpath.empty() && !st.realpath.empty() &&
                      norm_path(m.realpath, fold_case) != norm_path(st.realpath, fold_case)))
            r.push_back("identity_changed");
        if (st.locked) r.push_back("locked");
        if (st.mounted) r.push_back("mounted");
        if (st.network) r.push_back("network");
        if (st.readonly) r.push_back("readonly");
    }
    if (is_drive_root(m.path)) r.push_back("drive_root");
    if (!kit_root.empty() && is_inside(m.path, kit_root, fold_case)) r.push_back("inside_kit");
    return r;
}

// ---------------------------------------------------------------------------------------------------------------
// The report (Copy report): no user name in it
// ---------------------------------------------------------------------------------------------------------------
inline std::string replace_all_ci(std::string s, const std::string& what, const std::string& with) {
    if (what.size() < 2) return s;
    std::string ls = lower(s), lw = lower(what);
    std::string out;
    size_t i = 0;
    for (;;) {
        size_t j = ls.find(lw, i);
        if (j == std::string::npos) { out += s.substr(i); break; }
        out += s.substr(i, j - i) + with;
        i = j + what.size();
    }
    return out;
}
// Replaces the C:\Users\<name>, /home/<name> and /Users/<name> folder name (up to the next separator or quote: a user
// name may contain spaces) and every occurrence of the given names (the Windows
// user name, the computer name) with <user> / <pc>.
inline std::string scrub_report(std::string text, const std::vector<std::string>& user_names,
                                const std::vector<std::string>& pc_names = {}) {
    for (const char* root : {"\\Users\\", "/Users/", "/home/"}) {
        std::string lt = lower(text), lr = lower(root), out;
        size_t i = 0;
        for (;;) {
            size_t j = lt.find(lr, i);
            if (j == std::string::npos) { out += text.substr(i); break; }
            size_t k = j + lr.size(), e = k;
            while (e < text.size() && text[e] != '\\' && text[e] != '/' && text[e] != '"' && text[e] != '\'' && text[e] != '\r' &&
                   text[e] != '\n' && text[e] != '\t')
                ++e;
            out += text.substr(i, k - i) + (e > k ? "<user>" : "");
            i = e;
        }
        text = out;
    }
    for (const auto& n : user_names) text = replace_all_ci(text, n, "<user>");
    for (const auto& n : pc_names) text = replace_all_ci(text, n, "<pc>");
    return text;
}

}  // namespace li
