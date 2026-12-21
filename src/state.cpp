#include "state.hpp"
#include "process.hpp"

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <map>
#include <netdb.h>
#include <set>
#include <sstream>
#include <sqlite3.h>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace hb {
namespace fs = std::filesystem;

std::string trim(std::string value) {
    auto not_space = [](unsigned char c) { return !std::isspace(c); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    return value;
}

std::string json_escape(const std::string& value) {
    std::string out;
    out.reserve(value.size() + 8);
    static constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : value) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    out += "\\u00";
                    out += hex[c >> 4];
                    out += hex[c & 0x0f];
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

StatePaths state_paths() {
    fs::path root;
    if (const char* env = std::getenv("HB_STATE_DIR"); env && *env) {
        root = env;
    } else if (const char* xdg = std::getenv("XDG_STATE_HOME"); xdg && *xdg) {
        root = fs::path(xdg) / "harnessbar";
    } else if (const char* home = std::getenv("HOME"); home && *home) {
        root = fs::path(home) / ".local" / "state" / "harnessbar";
    } else {
        root = fs::path(".harnessbar");
    }
    return StatePaths{root, root / "sessions", root / "inbox"};
}

namespace {

bool natural_less(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (std::isdigit(static_cast<unsigned char>(a[i])) && std::isdigit(static_cast<unsigned char>(b[j]))) {
            size_t i0 = i, j0 = j;
            while (i < a.size() && std::isdigit(static_cast<unsigned char>(a[i]))) ++i;
            while (j < b.size() && std::isdigit(static_cast<unsigned char>(b[j]))) ++j;
            std::string na = a.substr(i0, i - i0), nb = b.substr(j0, j - j0);
            na.erase(0, na.find_first_not_of('0'));
            nb.erase(0, nb.find_first_not_of('0'));
            if (na.size() != nb.size()) return na.size() < nb.size();
            if (na != nb) return na < nb;
        } else {
            char ca = static_cast<char>(std::tolower(static_cast<unsigned char>(a[i])));
            char cb = static_cast<char>(std::tolower(static_cast<unsigned char>(b[j])));
            if (ca != cb) return ca < cb;
            ++i;
            ++j;
        }
    }
    return a.size() - i < b.size() - j;
}

bool read_session_file(const fs::path& file, Session& out) {
    std::ifstream in(file);
    if (!in) return false;
    Session s;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        auto eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(t.substr(0, eq));
        std::string val = trim(t.substr(eq + 1));
        if (val.size() >= 2 && ((val.front() == '"' && val.back() == '"') || (val.front() == '\'' && val.back() == '\''))) {
            val = val.substr(1, val.size() - 2);
        }
        if (key == "harness") s.harness = val;
        else if (key == "id") s.id = val;
        else if (key == "role") s.role = val;
        else if (key == "status") s.status = val;
        else if (key == "label") s.label = val;
        else if (key == "external_id") s.external_id = val;
        else if (key == "planner_model") s.planner_model = val;
        else if (key == "builder_model") s.builder_model = val;
        else if (key == "terminal") s.terminal = val;
    }
    if (s.harness.empty() || s.id.empty()) return false;
    if (s.status != "active" && s.status != "done") return false;
    if (s.role.empty()) s.role = "p";
    out = std::move(s);
    return true;
}

std::string sanitize_component(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    for (unsigned char c : value) {
        if (std::isalnum(c) || c == '_' || c == '-' || c == '.') out += static_cast<char>(c);
        else out += '_';
    }
    return out.empty() ? "_" : out;
}

std::string normalized_dir(const fs::path& p) {
    std::error_code ec;
    fs::path n = fs::weakly_canonical(fs::absolute(p, ec), ec);
    if (ec) n = fs::absolute(p).lexically_normal();
    std::string s = n.string();
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return s;
}

std::optional<fs::path> opencode_db_path() {
    if (const char* env = std::getenv("HB_OPENCODE_DB"); env) {
        std::string v = trim(env);
        if (v.empty() || v == "0" || v == "off" || v == "none" || v == "false") return std::nullopt;
        return fs::path(v);
    }
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) {
        return fs::path(xdg) / "opencode" / "opencode.db";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return fs::path(home) / ".local" / "share" / "opencode" / "opencode.db";
    }
    return std::nullopt;
}

std::optional<fs::path> goose_db_path() {
    if (const char* env = std::getenv("HB_GOOSE_DB")) {
        std::string v = trim(env);
        if (v.empty() || v == "0" || v == "off" || v == "none" || v == "false") return std::nullopt;
        return fs::path(v);
    }
    if (const char* xdg = std::getenv("XDG_DATA_HOME")) {
        return fs::path(xdg) / "goose" / "sessions" / "sessions.db";
    }
    if (const char* home = std::getenv("HOME")) {
        return fs::path(home) / ".local" / "share" / "goose" / "sessions" / "sessions.db";
    }
    return std::nullopt;
}

std::optional<fs::path> opencode_service_path() {
    if (const char* env = std::getenv("HB_OPENCODE_SERVICE_JSON"); env) {
        std::string v = trim(env);
        if (v.empty() || v == "0" || v == "off" || v == "none" || v == "false") return std::nullopt;
        return fs::path(v);
    }
    if (const char* xdg = std::getenv("XDG_STATE_HOME"); xdg && *xdg) {
        return fs::path(xdg) / "opencode" / "service.json";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return fs::path(home) / ".local" / "state" / "opencode" / "service.json";
    }
    return std::nullopt;
}

std::string base64_encode(const std::string& in) {
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    for (size_t i = 0; i < in.size(); i += 3) {
        unsigned int v = static_cast<unsigned char>(in[i]) << 16;
        if (i + 1 < in.size()) v |= static_cast<unsigned char>(in[i + 1]) << 8;
        if (i + 2 < in.size()) v |= static_cast<unsigned char>(in[i + 2]);
        out += table[(v >> 18) & 63];
        out += table[(v >> 12) & 63];
        out += i + 1 < in.size() ? table[(v >> 6) & 63] : '=';
        out += i + 2 < in.size() ? table[v & 63] : '=';
    }
    return out;
}

std::string percent_encode_path(const std::string& in) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : in) {
        if (std::isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 0x0f];
        }
    }
    return out;
}

struct HttpResponse {
    int status = 0;
    std::string body;
};

HttpResponse http_post(const std::string& host, const std::string& port, const std::string& path,
                       const std::string& password, const std::string& body) {
    HttpResponse result;
    struct addrinfo hints {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
        throw std::runtime_error("cannot resolve opencode service host " + host);
    }
    int sock = -1;
    for (auto* ai = res; ai; ai = ai->ai_next) {
        sock = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (sock < 0) continue;
        struct timeval tv {};
        tv.tv_sec = 2;
        ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (::connect(sock, ai->ai_addr, ai->ai_addrlen) == 0) break;
        ::close(sock);
        sock = -1;
    }
    ::freeaddrinfo(res);
    if (sock < 0) throw std::runtime_error("cannot connect to opencode service at " + host + ":" + port);

    std::string request;
    request += "POST " + path + " HTTP/1.1\r\n";
    request += "Host: " + host + ":" + port + "\r\n";
    request += "Authorization: Basic " + base64_encode("opencode:" + password) + "\r\n";
    request += "Content-Type: application/json\r\n";
    request += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    request += "Connection: close\r\n\r\n";
    request += body;

    size_t sent = 0;
    while (sent < request.size()) {
        ssize_t n = ::send(sock, request.data() + sent, request.size() - sent, 0);
        if (n <= 0) {
            ::close(sock);
            throw std::runtime_error("failed sending request to opencode service");
        }
        sent += static_cast<size_t>(n);
    }
    std::string raw;
    char buf[4096];
    ssize_t n;
    while ((n = ::recv(sock, buf, sizeof(buf), 0)) > 0) raw.append(buf, static_cast<size_t>(n));
    ::close(sock);
    if (raw.empty()) throw std::runtime_error("empty response from opencode service");

    auto line_end = raw.find("\r\n");
    if (line_end == std::string::npos) line_end = raw.find('\n');
    std::string status_line = raw.substr(0, line_end);
    std::istringstream sl(status_line);
    std::string http_version;
    sl >> http_version >> result.status;
    if (http_version.rfind("HTTP/", 0) != 0 || result.status == 0) {
        throw std::runtime_error("malformed response from opencode service");
    }
    auto header_end = raw.find("\r\n\r\n");
    if (header_end != std::string::npos) {
        result.body = raw.substr(header_end + 4);
    }
    return result;
}

std::string build_opencode_prompt_json(const Session& session, const std::string& kind, const std::string& value) {
    std::string body = "{\"text\":\"" + json_escape(value) + "\",\"delivery\":\"queue\"";
    if (kind == "file") {
        std::error_code ec;
        fs::path abs = fs::weakly_canonical(fs::absolute(value, ec), ec);
        if (ec) abs = fs::absolute(value).lexically_normal();
        std::string uri = "file://" + percent_encode_path(abs.string());
        body += ",\"files\":[{\"uri\":\"" + json_escape(uri) + "\",\"name\":\"" +
                json_escape(abs.filename().string()) + "\"}]";
    }
    (void)session;
    body += "}";
    return body;
}

struct OpencodeService {
    std::string host;
    std::string port;
    std::string password;
};

/// Returns false when the service is not configured (error empty) or invalid (error set).
bool load_opencode_service(OpencodeService& svc, std::string& error) {
    auto svc_path = opencode_service_path();
    if (!svc_path) return false;
    std::error_code ec;
    if (!fs::is_regular_file(*svc_path, ec)) return false;
    std::ifstream in(*svc_path);
    if (!in) {
        error = "cannot read opencode service config " + svc_path->string();
        return false;
    }
    std::string config((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto url = json_string_field(config, "url");
    auto password = json_string_field(config, "password");
    if (!url || !password) {
        error = "invalid opencode service config " + svc_path->string();
        return false;
    }
    std::string base = *url;
    if (base.rfind("http://", 0) != 0) {
        error = "unsupported opencode service url " + *url;
        return false;
    }
    base = base.substr(7);
    auto slash = base.find('/');
    if (slash != std::string::npos) base = base.substr(0, slash);
    std::string host = base, port = "80";
    if (!base.empty() && base.front() == '[') {
        auto close = base.find(']');
        if (close != std::string::npos) {
            host = base.substr(1, close - 1);
            if (close + 1 < base.size() && base[close + 1] == ':') port = base.substr(close + 2);
        }
    } else {
        auto colon = base.rfind(':');
        if (colon != std::string::npos) {
            host = base.substr(0, colon);
            port = base.substr(colon + 1);
        }
    }
    if (host.empty() || port.empty()) {
        error = "invalid opencode service url " + *url;
        return false;
    }
    svc = OpencodeService{host, port, *password};
    return true;
}

bool opencode_http_post(const OpencodeService& svc, const std::string& path, const std::string& body,
                        std::string& response_body, std::string& error) {
    try {
        HttpResponse res = http_post(svc.host, svc.port, path, svc.password, body);
        if (res.status < 200 || res.status >= 300) {
            std::string snippet = res.body.substr(0, 240);
            error = "opencode API returned HTTP " + std::to_string(res.status) + (snippet.empty() ? "" : ": " + snippet);
            return false;
        }
        response_body = std::move(res.body);
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

bool opencode_api_deliver(const Session& session, const std::string& kind, const std::string& value,
                          std::string& error) {
    OpencodeService svc;
    std::string svc_error;
    if (!load_opencode_service(svc, svc_error)) {
        if (!svc_error.empty()) error = svc_error;
        return false;
    }

    std::string real_id = session.external_id.empty() ? session.id : session.external_id;
    std::string path = "/api/session/" + percent_encode_path(real_id) + "/prompt";
    std::string body = build_opencode_prompt_json(session, kind, value);
    std::string response;
    return opencode_http_post(svc, path, body, response, error);
}

std::vector<std::string> parse_cmdline(const fs::path& proc_dir) {
    std::ifstream cmd(proc_dir / "cmdline", std::ios::binary);
    if (!cmd) return {};
    std::string raw((std::istreambuf_iterator<char>(cmd)), std::istreambuf_iterator<char>());
    std::vector<std::string> argv;
    std::string token;
    for (char c : raw) {
        if (c == '\0') {
            if (!token.empty()) argv.push_back(token);
            token.clear();
        } else {
            token += c;
        }
    }
    if (!token.empty()) argv.push_back(token);
    return argv;
}

/// True when some process runs with cwd == dir and its argv satisfies `accept`.
bool process_open_in(const fs::path& dir, const std::function<bool(const std::vector<std::string>&)>& accept) {
    std::error_code ec;
    const std::string target = normalized_dir(dir);
    for (const auto& entry : fs::directory_iterator("/proc", ec)) {
        if (ec) break;
        std::string name = entry.path().filename().string();
        if (name.empty() || !std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isdigit(c); }))
            continue;
        std::error_code link_ec;
        fs::path cwd = fs::read_symlink(entry.path() / "cwd", link_ec);
        if (link_ec || cwd.empty()) continue;
        if (normalized_dir(cwd) != target) continue;
        auto argv = parse_cmdline(entry.path());
        if (!argv.empty() && accept(argv)) return true;
    }
    return false;
}

bool opencode_tui_open_in(const fs::path& dir) {
    return process_open_in(dir, [](const std::vector<std::string>& argv) {
        if (fs::path(argv[0]).filename() != "opencode") return false;
        for (const auto& a : argv) {
            if (a == "--service" || a == "serve" || a == "service") return false;
        }
        return true;
    });
}

bool goose_process_open_in(const fs::path& dir) {
    return process_open_in(dir, [](const std::vector<std::string>& argv) {
        return fs::path(argv[0]).filename() == "goose";
    });
}

std::vector<Session> discover_opencode(const fs::path& dir, const std::set<std::string>& excluded_external_ids,
                                       const std::set<std::string>& used_ids) {
    std::vector<Session> out;
    auto db_path = opencode_db_path();
    if (!db_path) return out;
    std::error_code ec;
    if (!fs::is_regular_file(*db_path, ec)) return out;

    sqlite3* db = nullptr;
    if (sqlite3_open_v2(db_path->c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return out;
    }
    sqlite3_busy_timeout(db, 250);

    const char* sql =
        "SELECT id, directory, COALESCE(title, ''), COALESCE(time_updated, 0), "
        "COALESCE(time_idle, 0), COALESCE(time_busy, 0) "
        "FROM session_v2 "
        "WHERE parent_id IS NULL AND time_archived IS NULL "
        "ORDER BY time_updated DESC LIMIT 200";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        sqlite3_close(db);
        return out;
    }

    const std::string wanted = normalized_dir(dir);
    struct Row {
        std::string id;
        std::string title;
        long long idle = 0;
        long long busy = 0;
    };
    std::vector<Row> rows;
    constexpr size_t kMaxSessions = 9;
    while (sqlite3_step(stmt) == SQLITE_ROW && rows.size() < kMaxSessions) {
        const unsigned char* raw_dir = sqlite3_column_text(stmt, 1);
        if (!raw_dir) continue;
        if (normalized_dir(reinterpret_cast<const char*>(raw_dir)) != wanted) continue;
        const unsigned char* raw_id = sqlite3_column_text(stmt, 0);
        const unsigned char* raw_title = sqlite3_column_text(stmt, 2);
        Row row;
        row.id = raw_id ? reinterpret_cast<const char*>(raw_id) : "";
        row.title = raw_title ? reinterpret_cast<const char*>(raw_title) : "";
        row.idle = sqlite3_column_int64(stmt, 4);
        row.busy = sqlite3_column_int64(stmt, 5);
        if (row.id.empty()) continue;
        rows.push_back(std::move(row));
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);

    if (rows.empty()) return out;
    bool tui_open = opencode_tui_open_in(dir);
    std::string active_raw_id = tui_open ? rows.front().id : "";
    size_t alias_num = 1;
    for (const auto& row : rows) {
        if (excluded_external_ids.count(row.id)) continue;
        while (used_ids.count("o" + std::to_string(alias_num))) ++alias_num;
        Session s;
        s.harness = "opencode";
        s.id = "o" + std::to_string(alias_num++);
        s.role = "p";
        // busy > idle alone can be stale: when the opencode process dies
        // mid-turn, the busy timestamp never gets its idle counterpart and the
        // row claims "generating" forever. Only trust it while a TUI actually
        // runs in this directory.
        bool generating = tui_open && row.busy > row.idle;
        s.status = (generating || (!active_raw_id.empty() && row.id == active_raw_id)) ? "active" : "done";
        s.label = row.title;
        s.external_id = row.id;
        out.push_back(std::move(s));
    }
    return out;
}

/// Discover goose sessions for `dir` from goose's sessions.db (since goose
/// 1.10 the session store is a SQLite database, not .jsonl files).
std::vector<Session> discover_goose(const fs::path& dir, const std::set<std::string>& excluded_external_ids,
                                    const std::set<std::string>& used_ids) {
    std::vector<Session> out;
    auto db_path = goose_db_path();
    if (!db_path) return out;
    std::error_code ec;
    if (!fs::is_regular_file(*db_path, ec)) return out;

    sqlite3* db = nullptr;
    if (sqlite3_open_v2(db_path->c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return out;
    }
    sqlite3_busy_timeout(db, 250);

    const char* sql =
        "SELECT id, COALESCE(NULLIF(name, ''), description), COALESCE(working_dir, '') "
        "FROM sessions "
        "WHERE archived_at IS NULL AND session_type = 'user' "
        "ORDER BY updated_at DESC LIMIT 200";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        sqlite3_close(db);
        return out;
    }

    const std::string wanted = normalized_dir(dir);
    struct Row {
        std::string id;
        std::string label;
    };
    std::vector<Row> rows;
    constexpr size_t kMaxSessions = 9;
    while (sqlite3_step(stmt) == SQLITE_ROW && rows.size() < kMaxSessions) {
        const unsigned char* raw_dir = sqlite3_column_text(stmt, 2);
        if (!raw_dir || normalized_dir(reinterpret_cast<const char*>(raw_dir)) != wanted) continue;
        const unsigned char* raw_id = sqlite3_column_text(stmt, 0);
        const unsigned char* raw_label = sqlite3_column_text(stmt, 1);
        Row row;
        row.id = raw_id ? reinterpret_cast<const char*>(raw_id) : "";
        row.label = raw_label ? reinterpret_cast<const char*>(raw_label) : "";
        if (row.id.empty()) continue;
        rows.push_back(std::move(row));
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);

    if (rows.empty()) return out;
    // goose's DB has no busy/idle state, so the newest session counts as active
    // only while a goose process runs in this directory (like the opencode TUI check).
    std::string active_id = goose_process_open_in(dir) ? rows.front().id : "";
    size_t alias_num = 1;
    for (const auto& row : rows) {
        if (excluded_external_ids.count(row.id)) continue;
        while (used_ids.count("gs" + std::to_string(alias_num))) ++alias_num;
        Session s;
        s.harness = "goose";
        s.id = "gs" + std::to_string(alias_num++);
        s.role = "p";
        s.status = (!active_id.empty() && row.id == active_id) ? "active" : "done";
        s.label = row.label;
        s.external_id = row.id;
        out.push_back(std::move(s));
    }
    return out;
}

std::optional<std::string> extract_json_container(const std::string& json, const std::string& key, char open,
                                                  char close) {
    std::string needle = "\"" + key + "\"";
    size_t search = 0;
    while ((search = json.find(needle, search)) != std::string::npos) {
        size_t i = search + needle.size();
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
        if (i >= json.size() || json[i] != ':') {
            search += needle.size();
            continue;
        }
        ++i;
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
        if (i >= json.size() || json[i] != open) {
            search += needle.size();
            continue;
        }
        size_t start = i;
        int depth = 0;
        bool in_string = false, escaped = false;
        for (; i < json.size(); ++i) {
            char c = json[i];
            if (in_string) {
                if (escaped) escaped = false;
                else if (c == '\\') escaped = true;
                else if (c == '"') in_string = false;
                continue;
            }
            if (c == '"') {
                in_string = true;
            } else if (c == open) {
                ++depth;
            } else if (c == close) {
                --depth;
                if (depth == 0) return json.substr(start, i - start + 1);
            }
        }
        return std::nullopt;
    }
    return std::nullopt;
}

std::vector<std::string> json_array_objects(const std::string& array) {
    std::vector<std::string> objects;
    size_t i = 0;
    while (i < array.size()) {
        if (array[i] != '{') {
            ++i;
            continue;
        }
        size_t start = i;
        int depth = 0;
        bool in_string = false, escaped = false;
        for (; i < array.size(); ++i) {
            char c = array[i];
            if (in_string) {
                if (escaped) escaped = false;
                else if (c == '\\') escaped = true;
                else if (c == '"') in_string = false;
                continue;
            }
            if (c == '"') in_string = true;
            else if (c == '{') ++depth;
            else if (c == '}') {
                --depth;
                if (depth == 0) {
                    objects.push_back(array.substr(start, i - start + 1));
                    ++i;
                    break;
                }
            }
        }
    }
    return objects;
}

std::string herdr_harness(const std::string& agent) {
    if (agent == "claude-code" || agent == "claude") return "claude";
    if (agent == "grok") return "grok";
    if (agent == "pi") return "pi";
    if (agent == "codex") return "codex";
    return "";
}

std::string herdr_prefix(const std::string& harness) {
    if (const auto* info = harness_info(harness)) return info->prefix;
    return "s";
}

/// Discover live agent sessions from herdr terminals whose foreground process works in `dir`.
/// opencode and goose are intentionally absent: they come from their own session
/// databases, so mapping their herdr terminals would duplicate those entries.
std::vector<Session> discover_herdr(const fs::path& dir,
                                    const std::set<std::pair<std::string, std::string>>& existing_ids,
                                    const std::set<std::string>& excluded_terminals) {
    std::vector<Session> out;
    if (const char* env = std::getenv("HB_HERDR_DISCOVERY"); env) {
        std::string v = trim(env);
        if (v.empty() || v == "0" || v == "off" || v == "none" || v == "false") return out;
    }
    const std::string wanted = normalized_dir(dir);
    const std::string hc = resolve_executable("herdr-core");
    if (hc.find('/') == std::string::npos) return out;
    ProcessResult ls = capture_process({hc, "ls", "--json"});
    if (!ls.ok || ls.out.empty()) return out;
    auto terminals = extract_json_container(ls.out, "terminals", '[', ']');
    if (!terminals) return out;

    struct Entry {
        std::string address;
        std::string harness;
        std::string status;
        std::string label;
    };
    std::vector<Entry> entries;
    for (const auto& object : json_array_objects(*terminals)) {
        auto address = json_string_field(object, "address");
        auto agent = json_string_field(object, "agent");
        auto state = json_string_field(object, "state");
        if (!address || !agent || !state) continue;
        if (*state != "live" || address->empty() || excluded_terminals.count(*address)) continue;
        std::string harness = herdr_harness(*agent);
        if (harness.empty()) continue;  // opencode/goose come from their own DBs; shells are ignored

        ProcessResult detail = capture_process({hc, "get", *address, "--json"});
        if (!detail.ok || detail.out.empty()) continue;
        std::string effective_cwd;
        if (auto fg = extract_json_container(detail.out, "foreground", '{', '}')) {
            effective_cwd = json_string_field(*fg, "cwd").value_or("");
        }
        if (effective_cwd.empty()) effective_cwd = json_string_field(detail.out, "cwd").value_or("");
        if (effective_cwd.empty() || normalized_dir(effective_cwd) != wanted) continue;

        std::string status_state;
        if (auto st = extract_json_container(detail.out, "status", '{', '}')) {
            status_state = json_string_field(*st, "state").value_or("");
        }
        if (status_state.empty()) status_state = json_string_field(object, "status").value_or("idle");
        std::string label = json_string_field(detail.out, "title").value_or("");
        if (label.empty()) label = json_string_field(object, "name").value_or("");
        Entry e;
        e.address = *address;
        e.harness = harness;
        e.status = (status_state == "done" || status_state == "error") ? "done" : "active";
        e.label = label;
        entries.push_back(std::move(e));
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.harness != b.harness) return a.harness < b.harness;
        return a.address < b.address;
    });

    auto used = existing_ids;
    for (const auto& e : entries) {
        const std::string prefix = herdr_prefix(e.harness);
        size_t number = 1;
        while (used.count({e.harness, prefix + std::to_string(number)})) ++number;
        Session s;
        s.harness = e.harness;
        s.id = prefix + std::to_string(number);
        s.role = "p";
        s.status = e.status;
        s.label = e.label;
        s.terminal = e.address;
        used.insert({s.harness, s.id});
        out.push_back(std::move(s));
    }
    return out;
}

}  // namespace

std::vector<Session> load_sessions(const StatePaths& paths, const fs::path& dir) {
    std::vector<Session> sessions;
    std::error_code ec;
    if (fs::is_directory(paths.sessions, ec)) {
        std::vector<fs::path> files;
        for (const auto& entry : fs::directory_iterator(paths.sessions, ec)) {
            if (ec) break;
            if (!entry.is_regular_file(ec)) continue;
            if (entry.path().extension() != ".session") continue;
            files.push_back(entry.path());
        }
        std::sort(files.begin(), files.end());

        std::map<std::pair<std::string, std::string>, size_t> index;
        for (const auto& file : files) {
            Session s;
            if (!read_session_file(file, s)) continue;
            auto key = std::make_pair(s.harness, s.id);
            auto it = index.find(key);
            if (it != index.end()) {
                sessions[it->second] = std::move(s);
            } else {
                index[key] = sessions.size();
                sessions.push_back(std::move(s));
            }
        }
    }

    // Auto-discover opencode sessions for this directory unless disabled/overridden.
    std::set<std::string> excluded_external_ids;
    std::set<std::string> used_opencode_ids;
    for (const auto& s : sessions) {
        if (s.harness != "opencode") continue;
        used_opencode_ids.insert(s.id);
        if (!s.external_id.empty()) excluded_external_ids.insert(s.external_id);
    }
    for (auto& s : discover_opencode(dir, excluded_external_ids, used_opencode_ids)) {
        auto same = std::find_if(sessions.begin(), sessions.end(), [&](const Session& existing) {
            return existing.harness == s.harness && existing.id == s.id;
        });
        if (same == sessions.end()) sessions.push_back(std::move(s));
    }

    // Auto-discover goose sessions for this directory unless disabled/overridden.
    std::set<std::string> excluded_goose_ids;
    std::set<std::string> used_goose_ids;
    for (const auto& s : sessions) {
        if (s.harness != "goose") continue;
        used_goose_ids.insert(s.id);
        if (!s.external_id.empty()) excluded_goose_ids.insert(s.external_id);
    }
    for (auto& s : discover_goose(dir, excluded_goose_ids, used_goose_ids)) {
        auto same = std::find_if(sessions.begin(), sessions.end(), [&](const Session& existing) {
            return existing.harness == s.harness && existing.id == s.id;
        });
        if (same == sessions.end()) sessions.push_back(std::move(s));
    }

    std::set<std::pair<std::string, std::string>> existing_ids;
    std::set<std::string> excluded_terminals;
    for (const auto& s : sessions) {
        existing_ids.insert({s.harness, s.id});
        if (!s.terminal.empty()) excluded_terminals.insert(s.terminal);
    }
    for (auto& s : discover_herdr(dir, existing_ids, excluded_terminals)) {
        auto same = std::find_if(sessions.begin(), sessions.end(), [&](const Session& existing) {
            return existing.harness == s.harness && existing.id == s.id;
        });
        if (same == sessions.end()) sessions.push_back(std::move(s));
    }

    std::sort(sessions.begin(), sessions.end(), [](const Session& a, const Session& b) {
        int ra = harness_rank(a.harness), rb = harness_rank(b.harness);
        if (ra != rb) return ra < rb;
        if (a.harness != b.harness) return a.harness < b.harness;
        return natural_less(a.id, b.id);
    });
    return sessions;
}

namespace {

std::string one_line(std::string value) {
    for (char& c : value) {
        if (c == '\n' || c == '\r') c = ' ';
    }
    return value;
}

void write_registry_file_atomic(const fs::path& file, const Session& s) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path tmp = file;
    tmp += ".tmp." + std::to_string(::getpid());
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) throw std::runtime_error("cannot write session file " + tmp.string());
        out << "harness=" << one_line(s.harness) << '\n'
            << "id=" << one_line(s.id) << '\n'
            << "role=" << one_line(s.role.empty() ? "p" : s.role) << '\n'
            << "status=" << one_line(s.status) << '\n'
            << "label=" << one_line(s.label) << '\n';
        if (!s.external_id.empty()) out << "external_id=" << one_line(s.external_id) << '\n';
        if (!s.planner_model.empty()) out << "planner_model=" << one_line(s.planner_model) << '\n';
        if (!s.builder_model.empty()) out << "builder_model=" << one_line(s.builder_model) << '\n';
        if (!s.terminal.empty()) out << "terminal=" << one_line(s.terminal) << '\n';
        if (!out) throw std::runtime_error("failed writing session file " + tmp.string());
    }
    fs::rename(tmp, file, ec);
    if (ec) {
        fs::remove(tmp, ec);
        throw std::runtime_error("cannot replace session file " + file.string());
    }
}

}  // namespace

void save_session(const StatePaths& paths, const Session& session) {
    fs::path file = paths.sessions / (sanitize_component(session.harness) + "-" +
                                      sanitize_component(session.id) + ".session");
    write_registry_file_atomic(file, session);
}

void finish_session(const StatePaths& paths, const std::string& harness, const std::string& id) {
    std::error_code ec;
    if (!fs::is_directory(paths.sessions, ec)) return;
    for (const auto& entry : fs::directory_iterator(paths.sessions, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        if (entry.path().extension() != ".session") continue;
        Session s;
        if (!read_session_file(entry.path(), s)) continue;
        if (s.harness != harness || s.id != id) continue;
        s.status = "done";
        write_registry_file_atomic(entry.path(), s);
        return;
    }
}

bool quit_session(const StatePaths& paths, const Session& session, std::string& error) {
    if (session.terminal.empty()) {
        error = "session '" + session.id + "' has no managed terminal to quit (quit it in " +
                session.harness + " directly)";
        return false;
    }
    const std::string hc = resolve_executable("herdr-core");
    if (hc.find('/') == std::string::npos) {
        error = "herdr-core not found on PATH";
        return false;
    }
    ProcessResult res = capture_process({hc, "kill", "--json", session.terminal});
    if (!res.ok) {
        error = "herdr-core kill failed for terminal " + session.terminal;
        if (!res.out.empty()) error += ": " + res.out;
        return false;
    }
    finish_session(paths, session.harness, session.id);
    return true;
}

bool opencode_create_session(const std::string& title, const fs::path& dir, std::string& id_out, std::string& error) {
    OpencodeService svc;
    std::string svc_error;
    if (!load_opencode_service(svc, svc_error)) {
        error = svc_error.empty() ? "opencode service is not running (missing service.json)" : svc_error;
        return false;
    }
    std::string body = "{\"title\":\"" + json_escape(title) + "\",\"location\":{\"directory\":\"" +
                       json_escape(normalized_dir(dir)) + "\"}}";
    std::string response;
    if (!opencode_http_post(svc, "/api/session", body, response, error)) return false;
    auto id = json_string_field(response, "id");
    if (!id || id->empty()) {
        error = "opencode create-session response is missing an id";
        return false;
    }
    id_out = *id;
    return true;
}

bool opencode_switch_role(const Session& session, const std::string& role, std::string& error) {
    OpencodeService svc;
    std::string svc_error;
    if (!load_opencode_service(svc, svc_error)) {
        error = svc_error.empty() ? "opencode service is not running (missing service.json)" : svc_error;
        return false;
    }
    std::string real_id = session.external_id.empty() ? session.id : session.external_id;
    std::string base = "/api/session/" + percent_encode_path(real_id);
    bool builder = role == "b" || role == "build" || role == "builder";
    std::string agent = builder ? "build" : "plan";
    std::string response;
    if (!opencode_http_post(svc, base + "/agent", "{\"agent\":\"" + agent + "\"}", response, error)) return false;

    std::string model = builder ? session.builder_model : session.planner_model;
    if (model.empty()) return true;
    std::string variant;
    if (auto hash = model.find('#'); hash != std::string::npos) {
        variant = model.substr(hash + 1);
        model = model.substr(0, hash);
    }
    auto slash = model.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 >= model.size()) {
        error = "model '" + model + "' must be provider/model";
        return false;
    }
    std::string provider = model.substr(0, slash);
    std::string model_id = model.substr(slash + 1);
    std::string body = "{\"model\":{\"providerID\":\"" + json_escape(provider) + "\",\"id\":\"" +
                       json_escape(model_id) + "\"";
    if (!variant.empty()) body += ",\"variant\":\"" + json_escape(variant) + "\"";
    body += "}}";
    return opencode_http_post(svc, base + "/model", body, response, error);
}

std::optional<Session> find_session_by_id(const std::vector<Session>& sessions, const std::string& id) {
    std::optional<Session> found;
    for (const auto& s : sessions) {
        if (s.id != id) continue;
        if (found) throw std::invalid_argument("session id '" + id + "' is ambiguous across harnesses");
        found = s;
    }
    return found;
}

std::pair<std::string, std::string> parse_target(const std::string& target) {
    if (target.empty()) {
        throw std::invalid_argument("target must be <session>[.<role>], for example o1 or o1.p");
    }
    auto dot = target.rfind('.');
    if (dot == std::string::npos) {
        return {target, "b"};  // bare session target defaults to its builder role
    }
    if (dot == 0 || dot + 1 >= target.size()) {
        throw std::invalid_argument("target must be <session>[.<role>], for example o1 or o1.p");
    }
    std::string id = target.substr(0, dot);
    std::string role = target.substr(dot + 1);
    if (role.find('.') != std::string::npos)
        throw std::invalid_argument("target must be <session>[.<role>], for example o1 or o1.p");
    return {id, role};
}

namespace {

// Single source of truth for harness metadata. Adding a harness means adding
// one row here (plus launch/resume wiring in start.cpp and discovery if it
// has a native session store).
constexpr HarnessInfo kHarnesses[] = {
    // name,        alias, prefix, abbr, rank, sgr,                    resumable
    {"opencode", "oc", "o", "oc", 0, "38;2;122;162;247", true},
    {"pi", "", "p", "pi", 1, "38;2;187;154;247", true},
    {"claude", "cl", "c", "cl", 2, "38;2;255;158;100", true},
    {"codex", "cx", "x", "cx", 3, "38;2;158;206;106", true},
    {"grok", "gk", "g", "gk", 4, "38;2;125;207;255", true},
    {"goose", "gs", "gs", "go", 5, "38;2;224;175;104", true},
};

}  // namespace

const HarnessInfo* harness_info(const std::string& name) {
    for (const auto& info : kHarnesses) {
        if (name == info.name) return &info;
    }
    return nullptr;
}

std::optional<std::string> canonical_harness_token(const std::string& token) {
    for (const auto& info : kHarnesses) {
        if (token == info.name) return std::string(info.name);
        if (info.alias[0] != '\0' && token == info.alias) return std::string(info.name);
    }
    return std::nullopt;
}

std::optional<std::string> json_string_field(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return std::nullopt;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return std::nullopt;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (pos >= json.size() || json[pos] != '"') return std::nullopt;
    ++pos;
    std::string out;
    while (pos < json.size()) {
        char c = json[pos++];
        if (c == '"') return out;
        if (c == '\\' && pos < json.size()) {
            char e = json[pos++];
            switch (e) {
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                default: out += e; break;
            }
        } else {
            out += c;
        }
    }
    return std::nullopt;
}

int harness_rank(const std::string& name) {
    if (const auto* info = harness_info(name)) return info->rank;
    return 10;
}

std::string harness_abbr(const std::string& name) {
    if (const auto* info = harness_info(name)) return info->abbr;
    if (name.size() <= 2) return name;
    return name.substr(0, 2);
}

std::string harness_sgr(const std::string& name) {
    if (const auto* info = harness_info(name)) return info->sgr;
    return "38;2;200;211;245";
}

std::string deliver(const StatePaths& paths, const Session& session, const std::string& target,
                    const std::string& kind, const std::string& value) {
    std::error_code ec;
    fs::create_directories(paths.inbox, ec);
    if (ec) throw std::runtime_error("cannot create inbox directory " + paths.inbox.string() + ": " + ec.message());

    std::string transport = "inbox";
    if (session.harness == "opencode" && !session.external_id.empty()) {
        auto svc_path = opencode_service_path();
        std::error_code sec;
        if (svc_path && fs::is_regular_file(*svc_path, sec)) {
            std::string err;
            if (!session.planner_model.empty() || !session.builder_model.empty()) {
                std::string role = "p";
                try {
                    role = parse_target(target).second;
                } catch (const std::exception&) {
                }
                if (!opencode_switch_role(session, role, err)) {
                    throw std::runtime_error(err.empty() ? "opencode role switch failed" : err);
                }
            }
            if (!opencode_api_deliver(session, kind, value, err)) {
                throw std::runtime_error(err.empty() ? "opencode delivery failed" : err);
            }
            transport = "opencode-api";
        } else if (!session.terminal.empty()) {
            std::string hc = resolve_executable("herdr-core");
            auto res = capture_process({hc, "send", "--json", session.terminal, value}, {"HC_TERMINAL_ID"});
            if (!res.ok) {
                throw std::runtime_error("herdr-core send failed for terminal " + session.terminal);
            }
            transport = "herdr-send";
        }
    } else if (!session.terminal.empty()) {
        std::string hc = resolve_executable("herdr-core");
        if (kind == "file") {
            std::error_code fec;
            fs::path abs = fs::weakly_canonical(fs::absolute(value, fec), fec);
            if (fec) abs = fs::absolute(value).lexically_normal();
            auto put = capture_process({hc, "put", "--json", session.terminal, abs.string()});
            if (!put.ok) {
                throw std::runtime_error("herdr-core put failed for terminal " + session.terminal);
            }
            auto landed = json_string_field(put.out, "path");
            std::string text = "File: " + (landed && !landed->empty() ? *landed : value);
            auto send = capture_process({hc, "send", "--json", session.terminal, text}, {"HC_TERMINAL_ID"});
            if (!send.ok) {
                throw std::runtime_error("herdr-core send failed for terminal " + session.terminal);
            }
            transport = "herdr-put";
        } else {
            auto send = capture_process({hc, "send", "--json", session.terminal, value}, {"HC_TERMINAL_ID"});
            if (!send.ok) {
                throw std::runtime_error("herdr-core send failed for terminal " + session.terminal);
            }
            transport = "herdr-send";
        }
    }

    std::time_t now = std::time(nullptr);
    std::tm utc{};
    gmtime_r(&now, &utc);
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%SZ", &utc);

    std::error_code cwd_ec;
    std::string cwd = fs::current_path(cwd_ec).string();

    fs::path file = paths.inbox / (sanitize_component(session.harness) + "-" + sanitize_component(session.id) + ".jsonl");
    std::ofstream out(file, std::ios::app);
    if (!out) throw std::runtime_error("cannot write inbox file " + file.string());
    out << "{\"ts\":\"" << stamp << "\""
        << ",\"target\":\"" << json_escape(target) << "\""
        << ",\"harness\":\"" << json_escape(session.harness) << "\""
        << ",\"session\":\"" << json_escape(session.id) << "\""
        << ",\"role\":\"" << json_escape(session.role) << "\""
        << ",\"kind\":\"" << json_escape(kind) << "\""
        << ",\"value\":\"" << json_escape(value) << "\""
        << ",\"external_id\":\"" << json_escape(session.external_id.empty() ? session.id : session.external_id) << "\""
        << ",\"transport\":\"" << transport << "\""
        << ",\"cwd\":\"" << json_escape(cwd) << "\"}\n";
    if (!out) throw std::runtime_error("failed writing inbox file " + file.string());

    return transport;
}

}  // namespace hb
