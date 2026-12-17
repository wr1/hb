#pragma once

#include <string>
#include <vector>

namespace hb {

struct ProcessResult {
    bool ok = false;
    int exit_code = -1;
    std::string out;
};

/// Run argv non-interactively, capture stdout (stderr goes to /dev/null), wait for exit.
/// `unset_env` names are removed from the child's environment before exec.
ProcessResult capture_process(const std::vector<std::string>& argv,
                              const std::vector<std::string>& unset_env = {});

/// Resolve a command name on PATH, or return the name unchanged if not found.
std::string resolve_executable(const std::string& name);

/// Absolute path of the running executable.
std::string self_executable();

}  // namespace hb
