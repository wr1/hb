#include "bar.hpp"
#include "config.hpp"
#include "start.hpp"
#include "state.hpp"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <treeparsepp/treeparsepp.hpp>
#include <vector>

namespace {

struct BarArgs {
    std::string dir;
    std::optional<int> width;
    bool no_color;
};

struct SendFile {
    std::string target;
    std::string filename;
};

struct SendMsg {
    std::string target;
    std::string message;
};

struct StartArgs {
    std::vector<std::string> models;
    std::optional<std::string> planner;
    std::optional<std::string> builder;
    std::string name;
    bool dry_run;
    bool foreground;
};

struct QuitArgs {
    std::string name;
};

struct OpenArgs {
    std::string name;
    bool dry_run;
};

const hb::Session& resolve_target(const std::vector<hb::Session>& sessions, const std::string& target,
                                   std::string& role_out) {
    auto [id, role] = hb::parse_target(target);
    auto session = hb::find_session_by_id(sessions, id);
    if (!session) {
        throw std::invalid_argument("no session '" + id + "' is registered (check $HB_STATE_DIR/sessions)");
    }
    if (role != "p" && role != "b" && role != session->role) {
        throw std::invalid_argument("session '" + id + "' has roles p, b (not '" + role + "')");
    }
    for (const auto& s : sessions) {
        if (s.harness == session->harness && s.id == session->id) {
            role_out = role;
            return s;
        }
    }
    throw std::invalid_argument("session '" + id + "' vanished");
}

void cmd_file(const SendFile& args) {
    auto paths = hb::state_paths();
    auto sessions = hb::load_sessions(paths);
    std::string role;
    const auto& session = resolve_target(sessions, args.target, role);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(args.filename, ec)) {
        throw std::invalid_argument("file not found: " + args.filename);
    }
    auto transport = hb::deliver(paths, session, args.target, "file", args.filename);
    bool live = transport != "inbox";
    std::cout << (live ? "\xe2\x9c\x93 sent " : "\xe2\x9c\x93 queued ") << "\xe2\x86\x92 " << session.harness
              << ' ' << args.target << " \xc2\xb7 " << args.filename;
    if (!live) std::cout << " \xc2\xb7 inbox";
    std::cout << '\n';
    if (!live) std::cout << "  no live transport \xe2\x80\x94 queued in the inbox for an adapter to pick up\n";
}

void cmd_msg(const SendMsg& args) {
    auto paths = hb::state_paths();
    auto sessions = hb::load_sessions(paths);
    std::string role;
    const auto& session = resolve_target(sessions, args.target, role);
    auto transport = hb::deliver(paths, session, args.target, "msg", args.message);
    bool live = transport != "inbox";
    std::cout << (live ? "\xe2\x9c\x93 delivered " : "\xe2\x9c\x93 queued ") << "\xe2\x86\x92 " << session.harness
              << ' ' << args.target << " \xc2\xb7 \"" << args.message << "\"";
    if (!live) std::cout << " \xc2\xb7 inbox";
    std::cout << '\n';
    if (!live) std::cout << "  no live transport \xe2\x80\x94 queued in the inbox for an adapter to pick up\n";
}

std::string session_models_text(const hb::Session& s) {
    std::string out;
    if (!s.planner_model.empty()) out += "p=" + s.planner_model;
    if (!s.builder_model.empty()) {
        if (!out.empty()) out += ' ';
        out += "b=" + s.builder_model;
    }
    return out;
}

void cmd_sessions() {
    auto paths = hb::state_paths();
    auto sessions = hb::load_sessions(paths);
    if (sessions.empty()) {
        std::cout << "no sessions registered in " << paths.sessions.string() << '\n';
        return;
    }
    std::cout << "HARNESS   SESSION  ROLE  STATUS  LABEL                     MODELS\n";
    for (const auto& s : sessions) {
        std::cout << s.harness;
        for (size_t i = s.harness.size(); i < 9; ++i) std::cout << ' ';
        std::cout << " " << s.id;
        for (size_t i = s.id.size(); i < 7; ++i) std::cout << ' ';
        std::cout << " " << s.role;
        for (size_t i = s.role.size(); i < 5; ++i) std::cout << ' ';
        std::cout << " " << s.status;
        for (size_t i = s.status.size(); i < 7; ++i) std::cout << ' ';
        std::cout << " " << s.label;
        for (size_t i = s.label.size(); i < 25; ++i) std::cout << ' ';
        std::cout << " " << session_models_text(s) << '\n';
    }
}

const hb::Session& resolve_session_ref(const std::vector<hb::Session>& sessions, const std::string& raw) {
    std::string query = hb::trim(raw);
    if (query.empty()) throw std::invalid_argument("session name is empty");
    auto matches = [&](auto predicate) {
        std::vector<const hb::Session*> out;
        for (const auto& s : sessions) {
            if (predicate(s)) out.push_back(&s);
        }
        return out;
    };
    auto require_one = [&](std::vector<const hb::Session*> found) -> const hb::Session* {
        if (found.empty()) return nullptr;
        if (found.size() == 1) return found.front();
        std::string ids;
        for (const auto* s : found) {
            if (!ids.empty()) ids += ", ";
            ids += s->harness + "/" + s->id;
        }
        throw std::invalid_argument("session name '" + query + "' is ambiguous (" + ids + "); use a session id");
    };
    if (auto* s = require_one(matches([&](const hb::Session& x) { return x.id == query; }))) return *s;
    if (auto* s = require_one(matches([&](const hb::Session& x) { return x.label == query; }))) return *s;
    if (auto* s = require_one(matches([&](const hb::Session& x) { return x.external_id == query; }))) return *s;
    if (auto slash = query.rfind('/'); slash != std::string::npos) {
        std::string harness = query.substr(0, slash);
        std::string id = query.substr(slash + 1);
        if (auto* s = require_one(matches([&](const hb::Session& x) {
                return x.harness == harness && x.id == id;
            })))
            return *s;
    }
    if (auto dot = query.rfind('.'); dot != std::string::npos && dot > 0 &&
        (query.substr(dot + 1) == "p" || query.substr(dot + 1) == "b")) {
        std::string id = query.substr(0, dot);
        if (auto* s = require_one(matches([&](const hb::Session& x) { return x.id == id; }))) return *s;
    }
    // Setup/profile name: quit the session started with that setup's display name.
    try {
        auto config = hb::load_config();
        if (const hb::Setup* setup = hb::find_setup(config, query)) {
            std::string label = !setup->label.empty() ? setup->label : setup->name;
            if (auto* s = require_one(matches([&](const hb::Session& x) {
                    return x.label == label && x.harness == setup->harness;
                })))
                return *s;
        }
    } catch (const std::exception&) {
        // A broken config should not block quitting an explicit session id/name.
    }
    throw std::invalid_argument("no session named '" + query + "' (list sessions with: hb list)");
}

void cmd_open(const OpenArgs& args) {
    auto paths = hb::state_paths();
    auto sessions = hb::load_sessions(paths);
    const auto& session = resolve_session_ref(sessions, args.name);
    int rc = hb::open_session(session, args.dry_run);
    if (rc != 0 && rc != 130 && rc != 143) {
        throw std::runtime_error("session process exited with status " + std::to_string(rc));
    }
}

void cmd_quit(const std::string& name) {
    auto paths = hb::state_paths();
    auto sessions = hb::load_sessions(paths);
    const auto& session = resolve_session_ref(sessions, name);
    std::string error;
    if (!hb::quit_session(paths, session, error)) {
        throw std::runtime_error(error.empty() ? "could not quit session '" + name + "'" : error);
    }
    std::cout << "\xe2\x9c\x93 quit " << session.harness << ' ' << session.id;
    if (!session.label.empty()) std::cout << " \xc2\xb7 " << session.label;
    std::cout << '\n';
}

void cmd_setups() {
    auto config = hb::load_config();
    if (config.setups.empty()) {
        std::cout << "no setups configured";
        if (config.path.empty()) std::cout << "\n";
        else std::cout << " in " << config.path.string() << "\n";
        return;
    }
    std::vector<std::string> headers{"SETUP", "HARNESS", "PLANNER", "BUILDER", "LABEL"};
    std::vector<size_t> widths(headers.size());
    for (size_t i = 0; i < headers.size(); ++i) widths[i] = headers[i].size();
    for (const auto& s : config.setups) {
        widths[0] = std::max(widths[0], s.name.size());
        widths[1] = std::max(widths[1], s.harness.size());
        widths[2] = std::max(widths[2], s.planner_model.size());
        widths[3] = std::max(widths[3], s.builder_model.size());
        widths[4] = std::max(widths[4], s.label.size());
    }
    auto print_row = [&](const std::vector<std::string>& cols) {
        for (size_t i = 0; i < cols.size(); ++i) {
            if (i) std::cout << "  ";
            std::cout << cols[i];
            if (i + 1 < cols.size())
                for (size_t j = cols[i].size(); j < widths[i]; ++j) std::cout << ' ';
        }
        std::cout << '\n';
    };
    print_row(headers);
    for (const auto& s : config.setups) {
        print_row({s.name, s.harness, s.planner_model, s.builder_model, s.label});
    }
}

std::vector<std::string> setup_start_args(const hb::Setup& setup, const std::vector<std::string>& rest) {
    std::vector<std::string> out{"start", setup.harness};
    if (!setup.planner_model.empty()) out.push_back("p=" + setup.planner_model);
    if (!setup.builder_model.empty()) out.push_back("b=" + setup.builder_model);
    if (!setup.label.empty()) {
        out.push_back("--name");
        out.push_back(setup.label);
    } else if (!setup.name.empty()) {
        out.push_back("--name");
        out.push_back(setup.name);
    }
    out.insert(out.end(), rest.begin(), rest.end());
    return out;
}

void parse_start_models(const StartArgs& args, std::string& planner, std::string& builder) {
    planner.clear();
    builder.clear();
    int bare = 0;
    auto strip = [](const std::string& token, const std::string& prefix, std::string& out) {
        if (token.rfind(prefix, 0) != 0) return false;
        out = token.substr(prefix.size());
        if (out.empty()) throw std::invalid_argument("empty model after '" + prefix + "'");
        return true;
    };
    for (const auto& token : args.models) {
        std::string value;
        if (strip(token, "p=", value) || strip(token, "plan=", value) || strip(token, "planner=", value)) {
            planner = value;
        } else if (strip(token, "b=", value) || strip(token, "build=", value) || strip(token, "builder=", value)) {
            builder = value;
        } else if (bare == 0) {
            planner = token;
            ++bare;
        } else if (bare == 1) {
            builder = token;
            ++bare;
        } else {
            throw std::invalid_argument("too many model tokens: use [planner] [builder] or p=<model> b=<model>");
        }
    }
    if (args.planner) planner = *args.planner;
    if (args.builder) builder = *args.builder;
}

tp::command make_start_command(const std::string& harness) {
    return tp::command{
        .name = harness,
        .help = "Start " + harness + " with planner/builder models.",
        .callback = tp::bind([harness](const StartArgs& args) {
            hb::StartRequest req;
            req.harness = harness;
            parse_start_models(args, req.planner_model, req.builder_model);
            req.name = args.name;
            req.dry_run = args.dry_run;
            req.foreground = args.foreground;
            int rc = hb::start_session(req);
            if (rc != 0 && rc != 130 && rc != 143) {
                throw std::runtime_error("session process exited with status " + std::to_string(rc));
            }
        }),
        .arguments = {{
            .name = "models",
            .help = "Shorthand: [planner] [builder] or p=<model> b=<model>",
            .nargs = "*",
        }},
    };
}

std::vector<tp::option> start_option_defs() {
    return {
        {.flags = {"--planner", "-p"}, .help = "Planner model (p= shorthand)"},
        {.flags = {"--builder", "-b"}, .help = "Builder model (b= shorthand)"},
        {.flags = {"--name", "-n"}, .help = "Session display name", .default_ = ""},
        {.flags = {"--dry-run"}, .help = "Print the launch plan without starting", .flag = true},
        {.flags = {"--foreground", "--fg"}, .help = "Run in this terminal instead of herdr", .flag = true},
    };
}

bool reserved_setup_name(const std::string& name) {
    static const char* reserved[] = {"bar",    "start",  "send",   "sessions", "list", "open", "quit",
                                     "setups", "help",   "opencode", "oc",      "pi",   "grok",
                                     "gk",     "claude", "cl",      "codex",    "cx",   "goose",
                                     "gs"};
    for (const char* r : reserved) {
        if (name == r) return true;
    }
    return false;
}

tp::cli make_cli() {
    tp::cli cli{
        .name = "hb",
        .help = "harnessbar (hb) — agent status bar and session handoff. Bare hb renders the bar; hb <setup> starts a configured setup.",
        .version = "0.5.1",
        .theme = "tokyo_night",
    };

    cli.commands.push_back({
        .name = "bar",
        .help = "Render the one-line status bar for a directory.",
        .callback = tp::bind([](const BarArgs& args) {
            hb::BarRequest req;
            req.dir = args.dir;
            req.width = args.width;
            req.no_color = args.no_color;
            hb::run_bar(req);
        }),
        .options = {
            {.flags = {"--dir", "-C"}, .help = "Directory to inspect", .default_ = "."},
            {.flags = {"--width", "-w"}, .arg_type = tp::int_, .help = "Maximum columns before compressing"},
            {.flags = {"--no-color"}, .help = "Disable ANSI color", .flag = true},
        },
        .sort_key = 0,
    });

    tp::group start{.name = "start", .help = "Start harness sessions with planner/builder model shorthand.",
                    .options = start_option_defs(), .sort_key = 1};
    for (const char* harness : {"opencode", "pi", "claude", "codex", "grok", "goose"}) {
        start.commands.push_back(make_start_command(harness));
    }
    cli.subgroups.push_back(std::move(start));

    tp::group send{.name = "send", .help = "Send a file or message to a session role.", .sort_key = 2};
    send.arguments.push_back(
        {.name = "target", .help = "Session id with optional role, e.g. o1 (builder) or o1.p (planner)", .sort_key = 0});
    send.commands.push_back({
        .name = "file",
        .help = "Pass a file to the session.",
        .callback = tp::bind([](const SendFile& args) { cmd_file(args); }),
        .arguments = {{.name = "filename", .help = "File to pass", .sort_key = 1}},
        .sort_key = 0,
    });
    send.commands.push_back({
        .name = "msg",
        .help = "Pass a message to the session.",
        .callback = tp::bind([](const SendMsg& args) { cmd_msg(args); }),
        .arguments = {{.name = "message", .help = "Message to pass", .sort_key = 1}},
        .sort_key = 1,
    });
    cli.subgroups.push_back(std::move(send));

    cli.commands.push_back({
        .name = "sessions",
        .help = "List registered harness sessions.",
        .callback = tp::bind([] { cmd_sessions(); }),
        .sort_key = 3,
    });

    cli.commands.push_back({
        .name = "list",
        .help = "List harness sessions that can be targeted, opened, or quit.",
        .callback = tp::bind([] { cmd_sessions(); }),
        .sort_key = 4,
    });

    cli.commands.push_back({
        .name = "open",
        .help = "Open a session in its CLI (opencode --session, or that harness's resume command).",
        .callback = tp::bind([](const OpenArgs& args) { cmd_open(args); }),
        .arguments = {{.name = "name", .help = "Session id or name from hb list"}},
        .options = {
            {.flags = {"--dry-run"}, .help = "Print the launch command without running it", .flag = true},
        },
        .sort_key = 5,
    });

    cli.commands.push_back({
        .name = "quit",
        .help = "Quit a running session by session id or display name.",
        .callback = tp::bind([](const QuitArgs& args) { cmd_quit(args.name); }),
        .arguments = {{.name = "name", .help = "Session id or name from hb list"}},
        .sort_key = 6,
    });

    cli.commands.push_back({
        .name = "setups",
        .help = "List harness+planner+builder setups from the config file.",
        .callback = tp::bind([] { cmd_setups(); }),
        .sort_key = 7,
    });

    // Surface configured setups as selectable entries in help (and -j).
    try {
        auto config = hb::load_config();
        for (const auto& setup : config.setups) {
            if (reserved_setup_name(setup.name)) continue;
            if (std::any_of(cli.commands.begin(), cli.commands.end(),
                            [&](const tp::command& c) { return c.name == setup.name; }))
                continue;
            std::string help = setup.harness;
            if (!setup.planner_model.empty()) help += " \xc2\xb7 planner " + setup.planner_model;
            if (!setup.builder_model.empty()) help += " \xc2\xb7 builder " + setup.builder_model;
            if (!setup.label.empty() && setup.label != setup.name) help += " \xc2\xb7 " + setup.label;
            cli.commands.push_back({
                .name = setup.name,
                .help = help,
                .callback = tp::bind([] {}),
                .sort_key = 2,
            });
        }
    } catch (const std::exception&) {
        // Keep help available even if the config file is malformed.
    }

    return cli;
}

std::optional<std::string> canonical_harness(const std::string& token) {
    return hb::canonical_harness_token(token);
}

/// True for the built-in root commands; anything else is a setup name or a
/// session target handled by the shorthand dispatch in main().
bool is_root_command(const std::string& token) {
    return token == "bar" || token == "send" || token == "sessions" || token == "list" ||
           token == "open" || token == "quit" || token == "setups" || token == "start";
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(argc > 0 ? argc - 1 : 0));
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);

    try {
        if (args.empty()) {
            // Bare `hb` renders the bar for the current directory.
            hb::BarRequest req;
            return hb::run_bar(req);
        }
        if (args[0] == "__finish") {
            if (args.size() < 3) throw std::invalid_argument("usage: hb __finish <harness> <id>");
            hb::finish_started_session(args[1], args[2]);
            return 0;
        }
        if (args[0] == "start") {
            if (args.size() >= 2 && (args[1].empty() || args[1][0] != '-')) {
                if (auto harness = canonical_harness(args[1])) {
                    args[1] = *harness;
                } else {
                    auto config = hb::load_config();
                    const hb::Setup* setup = hb::find_setup(config, args[1]);
                    if (!setup) {
                        throw std::invalid_argument("unknown harness or setup '" + args[1] +
                                                    "' (list setups with: hb setups)");
                    }
                    std::vector<std::string> rest(args.begin() + 2, args.end());
                    args = setup_start_args(*setup, rest);
                }
            }
        } else if (auto harness = canonical_harness(args[0])) {
            std::string canonical = *harness;
            std::vector<std::string> rest(args.begin() + 1, args.end());
            bool expanded = false;
            if (!rest.empty() && !rest[0].empty() && rest[0][0] != '-') {
                auto config = hb::load_config();
                if (const hb::Setup* setup = hb::find_setup(config, rest[0])) {
                    if (setup->harness != canonical) {
                        throw std::invalid_argument("setup '" + setup->name + "' is for " + setup->harness +
                                                    ", not " + canonical);
                    }
                    rest.erase(rest.begin());
                    hb::Setup selected = *setup;
                    selected.harness = canonical;
                    args = setup_start_args(selected, rest);
                    expanded = true;
                }
            }
            if (!expanded) {
                args.insert(args.begin(), "start");
                args[1] = canonical;
            }
        } else if (!is_root_command(args[0]) && !args[0].empty() && args[0][0] != '-') {
            // Setup-name or session-target shorthand: `hb <setup> [options]` starts
            // a configured setup; `hb o1.p file f` == `hb send o1.p file f`.
            auto config = hb::load_config();
            const hb::Setup* setup =
                args[0].find('.') == std::string::npos ? hb::find_setup(config, args[0]) : nullptr;
            if (setup) {
                std::vector<std::string> rest(args.begin() + 1, args.end());
                args = setup_start_args(*setup, rest);
            } else {
                args.insert(args.begin(), "send");
            }
        }

        bool root = is_root_command(args[0]) || (!args[0].empty() && args[0][0] == '-');
        if (!root) args.insert(args.begin(), "send");

        tp::cli cli = make_cli();
        return cli.run(args);
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << '\n';
        return 1;
    }
}
