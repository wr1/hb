#include "start.hpp"
#include "process.hpp"
#include "state.hpp"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace hb {
namespace fs = std::filesystem;

namespace {

std::string harness_prefix(const std::string& harness) {
    if (const auto* info = harness_info(harness)) return info->prefix;
    return "o";
}

std::string next_session_id(const StatePaths& paths, const fs::path& dir, const std::string& harness) {
    const std::string prefix = harness_prefix(harness);
    int max_number = 0;
    for (const auto& s : load_sessions(paths, dir)) {
        if (s.harness != harness) continue;
        if (s.id.size() <= prefix.size() || s.id.rfind(prefix, 0) != 0) continue;
        std::string rest = s.id.substr(prefix.size());
        if (rest.empty() || !std::all_of(rest.begin(), rest.end(), [](unsigned char c) { return std::isdigit(c); }))
            continue;
        try {
            max_number = std::max(max_number, std::stoi(rest));
        } catch (const std::exception&) {
        }
    }
    return prefix + std::to_string(max_number + 1);
}

std::string shell_word(const std::string& value) {
    static constexpr const char* safe = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./:@%+=,-";
    if (!value.empty() && value.find_first_not_of(safe) == std::string::npos) return value;
    std::string out = "'";
    for (char c : value) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
}

std::string env_assignments(const std::vector<std::pair<std::string, std::string>>& env) {
    std::string out;
    for (const auto& [key, value] : env) {
        if (!out.empty()) out += ' ';
        out += key + "=" + shell_word(value);
    }
    return out;
}

std::string command_line(const std::vector<std::string>& args,
                         const std::vector<std::pair<std::string, std::string>>& env) {
    std::string out = env_assignments(env);
    for (const auto& arg : args) {
        if (!out.empty()) out += ' ';
        out += shell_word(arg);
    }
    return out;
}

std::string models_detail(const StartRequest& req) {
    std::string out;
    if (!req.planner_model.empty()) out += " · planner=" + req.planner_model;
    if (!req.builder_model.empty()) out += " · builder=" + req.builder_model;
    return out;
}

void add_recorded_model_env(const std::string& harness, const std::string& planner, const std::string& builder,
                            std::vector<std::pair<std::string, std::string>>& env) {
    if (!planner.empty()) env.emplace_back("HB_PLANNER_MODEL", planner);
    if (!builder.empty()) env.emplace_back("HB_BUILDER_MODEL", builder);
    if (harness != "opencode" || (planner.empty() && builder.empty())) return;
    std::string config = "{\"agent\":{";
    bool first = true;
    if (!planner.empty()) {
        config += "\"plan\":{\"model\":\"" + json_escape(planner) + "\"}";
        first = false;
    }
    if (!builder.empty()) {
        if (!first) config += ',';
        config += "\"build\":{\"model\":\"" + json_escape(builder) + "\"}";
    }
    config += "}}";
    env.emplace_back("OPENCODE_CONFIG_CONTENT", config);
}

bool executable_found(const std::string& path) { return path.find('/') != std::string::npos; }

void build_open_command(const Session& session, std::vector<std::string>& args,
                        std::vector<std::pair<std::string, std::string>>& env) {
    const auto* info = harness_info(session.harness);
    const bool native = info && info->resumable && !session.external_id.empty();
    if (native) {
        args.push_back(resolve_executable(session.harness));
        add_recorded_model_env(session.harness, session.planner_model, session.builder_model, env);
        if (session.harness == "opencode" || session.harness == "pi") {
            args.push_back("--session");
            args.push_back(session.external_id);
        } else if (session.harness == "claude" || session.harness == "grok") {
            args.push_back("--resume");
            args.push_back(session.external_id);
        } else if (session.harness == "goose") {
            args.push_back("session");
            args.push_back("--resume");
            args.push_back("--session-id");
            args.push_back(session.external_id);
        } else {
            args.push_back("resume");
            args.push_back(session.external_id);
        }
        return;
    }
    if (!session.terminal.empty()) {
        args.push_back(resolve_executable("herdr-core"));
        args.push_back("attach");
        args.push_back(session.terminal);
        return;
    }
    // goose sessions started by hb carry their name; resume by name when the
    // native id is unknown (e.g. after the managed terminal is gone).
    if (session.harness == "goose" && !session.label.empty()) {
        args.push_back(resolve_executable(session.harness));
        args.push_back("session");
        args.push_back("--resume");
        args.push_back("--name");
        args.push_back(session.label);
        return;
    }
    throw std::runtime_error("session '" + session.id + "' has no " + session.harness +
                             " id or managed terminal to open");
}

void build_launch(const StartRequest& req, const std::string& external_id, std::vector<std::string>& args,
                  std::vector<std::pair<std::string, std::string>>& env) {
    std::string binary = resolve_executable(req.harness);
    args.push_back(binary);

    add_recorded_model_env(req.harness, req.planner_model, req.builder_model, env);

    if (req.harness == "opencode") {
        if (!external_id.empty()) {
            args.push_back("--session");
            args.push_back(external_id);
        }
    } else if (req.harness == "pi") {
        if (!req.builder_model.empty()) {
            args.push_back("--model");
            args.push_back(req.builder_model);
        } else if (!req.planner_model.empty()) {
            args.push_back("--model");
            args.push_back(req.planner_model);
        }
        if (!req.planner_model.empty() && !req.builder_model.empty()) {
            args.push_back("--models");
            args.push_back(req.planner_model + "," + req.builder_model);
        }
        if (!req.name.empty()) {
            args.push_back("--name");
            args.push_back(req.name);
        }
    } else if (req.harness == "claude") {
        if (!req.builder_model.empty()) {
            args.push_back("--model");
            args.push_back(req.builder_model);
        } else if (!req.planner_model.empty()) {
            args.push_back("--model");
            args.push_back(req.planner_model);
        }
        if (!req.name.empty()) {
            args.push_back("--name");
            args.push_back(req.name);
        }
    } else if (req.harness == "codex") {
        const std::string& model = !req.builder_model.empty() ? req.builder_model : req.planner_model;
        if (!model.empty()) {
            args.push_back("-m");
            args.push_back(model);
        }
    } else if (req.harness == "grok") {
        if (!req.builder_model.empty()) {
            args.push_back("--model");
            args.push_back(req.builder_model);
        } else if (!req.planner_model.empty()) {
            args.push_back("--model");
            args.push_back(req.planner_model);
        }
    } else if (req.harness == "goose") {
        // goose is single-model: the builder model (or the only one given) picks
        // GOOSE_MODEL; a provider/model shorthand also sets GOOSE_PROVIDER.
        args.push_back("session");
        const std::string& model = !req.builder_model.empty() ? req.builder_model : req.planner_model;
        if (!model.empty()) {
            auto slash = model.find('/');
            if (slash != std::string::npos && slash > 0 && slash + 1 < model.size()) {
                env.emplace_back("GOOSE_PROVIDER", model.substr(0, slash));
                env.emplace_back("GOOSE_MODEL", model.substr(slash + 1));
            } else {
                env.emplace_back("GOOSE_MODEL", model);
            }
        }
        if (!req.name.empty()) {
            args.push_back("--name");
            args.push_back(req.name);
        }
    } else {
        throw std::invalid_argument("unknown harness '" + req.harness + "'");
    }
}

int run_foreground(const std::vector<std::string>& args,
                   const std::vector<std::pair<std::string, std::string>>& env) {
    pid_t pid = ::fork();
    if (pid < 0) throw std::runtime_error("fork failed");
    if (pid == 0) {
        for (const auto& [key, value] : env) ::setenv(key.c_str(), value.c_str(), 1);
        std::signal(SIGINT, SIG_DFL);
        std::signal(SIGTERM, SIG_DFL);
        std::signal(SIGHUP, SIG_DFL);
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execvp(argv[0], argv.data());
        ::_exit(127);
    }
    auto previous = std::signal(SIGINT, SIG_IGN);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) break;
    }
    std::signal(SIGINT, previous);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}

}  // namespace

void finish_started_session(const std::string& harness, const std::string& id) {
    finish_session(state_paths(), harness, id);
}

int start_session(const StartRequest& req) {
    auto paths = state_paths();
    std::error_code ec;
    fs::path cwd = fs::weakly_canonical(fs::current_path(ec), ec);
    if (ec || cwd.empty()) cwd = fs::current_path();

    const std::string id = next_session_id(paths, cwd, req.harness);
    std::string external_id;
    std::string title = req.name.empty() ? ("hb " + req.harness + " " + id) : req.name;

    if (req.harness == "opencode") {
        if (req.dry_run) {
            external_id = "ses_<new>";
        } else {
            std::string error;
            if (!opencode_create_session(title, cwd, external_id, error)) {
                throw std::runtime_error("could not create opencode session: " + error);
            }
        }
    }

    // goose has no pre-created session id, so every hb-started goose session
    // gets a name: `hb open` can then resume it by name after the managed
    // terminal is gone.
    StartRequest launch = req;
    if (launch.harness == "goose" && launch.name.empty()) launch.name = title;

    std::vector<std::string> args;
    std::vector<std::pair<std::string, std::string>> env;
    build_launch(launch, external_id, args, env);

    if (req.dry_run) {
        std::cout << "session: " << req.harness << ' ' << id << '\n';
        if (req.harness == "opencode") {
            std::cout << "external_id: " << external_id << '\n';
        }
        if (!req.name.empty()) std::cout << "name: " << req.name << '\n';
        std::cout << "command: " << command_line(args, env) << '\n';
        return 0;
    }

    Session session;
    session.harness = req.harness;
    session.id = id;
    session.role = "p";
    session.status = "active";
    session.label = title;
    session.external_id = external_id;
    session.planner_model = req.planner_model;
    session.builder_model = req.builder_model;
    save_session(paths, session);

    const bool wants_herdr = !req.foreground;
    if (wants_herdr) {
        std::string herdr = resolve_executable("herdr-core");
        bool found = herdr.find('/') != std::string::npos;
        if (found) {
            std::string wrapper = command_line(args, env) + "; __hb_rc=$?; HB_STATE_DIR=" +
                                  shell_word(paths.root.string()) + " " + shell_word(self_executable()) +
                                  " __finish " + shell_word(req.harness) + " " + shell_word(id) +
                                  "; exit $__hb_rc";
            std::string term_name = "hb-" + req.harness + "-" + id;
            std::vector<std::string> cmd{herdr, "run", "--bg", "--outlive-parent", "--no-notify", "--name",
                                         term_name, "--cwd", cwd.string(), "--label",
                                         "hb.harness=" + req.harness, "--label", "hb.session=" + id,
                                         "--", "sh", "-c", wrapper};
            ProcessResult res = capture_process(cmd);
            if (res.ok) {
                auto address = json_string_field(res.out, "address");
                if (!address || address->empty()) {
                    finish_session(paths, req.harness, id);
                    throw std::runtime_error("herdr-core run returned unexpected output: " + res.out);
                }
                session.terminal = *address;
                save_session(paths, session);
                std::cout << "\xe2\x9c\x93 started " << req.harness << ' ' << id << models_detail(req)
                          << " \xc2\xb7 herdr " << term_name << " (" << *address << ")\n";
                return 0;
            }
            std::cerr << "hb: herdr-core unavailable, launching in foreground\n";
        }
    }

    if (args.empty() || !executable_found(args[0])) {
        finish_session(paths, req.harness, id);
        throw std::runtime_error("harness binary '" + req.harness + "' not found on PATH");
    }
    std::cout << "\xe2\x9c\x93 started " << req.harness << ' ' << id << models_detail(req)
              << " \xc2\xb7 foreground\n";
    std::cout.flush();
    int rc = run_foreground(args, env);
    finish_session(paths, req.harness, id);
    return rc;
}

int open_session(const Session& session, bool dry_run) {
    std::vector<std::string> args;
    std::vector<std::pair<std::string, std::string>> env;
    build_open_command(session, args, env);
    if (dry_run) {
        std::cout << "session: " << session.harness << ' ' << session.id << '\n';
        std::cout << "command: " << command_line(args, env) << '\n';
        return 0;
    }
    if (args.empty() || !executable_found(args[0])) {
        const std::string missing = session.external_id.empty() && !session.terminal.empty()
                                        ? "herdr-core"
                                        : session.harness;
        throw std::runtime_error("'" + missing + "' not found on PATH");
    }
    std::cout << "\xe2\x9c\x93 open " << session.harness << ' ' << session.id << '\n';
    std::cout.flush();
    return run_foreground(args, env);
}

}  // namespace hb
