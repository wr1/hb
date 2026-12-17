#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace brn {

struct GitInfo {
    bool repo = false;
    std::string branch;
    bool detached = false;
    int dirty = 0;
    int ahead = 0;
    int behind = 0;
};

struct PathDisplay {
    std::string hop1;
    std::string hop2;
    std::string dirname;
};

GitInfo read_git(const std::filesystem::path& dir);
PathDisplay display_path(const std::filesystem::path& dir);

}  // namespace brn
