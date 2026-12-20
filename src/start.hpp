#pragma once

#include "state.hpp"

#include <string>

namespace hb {

struct StartRequest {
    std::string harness;        // opencode, pi, grok, claude, codex, goose
    std::string planner_model;  // p=... / --planner
    std::string builder_model;  // b=... / --builder
    std::string name;           // optional session label
    bool dry_run = false;       // print the launch plan and exit
    bool foreground = false;    // skip herdr and run in the current terminal
};

int start_session(const StartRequest& req);
void finish_started_session(const std::string& harness, const std::string& id);

/// Open an existing session in its CLI. Opencode and pi use `--session`, claude
/// and grok use `--resume`, codex uses `resume`, goose uses
/// `session --resume --session-id` (or `--resume --name` when only a label is
/// known). A session with only a herdr terminal is opened via `herdr-core
/// attach`. `dry_run` prints the command and does not launch it.
int open_session(const Session& session, bool dry_run);

}  // namespace hb
