#include "git.hpp"
#include "process.hpp"
#include "state.hpp"

#include <cstdlib>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace brn {
namespace fs = std::filesystem;

namespace {

ProcessResult run_git(const fs::path& dir, const std::vector<std::string>& args) {
    std::vector<std::string> full{"git", "-C", dir.string()};
    full.insert(full.end(), args.begin(), args.end());
    const auto r = capture_process(full);
    return ProcessResult{r.ok, r.exit_code, r.out};
}

bool is_within(const fs::path& child, const fs::path& parent) {
    auto c = child.begin(), p = parent.begin();
    for (; p != parent.end(); ++p, ++c) {
        if (p->empty()) continue;  // trailing separator
        if (c == child.end() || *c != *p) return false;
    }
    return true;
}

}  // namespace

GitInfo read_git(const fs::path& dir) {
    GitInfo info;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return info;

    auto branch = run_git(dir, {"rev-parse", "--abbrev-ref", "HEAD"});
    if (!branch.ok || branch.out.empty()) {
        // Unborn branch (fresh repo with no commits yet): resolve the symbolic HEAD.
        auto sym = run_git(dir, {"symbolic-ref", "--short", "HEAD"});
        if (!sym.ok || sym.out.empty()) return info;
        info.repo = true;
        info.branch = sym.out;
    } else {
        info.repo = true;
        info.branch = branch.out;
        if (info.branch == "HEAD") {
            info.detached = true;
            auto short_hash = run_git(dir, {"rev-parse", "--short", "HEAD"});
            info.branch = short_hash.ok && !short_hash.out.empty() ? "@" + short_hash.out : "@detached";
        }
    }

    auto status = run_git(dir, {"status", "--porcelain"});
    if (status.ok) {
        std::istringstream lines(status.out);
        std::string line;
        while (std::getline(lines, line)) {
            if (!line.empty()) ++info.dirty;
        }
    }

    auto counts = run_git(dir, {"rev-list", "--left-right", "--count", "HEAD...@{upstream}"});
    if (counts.ok) {
        std::istringstream in(counts.out);
        int ahead = 0, behind = 0;
        if (in >> ahead >> behind) {
            info.ahead = ahead;
            info.behind = behind;
        }
    }
    return info;
}

PathDisplay display_path(const fs::path& dir) {
    std::error_code ec;
    fs::path abs = fs::weakly_canonical(fs::absolute(dir, ec), ec);
    if (ec || abs.empty()) abs = fs::absolute(dir).lexically_normal();
    fs::path home;
    if (const char* env = std::getenv("HOME"); env && *env) {
        home = fs::weakly_canonical(fs::path(env), ec);
        if (ec) home = fs::path(env).lexically_normal();
    }

    PathDisplay out;
    out.dirname = abs.filename().empty() ? abs.root_path().string() : abs.filename().string();
    if (out.dirname.empty()) out.dirname = "/";

    if (!home.empty() && is_within(abs, home)) {
        out.hop1 = "~";
        fs::path rel = fs::relative(abs, home, ec);
        fs::path parent = rel.parent_path();
        if (!ec && !parent.empty() && parent != ".") {
            auto first = *parent.begin();
            std::string name = first.string();
            out.hop2 = name.empty() ? "~" : name.substr(0, 1);
        } else {
            std::string hname = home.filename().string();
            out.hop2 = hname.empty() ? "~" : hname.substr(0, 1);
        }
        return out;
    }

    std::vector<std::string> parts;
    for (const auto& part : abs) {
        std::string s = part.string();
        if (s.empty() || s == "/") continue;
        parts.push_back(s);
    }
    if (parts.empty()) {
        out.hop1 = "/";
        out.hop2 = "/";
        out.dirname = "/";
    } else if (parts.size() == 1) {
        out.dirname = parts[0];
        out.hop1 = parts[0].substr(0, 1);
        out.hop2 = parts[0].substr(0, 1);
    } else {
        out.hop1 = parts[0].substr(0, 1);
        out.hop2 = parts[parts.size() - 2].substr(0, 1);
        out.dirname = parts.back();
    }
    return out;
}

}  // namespace brn
