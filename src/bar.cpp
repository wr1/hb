#include "bar.hpp"
#include "git.hpp"
#include "state.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>

namespace brn {
namespace fs = std::filesystem;

namespace {

// Tokyo-night-ish palette shared with the mockup.
constexpr const char* SGR_FG = "38;2;200;211;245";
constexpr const char* SGR_BOLD_FG = "1;38;2;200;211;245";
constexpr const char* SGR_MUTED = "38;2;111;128;166";
constexpr const char* SGR_SEP = "38;2;51;66;95";
constexpr const char* SGR_STAR = "38;2;224;175;104";
constexpr const char* SGR_SKY = "38;2;122;162;247";
constexpr const char* SGR_AHEAD = "38;2;125;207;255";
constexpr const char* SGR_RED = "38;2;247;118;142";
constexpr const char* SGR_GREEN = "38;2;158;206;106";

struct Painter {
    bool on = false;
    std::string wrap(std::string_view text, std::string_view sgr) const {
        if (!on || sgr.empty()) return std::string(text);
        std::string out;
        out.reserve(text.size() + sgr.size() + 8);
        out += "\x1b[";
        out += sgr;
        out += 'm';
        out += text;
        out += "\x1b[0m";
        return out;
    }
};

struct HarnessGroup {
    std::string harness;
    std::vector<Session> sessions;
};

struct BarData {
    PathDisplay path;
    GitInfo git;
    std::vector<HarnessGroup> groups;
};

struct RenderOpts {
    bool show_roles = true;
    bool show_dirty = true;
    bool abbr_names = false;
    bool show_hops = true;
    size_t branch_max = 0;  // 0 = unlimited
    size_t max_harnesses = std::numeric_limits<size_t>::max();
};

struct Colors {
    std::string fg = SGR_FG;
    std::string bold_fg = SGR_BOLD_FG;
    std::string muted = SGR_MUTED;
    std::string sep = SGR_SEP;
    std::string star = SGR_STAR;
    std::string sky = SGR_SKY;
    std::string ahead = SGR_AHEAD;
    std::string red = SGR_RED;
    std::string green = SGR_GREEN;
};

std::string truncate_text(const std::string& text, size_t max_chars) {
    if (max_chars == 0 || text.size() <= max_chars) return text;
    if (max_chars <= 1) return "\xe2\x80\xa6";
    return text.substr(0, max_chars - 1) + "\xe2\x80\xa6";
}

size_t visible_width(std::string_view line) {
    size_t width = 0;
    for (size_t i = 0; i < line.size();) {
        unsigned char c = static_cast<unsigned char>(line[i]);
        if (c == 0x1b && i + 1 < line.size() && line[i + 1] == '[') {
            i += 2;
            while (i < line.size()) {
                unsigned char ch = static_cast<unsigned char>(line[i++]);
                if (ch >= 0x40 && ch <= 0x7e) break;
            }
            continue;
        }
        if ((c & 0xc0) != 0x80) ++width;
        ++i;
    }
    return width;
}

BarData gather_bar_data(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        throw std::invalid_argument("not a directory: " + dir.string());
    }
    BarData data;
    data.path = display_path(dir);
    data.git = read_git(dir);
    for (const auto& s : load_sessions(state_paths(), dir)) {
        if (data.groups.empty() || data.groups.back().harness != s.harness) {
            data.groups.push_back(HarnessGroup{s.harness, {}});
        }
        data.groups.back().sessions.push_back(s);
    }
    return data;
}

std::string render_session(const Painter& p, const Colors& c, const Session& s, const RenderOpts& opts) {
    bool active = s.status != "done";
    std::string out;
    if (active) {
        out += p.wrap("\xe2\x97\x8f", c.star);  // ●
        out += ' ';
        out += p.wrap(s.id, c.fg);
        if (opts.show_roles && !s.role.empty()) {
            out += p.wrap("." + s.role, c.muted);
        }
    } else {
        out += p.wrap("\xe2\x9c\x93", c.green);  // ✓
        out += ' ';
        out += p.wrap(s.id, c.muted);
    }
    return out;
}

std::string render_bar_full(const BarData& data, const Painter& p, const Colors& c, const RenderOpts& opts) {
    std::string out;
    const std::string sep = p.wrap(" | ", c.sep);

    // 1. <onechar>/<onechar>/dirname
    if (opts.show_hops) {
        out += p.wrap(data.path.hop1, c.star);
        out += p.wrap("/", c.sep);
        out += p.wrap(data.path.hop2, c.muted);
        out += p.wrap("/", c.sep);
    }
    out += p.wrap(data.path.dirname, c.bold_fg);

    // 2. branch + 3. status (n ahead / behind)
    out += sep;
    if (data.git.repo) {
        out += p.wrap(truncate_text(data.git.branch, opts.branch_max), c.sky);
        out += sep;
        if (data.git.dirty == 0 && data.git.ahead == 0 && data.git.behind == 0) {
            out += p.wrap("\xe2\x9c\x93", c.green);
            out += ' ';
            out += p.wrap("clean", c.green);
        } else {
            bool need_space = false;
            if (data.git.dirty > 0) {
                out += p.wrap("\xe2\x97\x8f", c.star);
                if (opts.show_dirty) {
                    out += ' ';
                    out += p.wrap(std::to_string(data.git.dirty), c.star);
                }
                need_space = true;
            }
            if (data.git.ahead > 0) {
                if (need_space) out += ' ';
                out += p.wrap("\xe2\x86\x91" + std::to_string(data.git.ahead), c.ahead);  // ↑
                need_space = true;
            }
            if (data.git.behind > 0) {
                if (need_space) out += ' ';
                out += p.wrap("\xe2\x86\x93" + std::to_string(data.git.behind), c.red);  // ↓
            }
        }
    } else {
        out += p.wrap("no git", c.muted);
    }

    // 4. harness / session / session | harness / session ...
    out += sep;
    if (data.groups.empty()) {
        out += p.wrap("no sessions", c.muted);
        return out;
    }

    size_t limit = std::min(opts.max_harnesses, data.groups.size());
    for (size_t i = 0; i < limit; ++i) {
        if (i > 0) out += sep;
        const auto& group = data.groups[i];
        std::string hsgr = harness_sgr(group.harness);
        std::string name = opts.abbr_names ? harness_abbr(group.harness) : group.harness;
        out += p.wrap(name, "1;" + hsgr);
        for (const auto& session : group.sessions) {
            out += p.wrap(" / ", c.sep);
            out += render_session(p, c, session, opts);
        }
    }
    if (limit < data.groups.size()) {
        out += sep;
        out += p.wrap("+" + std::to_string(data.groups.size() - limit), c.muted);
    }
    return out;
}

std::string render_with_compression(const BarData& data, bool color, int max_width) {
    Painter p{color};
    Colors c;
    RenderOpts opts;
    auto fits = [&](const std::string& line) {
        return max_width <= 0 || visible_width(line) <= static_cast<size_t>(max_width);
    };

    std::string line = render_bar_full(data, p, c, opts);
    if (fits(line)) return line;

    opts.show_roles = false;
    line = render_bar_full(data, p, c, opts);
    if (fits(line)) return line;

    opts.show_dirty = false;
    line = render_bar_full(data, p, c, opts);
    if (fits(line)) return line;

    opts.abbr_names = true;
    line = render_bar_full(data, p, c, opts);
    if (fits(line)) return line;

    opts.show_hops = false;
    line = render_bar_full(data, p, c, opts);
    if (fits(line)) return line;

    if (data.groups.size() > 1) {
        for (size_t limit = data.groups.size() - 1; limit >= 1; --limit) {
            opts.max_harnesses = limit;
            line = render_bar_full(data, p, c, opts);
            if (fits(line)) return line;
        }
        opts.max_harnesses = 1;
    }

    for (size_t max_branch : {size_t{10}, size_t{6}, size_t{3}}) {
        opts.branch_max = max_branch;
        line = render_bar_full(data, p, c, opts);
        if (fits(line)) return line;
    }
    return line;
}

bool color_enabled(bool no_color) {
    if (no_color) return false;
    if (const char* force = std::getenv("FORCE_COLOR"); force && *force && std::string_view(force) != "0") return true;
    if (const char* no = std::getenv("NO_COLOR"); no && *no) return false;
    return ::isatty(STDOUT_FILENO) != 0;
}

int terminal_width() {
    struct winsize ws {};
    if (::ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) return ws.ws_col;
    if (const char* cols = std::getenv("COLUMNS"); cols && *cols) {
        try {
            int parsed = std::stoi(cols);
            if (parsed > 0) return parsed;
        } catch (const std::exception&) {
        }
    }
    return 0;
}

std::string render_right_help(const Painter& p, const Colors& c, int total_width, const std::string& left) {
    const std::string plain_help = "brn -h";
    const std::string styled_help = p.wrap(plain_help, c.muted);
    constexpr size_t gap = 2;
    if (total_width <= 0) return left + std::string(gap, ' ') + styled_help;
    size_t total = static_cast<size_t>(total_width);
    size_t help_width = visible_width(plain_help);
    size_t left_width = visible_width(left);
    if (left_width + gap + help_width > total) return left + std::string(gap, ' ') + styled_help;
    return left + std::string(total - left_width - help_width, ' ') + styled_help;
}

}  // namespace

int run_bar(const BarRequest& req) {
    fs::path dir = req.dir.empty() ? fs::path(".") : fs::path(req.dir);
    BarData data = gather_bar_data(dir);
    bool color = color_enabled(req.no_color);
    int width = req.width ? *req.width : terminal_width();

    constexpr size_t kHelpWidth = 6;  // "brn -h"
    constexpr size_t kHelpGap = 2;
    int left_width = width;
    bool show_help = true;
    if (width > 0) {
        if (static_cast<size_t>(width) >= kHelpWidth + kHelpGap + 4) {
            left_width = width - static_cast<int>(kHelpWidth + kHelpGap);
        } else {
            show_help = false;
            left_width = width;
        }
    }
    Painter painter{color};
    Colors colors;
    std::string line = render_with_compression(data, color, left_width);
    if (show_help) line = render_right_help(painter, colors, width, line);
    std::cout << line << '\n';
    return 0;
}

}  // namespace brn
