#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace hb {

struct Setup {
    std::string name;
    std::string harness;
    std::string planner_model;
    std::string builder_model;
    std::string label;
    std::string description;
};

struct Config {
    std::filesystem::path path;
    bool explicit_path = false;
    std::vector<Setup> setups;
};

/// Config path: $HB_CONFIG, else $XDG_CONFIG_HOME/harnessbar/config.toml, else ~/.config/harnessbar/config.toml.
std::optional<std::filesystem::path> config_path(bool& explicit_path);

/// Load setups from config. Returns empty config when the default file is absent.
/// Throws std::invalid_argument on a missing explicit $HB_CONFIG or parse errors.
Config load_config();

const Setup* find_setup(const Config& config, const std::string& name);

}  // namespace hb
