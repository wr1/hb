#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace hb {

struct Session {
    std::string harness;
    std::string id;
    std::string role{"p"};
    std::string status{"active"};  // "active" or "done"
    std::string label;
    std::string external_id;  // native id in the harness, e.g. opencode's ses_...
    std::string planner_model;  // model shorthand used for the planner role
    std::string builder_model;  // model shorthand used for the builder role
    std::string terminal;       // herdr terminal address for sessions started by hb
};

struct StatePaths {
    std::filesystem::path root;
    std::filesystem::path sessions;
    std::filesystem::path inbox;
};

StatePaths state_paths();

/// Load registered `*.session` files plus auto-discovered opencode sessions for `dir`.
std::vector<Session> load_sessions(const StatePaths& paths, const std::filesystem::path& dir = ".");
std::optional<Session> find_session_by_id(const std::vector<Session>& sessions, const std::string& id);

/// Parse "<session>.<role>" (for example "o1.p") into its parts.
std::pair<std::string, std::string> parse_target(const std::string& target);

/// Persist a registry session file for sessions started by hb.
void save_session(const StatePaths& paths, const Session& session);
/// Mark a registered session done (used by the launcher wrapper on exit).
void finish_session(const StatePaths& paths, const std::string& harness, const std::string& id);

/// Quit a running session through its herdr terminal and mark it done.
/// Returns false and fills `error` when the session has no managed terminal or the kill fails.
bool quit_session(const StatePaths& paths, const Session& session, std::string& error);

/// Minimal opencode HTTP API helpers (backed by the running opencode service).
bool opencode_create_session(const std::string& title, const std::filesystem::path& dir,
                             std::string& id_out, std::string& error);
bool opencode_switch_role(const Session& session, const std::string& role, std::string& error);

/// Metadata for a known harness: session-id prefix, bar abbreviation, display
/// order, color, canonical CLI/config alias, and whether the harness CLI can
/// resume a session by its native id.
struct HarnessInfo {
    const char* name;
    const char* alias;  // short CLI/config token ("" when there is none)
    const char* prefix; // session-id prefix, e.g. "o" for opencode
    const char* abbr;   // bar abbreviation when compressed, e.g. "oc"
    int rank;           // bar display order
    const char* sgr;    // 256/truecolor SGR fragment
    bool resumable;     // harness CLI can resume a session by native id
};

/// Registry lookup for a harness; nullptr for unknown names.
const HarnessInfo* harness_info(const std::string& name);

/// Canonical harness name for a CLI/config token (full name or alias);
/// nullopt when the token is not a known harness.
std::optional<std::string> canonical_harness_token(const std::string& token);

/// Extract the first string value of `"key"` from a JSON fragment.
std::optional<std::string> json_string_field(const std::string& json, const std::string& key);

int harness_rank(const std::string& name);
std::string harness_abbr(const std::string& name);
/// 256/truecolor SGR fragment, e.g. "38;2;122;162;247".
std::string harness_sgr(const std::string& name);

/// Append a delivery record to the session's inbox and print nothing.
/// Returns the transport that carried the message: "opencode-api",
/// "herdr-send", or "herdr-put" when a live transport existed, "inbox" when
/// the message was only queued locally.
std::string deliver(const StatePaths& paths, const Session& session, const std::string& target,
                    const std::string& kind, const std::string& value);

std::string trim(std::string value);
std::string json_escape(const std::string& value);

}  // namespace hb
