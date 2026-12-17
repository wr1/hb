#include "config.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>

namespace hb {
namespace fs = std::filesystem;

namespace {

std::string trim_copy(std::string value) {
    auto not_space = [](unsigned char c) { return !std::isspace(c); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    return value;
}

std::string strip_comment(const std::string& line) {
    bool in_single = false, in_double = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (c == '\'' && !in_double) in_single = !in_single;
        else if (c == '"' && !in_single) in_double = !in_double;
        else if (c == '#' && !in_single && !in_double) return line.substr(0, i);
    }
    return line;
}

std::string unquote(std::string value) {
    value = trim_copy(std::move(value));
    if (value.size() >= 2 &&
        ((value.front() == '"' && value.back() == '"') || (value.front() == '\'' && value.back() == '\''))) {
        char quote = value.front();
        std::string inner = value.substr(1, value.size() - 2);
        if (quote == '"') {
            std::string out;
            for (size_t i = 0; i < inner.size(); ++i) {
                if (inner[i] == '\\' && i + 1 < inner.size()) {
                    char next = inner[++i];
                    switch (next) {
                        case 'n': out += '\n'; break;
                        case 't': out += '\t'; break;
                        case '"': out += '"'; break;
                        case '\\': out += '\\'; break;
                        default: out += next; break;
                    }
                } else {
                    out += inner[i];
                }
            }
            return out;
        }
        return inner;
    }
    return value;
}

std::string canonical_harness_name(const std::string& name) {
    if (name == "oc") return "opencode";
    if (name == "gk") return "grok";
    if (name == "cl") return "claude";
    if (name == "cx") return "codex";
    return name;
}

bool valid_harness(const std::string& name) {
    return name == "opencode" || name == "pi" || name == "grok" || name == "claude" || name == "codex";
}

}  // namespace

std::optional<fs::path> config_path(bool& explicit_path) {
    explicit_path = false;
    if (const char* env = std::getenv("HB_CONFIG"); env) {
        std::string value = trim_copy(env);
        if (!value.empty()) {
            explicit_path = true;
            return fs::path(value);
        }
    }
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        return fs::path(xdg) / "harnessbar" / "config.toml";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return fs::path(home) / ".config" / "harnessbar" / "config.toml";
    }
    return std::nullopt;
}

Config load_config() {
    Config config;
    bool explicit_path = false;
    auto path = config_path(explicit_path);
    config.explicit_path = explicit_path;
    if (!path) return config;
    config.path = *path;
    std::error_code ec;
    if (!fs::is_regular_file(*path, ec)) {
        if (explicit_path) throw std::invalid_argument("config file not found: " + path->string());
        return config;
    }
    std::ifstream in(*path);
    if (!in) throw std::invalid_argument("cannot read config file: " + path->string());

    struct Builder {
        Setup setup;
        bool active = false;
        int line = 0;
    };
    std::vector<Builder> builders;
    std::set<std::string> names;

    std::string line;
    int line_no = 0;
    while (std::getline(in, line)) {
        ++line_no;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line_no == 1 && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xef &&
            static_cast<unsigned char>(line[1]) == 0xbb && static_cast<unsigned char>(line[2]) == 0xbf) {
            line.erase(0, 3);
        }
        std::string text = trim_copy(strip_comment(line));
        if (text.empty()) continue;

        if (text.front() == '[') {
            if (text.back() != ']')
                throw std::invalid_argument(path->string() + ":" + std::to_string(line_no) +
                                            ": malformed section header");
            std::string section = trim_copy(text.substr(1, text.size() - 2));
            section = unquote(section);
            for (const char* prefix : {"setups.", "setup."}) {
                if (section.rfind(prefix, 0) == 0) {
                    section = section.substr(std::char_traits<char>::length(prefix));
                    break;
                }
            }
            if (section.empty())
                throw std::invalid_argument(path->string() + ":" + std::to_string(line_no) +
                                            ": setup name is empty");
            if (!names.insert(section).second)
                throw std::invalid_argument(path->string() + ":" + std::to_string(line_no) + ": duplicate setup '" +
                                            section + "'");
            builders.push_back(Builder{});
            builders.back().active = true;
            builders.back().setup.name = section;
            builders.back().line = line_no;
            continue;
        }

        if (builders.empty() || !builders.back().active) {
            throw std::invalid_argument(path->string() + ":" + std::to_string(line_no) +
                                        ": key outside of a [setups.<name>] section");
        }
        auto eq = text.find('=');
        if (eq == std::string::npos)
            throw std::invalid_argument(path->string() + ":" + std::to_string(line_no) +
                                        ": expected key = value");
        std::string key = trim_copy(text.substr(0, eq));
        std::string value = unquote(text.substr(eq + 1));
        std::string lower_key;
        for (char c : key) lower_key += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        Setup& setup = builders.back().setup;
        if (lower_key == "harness") {
            setup.harness = canonical_harness_name(trim_copy(value));
        } else if (lower_key == "planner" || lower_key == "plan" || lower_key == "p") {
            setup.planner_model = trim_copy(value);
        } else if (lower_key == "builder" || lower_key == "build" || lower_key == "b") {
            setup.builder_model = trim_copy(value);
        } else if (lower_key == "label" || lower_key == "name") {
            setup.label = value;
        } else if (lower_key == "description") {
            setup.description = value;
        } else {
            throw std::invalid_argument(path->string() + ":" + std::to_string(line_no) + ": unknown key '" + key +
                                        "' (expected harness, planner, builder, label, description)");
        }
    }

    for (auto& builder : builders) {
        Setup& setup = builder.setup;
        if (setup.harness.empty())
            throw std::invalid_argument(path->string() + ":" + std::to_string(builder.line) + ": setup '" +
                                        setup.name + "' is missing harness");
        if (!valid_harness(setup.harness))
            throw std::invalid_argument(path->string() + ":" + std::to_string(builder.line) + ": setup '" +
                                        setup.name + "' has unknown harness '" + setup.harness +
                                        "' (expected opencode, pi, grok, claude, or codex)");
        config.setups.push_back(std::move(setup));
    }
    return config;
}

const Setup* find_setup(const Config& config, const std::string& name) {
    for (const auto& setup : config.setups) {
        if (setup.name == name) return &setup;
    }
    return nullptr;
}

}  // namespace hb
