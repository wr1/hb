#pragma once

#include <optional>
#include <string>

namespace brn {

struct BarRequest {
    std::string dir{"."};
    std::optional<int> width;
    bool no_color = false;
};

/// Print the status bar for `req.dir` to stdout. Throws std::invalid_argument on bad input.
int run_bar(const BarRequest& req);

}  // namespace brn
