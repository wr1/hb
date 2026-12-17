#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace brn {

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

/// Config path: $BRN_CONFIG, else $XDG_CONFIG_HOME/brn/config.toml, else ~/.config/brn/config.toml.
std::optional<std::filesystem::path> config_path(bool& explicit_path);

/// Load setups from config. Returns empty config when the default file is absent.
/// Throws std::invalid_argument on a missing explicit $BRN_CONFIG or parse errors.
Config load_config();

const Setup* find_setup(const Config& config, const std::string& name);

}  // namespace brn
