#pragma once

#include <string>

namespace brn {

struct StartRequest {
    std::string harness;        // opencode, pi, grok, claude, codex
    std::string planner_model;  // p=... / --planner
    std::string builder_model;  // b=... / --builder
    std::string name;           // optional session label
    bool dry_run = false;       // print the launch plan and exit
    bool foreground = false;    // skip herdr and run in the current terminal
};

int start_session(const StartRequest& req);
void finish_started_session(const std::string& harness, const std::string& id);

}  // namespace brn
