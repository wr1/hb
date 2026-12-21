#!/usr/bin/env bash
set -euo pipefail

BIN=${BIN:-build/hb}
if [[ "$BIN" != /* ]]; then BIN="$(pwd)/$BIN"; fi
if [[ ! -x "$BIN" ]]; then echo "missing binary: $BIN" >&2; exit 1; fi
repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

tmp=$(mktemp -d)
unset COLUMNS
api_pid=""
start_api_pid=""
cleanup() {
  [ -n "$api_pid" ] && kill "$api_pid" 2>/dev/null || true
  [ -n "$start_api_pid" ] && kill "$start_api_pid" 2>/dev/null || true
  [ -n "${fake_tui_pid:-}" ] && kill "$fake_tui_pid" 2>/dev/null || true
  rm -rf "$tmp"
}
trap cleanup EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }

export HB_STATE_DIR="$tmp/state"
export HB_OPENCODE_DB="none"
export HB_OPENCODE_SERVICE_JSON="none"
export HB_GOOSE_DB="none"
: > "$tmp/config.toml"
export HB_CONFIG="$tmp/config.toml"
export HB_HERDR_DISCOVERY=none
mkdir -p "$HB_STATE_DIR/sessions"
cat > "$HB_STATE_DIR/sessions/opencode-o1.session" <<'EOF'
harness=opencode
id=o1
role=p
status=active
label=planner
EOF
cat > "$HB_STATE_DIR/sessions/opencode-o2.session" <<'EOF'
harness=opencode
id=o2
status=done
EOF
cat > "$HB_STATE_DIR/sessions/pi-p1.session" <<'EOF'
harness=pi
id=p1
role=p
status=active
EOF
cat > "$HB_STATE_DIR/sessions/claude-c1.session" <<'EOF'
harness=claude
id=c1
status=done
EOF

# --- repo with upstream, 2 ahead, 1 behind, 1 dirty file
git init -q --bare "$tmp/origin.git"
git init -q -b feat/status-bar "$tmp/repo"
cd "$tmp/repo"
git config user.email test@example.com
git config user.name Test
echo one > a.txt
git add a.txt
git commit -qm one
git remote add origin "$tmp/origin.git"
git push -q -u origin feat/status-bar
echo two >> a.txt && git add a.txt && git commit -qm two
echo three >> a.txt && git add a.txt && git commit -qm three
git clone -q -b feat/status-bar "$tmp/origin.git" "$tmp/other"
(
  cd "$tmp/other"
  git config user.email test@example.com
  git config user.name Test
  echo remote > remote.txt
  git add remote.txt
  git commit -qm remote
  git push -q origin feat/status-bar
)
git fetch -q
echo dirty > dirty.txt

out=$("$BIN" bar --dir "$tmp/repo" --no-color)
echo "bar: $out"
# done sessions (o2, c1) do not render in the bar — only active ones do
[[ "$out" == *" | feat/status-bar | ● 1 ↑2 ↓1 | opencode / ● o1.p | pi / ● p1.p"* ]] &&
  [[ "$out" != *"✓ o2"* && "$out" != *"claude /"* ]] ||
  fail "unexpected bar output: $out"

# detached HEAD uses short hash
git checkout -q --detach
short=$(git rev-parse --short HEAD)
det=$("$BIN" bar --dir "$tmp/repo" --no-color)
[[ "$det" == *"| @$short |"* ]] || fail "detached branch missing: $det"
git checkout -q feat/status-bar

# clean + synced
git init -q -b main "$tmp/clean"
cd "$tmp/clean"
git config user.email test@example.com
git config user.name Test
echo ok > ok.txt && git add ok.txt && git commit -qm ok
clean=$("$BIN" bar --dir "$tmp/clean" --no-color)
echo "clean: $clean"
[[ "$clean" == *"| main | ✓ clean | opencode"* ]] || fail "unexpected clean bar: $clean"

# non-repo directory
mkdir -p "$tmp/plain"
plain=$("$BIN" bar --dir "$tmp/plain" --no-color)
[[ "$plain" == *"/plain | no git | opencode"* ]] || fail "unexpected non-repo bar: $plain"

# empty registry
empty=$(HB_STATE_DIR="$tmp/empty-state" "$BIN" bar --dir "$tmp/plain" --no-color)
[[ "$empty" == *"| no sessions"* ]] || fail "unexpected empty-session bar: $empty"

# --- opencode auto-discovery from a sqlite db
mkdir -p "$tmp/opencode-repo" "$tmp/opencode-other"
python3 - "$tmp/opencode.db" "$tmp/opencode-repo" "$tmp/opencode-other" <<'PY'
import sqlite3, sys, time
db, repo, other = sys.argv[1], sys.argv[2], sys.argv[3]
con = sqlite3.connect(db)
con.execute("""CREATE TABLE session_v2 (
  id TEXT PRIMARY KEY, project_id TEXT, parent_id TEXT, slug TEXT, directory TEXT,
  title TEXT, time_created INTEGER, time_updated INTEGER, time_idle INTEGER,
  time_busy INTEGER, time_archived INTEGER)""")
now = int(time.time() * 1000)
rows = [
  ("ses_new", None, repo, "New session", now-2000, now-1000, now-1200, now-1000, None),
  ("ses_old", None, repo, "Old session", now-9000, now-8000, now-8000, now-8000, None),
  ("ses_child", "ses_new", repo, "Subagent", now-500, now-400, now-500, now-400, None),
  ("ses_elsewhere", None, other, "Other dir", now-500, now-400, now-500, now-400, None),
]
con.executemany("INSERT INTO session_v2 VALUES (?,?,?,?,?,?,?,?,?,?,?)",
                [(r[0], "p", r[1], "slug", r[2], r[3], r[4], r[5], r[6], r[7], r[8]) for r in rows])
con.commit()
PY
# Phase 1: no opencode TUI runs. ses_new's busy > idle record is stale (the
# harness died mid-turn and never wrote an idle timestamp), so nothing in this
# directory may render as active.
opencode_bar=$(HB_STATE_DIR="$tmp/empty-state" HB_OPENCODE_DB="$tmp/opencode.db" "$BIN" bar --dir "$tmp/opencode-repo" --no-color)
echo "opencode stale: $opencode_bar"
[[ "$opencode_bar" == *"no sessions"* ]] ||
  fail "stale busy record should not stay active in bar: $opencode_bar"

# Phase 2: an opencode process with cwd == repo makes the newest session active.
(
  cd "$tmp/opencode-repo"
  exec -a opencode sleep 60
) &
fake_tui_pid=$!
sleep 0.3
opencode_bar=$(HB_STATE_DIR="$tmp/empty-state" HB_OPENCODE_DB="$tmp/opencode.db" "$BIN" bar --dir "$tmp/opencode-repo" --no-color)
echo "opencode live: $opencode_bar"
[[ "$opencode_bar" == *"| no git | opencode / ● o1.p"* && "$opencode_bar" != *"✓ o2"* ]] ||
  fail "unexpected opencode discovery bar: $opencode_bar"
kill "$fake_tui_pid" 2>/dev/null || true
wait "$fake_tui_pid" 2>/dev/null || true
fake_tui_pid=""
opencode_sessions=$(cd "$tmp/opencode-repo" && HB_STATE_DIR="$tmp/empty-state" HB_OPENCODE_DB="$tmp/opencode.db" "$BIN" sessions)
[[ "$opencode_sessions" == *"New session"* && "$opencode_sessions" == *"o1"* ]] ||
  fail "opencode sessions listing wrong: $opencode_sessions"
(
  cd "$tmp/opencode-repo"
  out=$(HB_STATE_DIR="$tmp/empty-state" HB_OPENCODE_DB="$tmp/opencode.db" "$BIN" o1.p msg "hello opencode")
  [[ "$out" == *"queued → opencode o1.p"* ]] || fail "opencode target delivery failed: $out"
  [[ "$out" == *"no live transport"* ]] || fail "missing inbox hint: $out"
)
grep -q '"external_id":"ses_new"' "$tmp/empty-state/inbox/opencode-o1.jsonl" ||
  fail "opencode delivery did not record external id"

# --- goose auto-discovery from its sessions.db
mkdir -p "$tmp/goose-repo" "$tmp/goose-other"
python3 - "$tmp/goose.db" "$tmp/goose-repo" "$tmp/goose-other" <<'PY'
import sqlite3, sys
db, repo, other = sys.argv[1], sys.argv[2], sys.argv[3]
con = sqlite3.connect(db)
con.execute("""CREATE TABLE sessions (
  id TEXT PRIMARY KEY, name TEXT NOT NULL DEFAULT '', description TEXT NOT NULL DEFAULT '',
  session_type TEXT NOT NULL DEFAULT 'user', working_dir TEXT NOT NULL,
  created_at TIMESTAMP, updated_at TIMESTAMP, archived_at TIMESTAMP)""")
rows = [
  ("20260101_1", "Goose fresh", "", "user", repo, "2026-01-01 10:00:00", "2026-01-03 10:00:00", None),
  ("20260101_2", "", "Fallback description", "user", repo, "2026-01-01 09:00:00", "2026-01-02 09:00:00", None),
  ("20260101_3", "Archived", "", "user", repo, "2026-01-01 08:00:00", "2026-01-04 08:00:00", "2026-01-04 09:00:00"),
  ("20260101_4", "Elsewhere", "", "user", other, "2026-01-01 07:00:00", "2026-01-05 07:00:00", None),
  ("20260101_5", "Scheduled run", "", "schedule", repo, "2026-01-01 06:00:00", "2026-01-06 06:00:00", None),
]
con.executemany("INSERT INTO sessions VALUES (?,?,?,?,?,?,?,?)", rows)
con.commit()
PY
goose_env=(HB_STATE_DIR="$tmp/empty-state" HB_GOOSE_DB="$tmp/goose.db" HB_OPENCODE_DB=none)
goose_bar=$(env "${goose_env[@]}" "$BIN" bar --dir "$tmp/goose-repo" --no-color)
echo "goose: $goose_bar"
# both discovered goose sessions are done (no goose process runs), so the bar
# hides them entirely
[[ "$goose_bar" == *"no sessions"* ]] || fail "goose done sessions should not render in bar: $goose_bar"
goose_sessions=$(cd "$tmp/goose-repo" && env "${goose_env[@]}" "$BIN" sessions)
[[ "$goose_sessions" == *"Goose fresh"* && "$goose_sessions" == *"Fallback description"* ]] ||
  fail "goose sessions listing wrong: $goose_sessions"
[[ "$goose_sessions" != *"Archived"* && "$goose_sessions" != *"Elsewhere"* && "$goose_sessions" != *"Scheduled"* ]] ||
  fail "goose discovery included unwanted sessions: $goose_sessions"
out=$(cd "$tmp/goose-repo" && env "${goose_env[@]}" "$BIN" gs1.p msg "hello goose")
[[ "$out" == *"queued → goose gs1.p"* ]] || fail "goose delivery failed: $out"
grep -q '"external_id":"20260101_1"' "$tmp/empty-state/inbox/goose-gs1.jsonl" ||
  fail "goose delivery did not record external id"
# the newest session turns active while a goose process runs in the directory
(
  cd "$tmp/goose-repo"
  exec -a goose sleep 30
) &
fake_goose_pid=$!
sleep 0.3
goose_bar_active=$(env "${goose_env[@]}" "$BIN" bar --dir "$tmp/goose-repo" --no-color)
kill "$fake_goose_pid" 2>/dev/null || true
wait "$fake_goose_pid" 2>/dev/null || true
[[ "$goose_bar_active" == *"goose / ● gs1.p"* ]] || fail "goose active state wrong: $goose_bar_active"

# --- real opencode API prompt delivery (against a fake HTTP service)
cat > "$tmp/fake_api.py" <<'PY'
import base64, http.server, json, sys
out_path, port_file = sys.argv[1], sys.argv[2]
kept = []
class H(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        n = int(self.headers.get('Content-Length', '0'))
        body = json.loads(self.rfile.read(n).decode())
        kept.append({
            'path': self.path,
            'auth': self.headers.get('Authorization'),
            'body': body,
        })
        open(out_path, 'w').write(json.dumps(kept))
        resp = b'{"data":{"id":"msg_test"}}'
        self.send_response(200)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(resp)))
        self.end_headers()
        self.wfile.write(resp)
    def log_message(self, *a):
        pass
srv = http.server.HTTPServer(('127.0.0.1', 0), H)
open(port_file, 'w').write(str(srv.server_address[1]))
for _ in range(2):
    srv.handle_request()
PY
python3 "$tmp/fake_api.py" "$tmp/api_req.json" "$tmp/api_port" &
api_pid=$!
for _ in $(seq 1 200); do [ -s "$tmp/api_port" ] && break; sleep 0.02; done
api_port=$(cat "$tmp/api_port")
cat > "$tmp/service.json" <<EOF
{"url":"http://127.0.0.1:$api_port","password":"secret"}
EOF
(
  cd "$tmp/opencode-repo"
  echo touched > touched.txt
  out=$(HB_STATE_DIR="$tmp/empty-state" HB_OPENCODE_DB="$tmp/opencode.db" \
        HB_OPENCODE_SERVICE_JSON="$tmp/service.json" "$BIN" o1.p msg "fake api hello")
  [[ "$out" == *'delivered → opencode o1.p · "fake api hello"' ]] ||
    fail "opencode api msg confirmation wrong: $out"
  out=$(HB_STATE_DIR="$tmp/empty-state" HB_OPENCODE_DB="$tmp/opencode.db" \
        HB_OPENCODE_SERVICE_JSON="$tmp/service.json" "$BIN" o1.p file touched.txt)
  [[ "$out" == *"sent → opencode o1.p · touched.txt" ]] ||
    fail "opencode api file confirmation wrong: $out"
)
wait "$api_pid" || true
python3 - "$tmp/api_req.json" "$tmp/opencode-repo/touched.txt" <<'PY'
import base64, json, sys
reqs = json.load(open(sys.argv[1]))
assert len(reqs) == 2, reqs
a, b = reqs
assert a['path'] == '/api/session/ses_new/prompt', a
assert a['auth'] == 'Basic ' + base64.b64encode(b'opencode:secret').decode(), a
assert a['body']['text'] == 'fake api hello', a
assert a['body']['delivery'] == 'queue', a
assert 'files' not in a['body'], a
assert b['body']['text'] == 'touched.txt', b
assert b['body']['files'][0]['name'] == 'touched.txt', b
assert b['body']['files'][0]['uri'].startswith('file:///'), b
assert b['body']['files'][0]['uri'].endswith('/touched.txt'), b
PY
grep -q '"transport":"opencode-api"' "$tmp/empty-state/inbox/opencode-o1.jsonl" ||
  fail "opencode api transport not recorded"

# --- delivery
cd "$tmp/repo"
out=$("$BIN" o1.p file a.txt)
echo "file: $out"
[[ "$out" == *"queued → opencode o1.p · a.txt · inbox"* ]] || fail "unexpected file confirmation: $out"
inbox="$HB_STATE_DIR/inbox/opencode-o1.jsonl"
[[ -f "$inbox" ]] || fail "inbox missing: $inbox"
grep -q '"kind":"file"' "$inbox" || fail "inbox missing kind"
grep -q '"value":"a.txt"' "$inbox" || fail "inbox missing value"

out=$("$BIN" o1.p msg "check the spacing")
echo "msg: $out"
[[ "$out" == *'queued → opencode o1.p · "check the spacing" · inbox'* ]] || fail "unexpected msg confirmation: $out"
grep -q '"kind":"msg"' "$inbox" || fail "inbox missing msg"
grep -q '"value":"check the spacing"' "$inbox" || fail "inbox missing message"

# explicit send works too
"$BIN" send o1.p msg "explicit" >/dev/null

# unknown session
if "$BIN" zz.p msg hi >"$tmp/o" 2>"$tmp/e"; then fail "unknown session should fail"; fi
grep -q "no session 'zz'" "$tmp/e" || fail "bad unknown-session error: $(cat "$tmp/e")"

# wrong role
if "$BIN" o1.q msg hi >"$tmp/o" 2>"$tmp/e"; then fail "wrong role should fail"; fi
grep -q "not 'q'" "$tmp/e" || fail "bad role error: $(cat "$tmp/e")"

# missing role suffix is accepted: bare o1 == o1.b (builder)
out=$("$BIN" o1 msg "bare target")
[[ "$out" == *'queued → opencode o1 · "bare target" · inbox'* ]] || fail "bare target msg failed: $out"
grep -q '"value":"bare target"' "$inbox" || fail "bare target delivery missing"
out=$("$BIN" o1 file a.txt)
[[ "$out" == *"queued → opencode o1 · a.txt · inbox"* ]] || fail "bare target file failed: $out"
if "$BIN" o1. msg hi >"$tmp/o" 2>"$tmp/e"; then fail "trailing-dot target should fail"; fi

# missing file
if "$BIN" o1.p file does-not-exist.txt >"$tmp/o" 2>"$tmp/e"; then fail "missing file should fail"; fi
grep -q "file not found" "$tmp/e" || fail "bad missing-file error: $(cat "$tmp/e")"

# --- starting sessions: model shorthand + dry-run for every harness
start_dry_env=(HB_STATE_DIR="$tmp/dry-state" HB_OPENCODE_DB=none HB_OPENCODE_SERVICE_JSON=none)
dry=$(env "${start_dry_env[@]}" "$BIN" opencode p=opencode-go/glm-5.4 b=opencode-go/claude-sonnet-5 --dry-run)
echo "dry oc: $dry"
[[ "$dry" == *"session: opencode o1"* ]] || fail "dry opencode alias wrong: $dry"
[[ "$dry" == *"OPENCODE_CONFIG_CONTENT="* ]] || fail "dry opencode missing config env: $dry"
[[ "$dry" == *'"plan":{"model":"opencode-go/glm-5.4"}'* ]] || fail "dry opencode missing planner config: $dry"
[[ "$dry" == *'"build":{"model":"opencode-go/claude-sonnet-5"}'* ]] || fail "dry opencode missing builder config: $dry"
[[ "$dry" == *"--session"* && "$dry" == *"ses_<new>"* ]] || fail "dry opencode missing session flag: $dry"
dry2=$(env "${start_dry_env[@]}" "$BIN" oc opencode-go/glm-5.4 opencode-go/claude-sonnet-5 --dry-run --name named)
[[ "$dry2" == *"session: opencode o1"* && "$dry2" == *"name: named"* ]] || fail "oc positional shorthand wrong: $dry2"
dry3=$(env "${start_dry_env[@]}" "$BIN" pi p=flash/qwen3.8 b=qwen4/qwen4-35b --dry-run)
[[ "$dry3" == *"session: pi p1"* && "$dry3" == *"--model qwen4/qwen4-35b"* &&
   "$dry3" == *"--models flash/qwen3.8,qwen4/qwen4-35b"* ]] || fail "pi dry-run wrong: $dry3"
dry4=$(env "${start_dry_env[@]}" "$BIN" grok grok-4.6 grok-4.7 --dry-run)
[[ "$dry4" == *"session: grok g1"* && "$dry4" == *"--model grok-4.7"* ]] || fail "grok dry-run wrong: $dry4"
dry5=$(env "${start_dry_env[@]}" "$BIN" claude opus sonnet --dry-run --name cl-test)
[[ "$dry5" == *"session: claude c1"* && "$dry5" == *"--model sonnet"* && "$dry5" == *"--name cl-test"* ]] ||
  fail "claude dry-run wrong: $dry5"
dry6=$(env "${start_dry_env[@]}" "$BIN" cx gpt-planner gpt-builder --dry-run)
[[ "$dry6" == *"session: codex x1"* && "$dry6" == *"-m gpt-builder"* ]] || fail "codex dry-run wrong: $dry6"
dry7=$(env "${start_dry_env[@]}" "$BIN" goose qwen4/qwen4-35b-a3b --dry-run)
[[ "$dry7" == *"session: goose gs1"* && "$dry7" == *"GOOSE_PROVIDER=qwen4"* && "$dry7" == *"GOOSE_MODEL=qwen4-35b-a3b"* &&
   "$dry7" == *"goose session --name 'hb goose gs1'"* ]] || fail "goose dry-run wrong: $dry7"
dry8=$(env "${start_dry_env[@]}" "$BIN" gs p=anthropic/claude-sonnet-4-6 --dry-run --name g-test)
[[ "$dry8" == *"session: goose gs1"* && "$dry8" == *"GOOSE_PROVIDER=anthropic"* && "$dry8" == *"GOOSE_MODEL=claude-sonnet-4-6"* &&
   "$dry8" == *"name: g-test"* && "$dry8" == *"--name g-test"* ]] || fail "goose alias dry-run wrong: $dry8"
dry9=$(env "${start_dry_env[@]}" "$BIN" goose sonnet-only --dry-run)
[[ "$dry9" == *"GOOSE_MODEL=sonnet-only"* && "$dry9" != *"GOOSE_PROVIDER"* ]] || fail "goose bare-model dry-run wrong: $dry9"
[[ ! -d "$tmp/dry-state/sessions" ]] || fail "dry-run wrote session files"
"$BIN" start --help | grep -q "opencode" || fail "start help missing harnesses"
"$BIN" start --help | grep -q "goose" || fail "start help missing goose"
"$BIN" oc --help | grep -q "planner" || fail "harness alias help wrong"

# --- config file setups
cat > "$tmp/setups.toml" <<'EOF'
# named harness + planner/builder setups
[setups.oc-fast]
harness = "opencode"
planner = "opencode-go/glm-5.4"
builder = "opencode-go/claude-sonnet-5"
label = "fast oc"

[pi-local]
harness = pi   # unquoted values work
planner = flash/qwen3.8
builder = qwen4/qwen4-35b
label = "pi local"

[setups.grok-fast]
harness = "gk"
planner = "grok-4.6"
builder = "grok-4.7"

[setups.goose-local]
harness = "gs"   # harness aliases work for goose too
builder = "qwen4/qwen4-35b-a3b"
label = "goose local"
EOF
setup_list=$(HB_CONFIG="$tmp/setups.toml" "$BIN" setups)
echo "setups: $setup_list"
[[ "$setup_list" == *"SETUP"* && "$setup_list" == *"oc-fast"* &&
   "$setup_list" == *"opencode-go/glm-5.4"* && "$setup_list" == *"pi-local"* ]] ||
  fail "setups listing wrong: $setup_list"
empty_list=$(HB_CONFIG="$tmp/config.toml" "$BIN" setups)
[[ "$empty_list" == *"no setups configured"* ]] || fail "empty setups listing wrong: $empty_list"
help_setups=$(HB_CONFIG="$tmp/setups.toml" "$BIN" --help)
echo "help with setups: $help_setups" | head -5
[[ "$help_setups" == *"oc-fast"* && "$help_setups" == *"planner opencode-go/glm-5.4"* &&
   "$help_setups" == *"pi-local"* ]] || fail "help does not list configured setups: $help_setups"
planner_mentions=$(printf '%s\n' "$help_setups" | grep -o -- '--planner' | wc -l)
[[ "$planner_mentions" -eq 1 ]] || fail "start options repeated in help: $planner_mentions"
HB_CONFIG="$tmp/bad-config.toml" "$BIN" --help >/dev/null || fail "help should survive a bad config"

dry_setup=$(HB_CONFIG="$tmp/setups.toml" HB_STATE_DIR="$tmp/dry-state" HB_OPENCODE_DB=none \
            HB_OPENCODE_SERVICE_JSON=none "$BIN" start oc-fast --dry-run)
echo "setup start: $dry_setup"
[[ "$dry_setup" == *"session: opencode o1"* && "$dry_setup" == *"name: fast oc"* &&
   "$dry_setup" == *'"plan":{"model":"opencode-go/glm-5.4"}'* &&
   "$dry_setup" == *'"build":{"model":"opencode-go/claude-sonnet-5"}'* ]] ||
  fail "setup expansion wrong: $dry_setup"
dry_shorthand=$(HB_CONFIG="$tmp/setups.toml" HB_STATE_DIR="$tmp/dry-state" HB_OPENCODE_DB=none \
                HB_OPENCODE_SERVICE_JSON=none "$BIN" oc-fast --dry-run)
[[ "$dry_shorthand" == *"session: opencode o1"* && "$dry_shorthand" == *"OPENCODE_CONFIG_CONTENT="* ]] ||
  fail "setup shorthand wrong: $dry_shorthand"
dry_harness_setup=$(HB_CONFIG="$tmp/setups.toml" HB_STATE_DIR="$tmp/dry-state" HB_OPENCODE_DB=none \
                    HB_OPENCODE_SERVICE_JSON=none "$BIN" oc oc-fast --dry-run)
[[ "$dry_harness_setup" == *"session: opencode o1"* && "$dry_harness_setup" == *"glm-5.4"* ]] ||
  fail "harness + setup selection wrong: $dry_harness_setup"
dry_pi_setup=$(HB_CONFIG="$tmp/setups.toml" HB_STATE_DIR="$tmp/dry-state" HB_OPENCODE_DB=none \
               HB_OPENCODE_SERVICE_JSON=none "$BIN" start pi-local --dry-run --name override)
[[ "$dry_pi_setup" == *"session: pi p1"* && "$dry_pi_setup" == *"name: override"* &&
   "$dry_pi_setup" == *"--model qwen4/qwen4-35b"* && "$dry_pi_setup" == *"--models flash/qwen3.8,qwen4/qwen4-35b"* ]] ||
  fail "pi setup expansion wrong: $dry_pi_setup"
dry_goose_setup=$(HB_CONFIG="$tmp/setups.toml" HB_STATE_DIR="$tmp/dry-state" HB_OPENCODE_DB=none \
                  HB_OPENCODE_SERVICE_JSON=none "$BIN" goose-local --dry-run)
[[ "$dry_goose_setup" == *"session: goose gs1"* && "$dry_goose_setup" == *"name: goose local"* &&
   "$dry_goose_setup" == *"GOOSE_PROVIDER=qwen4"* && "$dry_goose_setup" == *"GOOSE_MODEL=qwen4-35b-a3b"* ]] ||
  fail "goose setup expansion wrong: $dry_goose_setup"

# --- bundled opencode profiles in examples/config.toml
examples_config="$repo_root/examples/config.toml"
for profile in oc-ds41 oc-mm4 oc-glm54 grok47 goose-local; do
  dry_profile=$(HB_CONFIG="$examples_config" HB_STATE_DIR="$tmp/dry-state" HB_OPENCODE_DB=none \
                HB_OPENCODE_SERVICE_JSON=none "$BIN" "$profile" --dry-run)
  [[ "$dry_profile" == *"session: "* && "$dry_profile" == *"command: "* ]] ||
    fail "bundled profile $profile dry-run wrong: $dry_profile"
done
dry_ds41=$(HB_CONFIG="$examples_config" HB_STATE_DIR="$tmp/dry-state" HB_OPENCODE_DB=none \
           HB_OPENCODE_SERVICE_JSON=none "$BIN" oc-ds41 --dry-run)
[[ "$dry_ds41" == *'"plan":{"model":"opencode-go/deepseek-v4.1-flash"}'* &&
   "$dry_ds41" == *'"build":{"model":"opencode-go/deepseek-v4.1-flash"}'* ]] ||
  fail "oc-ds41 models wrong: $dry_ds41"
dry_mm4=$(HB_CONFIG="$examples_config" HB_STATE_DIR="$tmp/dry-state" HB_OPENCODE_DB=none \
          HB_OPENCODE_SERVICE_JSON=none "$BIN" oc-mm4 --dry-run)
[[ "$dry_mm4" == *'"plan":{"model":"opencode-go/minimax-m4"}'* &&
   "$dry_mm4" == *'"build":{"model":"opencode-go/deepseek-v4.1-flash"}'* ]] ||
  fail "oc-mm4 models wrong: $dry_mm4"
dry_glm54=$(HB_CONFIG="$examples_config" HB_STATE_DIR="$tmp/dry-state" HB_OPENCODE_DB=none \
            HB_OPENCODE_SERVICE_JSON=none "$BIN" oc-glm54 --dry-run)
[[ "$dry_glm54" == *'"plan":{"model":"opencode-go/glm-5.4"}'* &&
   "$dry_glm54" == *'"build":{"model":"opencode-go/glm-5.3-flash"}'* ]] ||
  fail "oc-glm54 models wrong: $dry_glm54"
dry_grok47=$(HB_CONFIG="$examples_config" HB_STATE_DIR="$tmp/dry-state" HB_OPENCODE_DB=none \
            HB_OPENCODE_SERVICE_JSON=none "$BIN" grok47 --dry-run)
[[ "$dry_grok47" == *"session: grok g1"* && "$dry_grok47" == *"HB_PLANNER_MODEL=grok-4.7"* &&
   "$dry_grok47" == *"HB_BUILDER_MODEL=grok-4.7"* && "$dry_grok47" == *"--model grok-4.7"* ]] ||
  fail "grok47 models wrong: $dry_grok47"
dry_goose_example=$(HB_CONFIG="$examples_config" HB_STATE_DIR="$tmp/dry-state" HB_OPENCODE_DB=none \
                    HB_OPENCODE_SERVICE_JSON=none "$BIN" goose-local --dry-run)
[[ "$dry_goose_example" == *"session: goose gs1"* && "$dry_goose_example" == *"GOOSE_PROVIDER=qwen4"* &&
   "$dry_goose_example" == *"GOOSE_MODEL=qwen4-35b-a3b"* ]] ||
  fail "goose-local example wrong: $dry_goose_example"
if HB_CONFIG="$tmp/setups.toml" "$BIN" start nope --dry-run >"$tmp/o" 2>"$tmp/e"; then
  fail "unknown setup should fail"
fi
grep -q "unknown harness or setup 'nope'" "$tmp/e" || fail "bad unknown setup error: $(cat "$tmp/e")"
if HB_CONFIG="$tmp/setups.toml" "$BIN" oc pi-local --dry-run >"$tmp/o" 2>"$tmp/e"; then
  fail "harness/setup mismatch should fail"
fi
grep -q "setup 'pi-local' is for pi, not opencode" "$tmp/e" ||
  fail "bad harness/setup mismatch error: $(cat "$tmp/e")"
printf '[bad]\nharness = "nope"\nplanner = "x"\n' > "$tmp/bad-config.toml"
if HB_CONFIG="$tmp/bad-config.toml" "$BIN" setups >"$tmp/o" 2>"$tmp/e"; then
  fail "invalid config should fail"
fi
grep -q "unknown harness 'nope'" "$tmp/e" || fail "bad config parse error: $(cat "$tmp/e")"
if HB_CONFIG="$tmp/missing-config.toml" "$BIN" setups >"$tmp/o" 2>"$tmp/e"; then
  fail "missing explicit config should fail"
fi
grep -q "config file not found" "$tmp/e" || fail "bad missing config error: $(cat "$tmp/e")"
# bar still works even with a broken config file
HB_CONFIG="$tmp/bad-config.toml" "$BIN" bar --dir "$tmp/repo" --no-color >/dev/null ||
  fail "bar should not depend on config parsing"

# --- starting sessions through hb with a fake herdr-core
mkdir -p "$tmp/fakebin"
cat > "$tmp/fakebin/herdr-core" <<'EOF'
#!/usr/bin/env bash
printf '%s\n' "$*" >> "${FAKE_HERDR_LOG:?}"
case "$1" in
  run)
    printf '{"address":"t999","agent":"pi","cwd":"/tmp","state":"live"}\n'
    ;;
  put)
    printf '{"bytes":7,"path":"/tmp/fake-herdr-files/%s"}\n' "$(basename "$4")"
    ;;
  send)
    printf 'send-hc=%s\n' "${HC_TERMINAL_ID-<unset>}" >> "$FAKE_HERDR_LOG"
    ;;
  ls)
    if [ -n "${FAKE_HERDR_DIR:-}" ] && [ -f "$FAKE_HERDR_DIR/ls.json" ]; then
      cat "$FAKE_HERDR_DIR/ls.json"
    else
      printf '{"terminals":[]}\n'
    fi
    ;;
  get)
    cat "$FAKE_HERDR_DIR/$2.json"
    ;;
  kill|attach)
    printf '{"ok":true}\n'
    ;;
  *)
    exit 2
    ;;
esac
EOF
chmod +x "$tmp/fakebin/herdr-core"
export FAKE_HERDR_LOG="$tmp/herdr.log"
fake_path="$tmp/fakebin:$PATH"

cd "$tmp/repo"
out=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none HB_OPENCODE_SERVICE_JSON=none \
      PATH="$fake_path" "$BIN" pi p=flash/qwen3.8 b=qwen4/qwen4-35b --name test-pi)
echo "start pi: $out"
[[ "$out" == *"started pi p1"* && "$out" == *"planner=flash/qwen3.8"* &&
   "$out" == *"builder=qwen4/qwen4-35b"* && "$out" == *"herdr hb-pi-p1 (t999)"* ]] ||
  fail "pi start output wrong: $out"
grep -q -- "--name hb-pi-p1" "$FAKE_HERDR_LOG" || fail "herdr run command wrong: $(cat "$FAKE_HERDR_LOG")"
grep -q -- "--model qwen4/qwen4-35b" "$FAKE_HERDR_LOG" || fail "pi wrapper missing model: $(cat "$FAKE_HERDR_LOG")"
grep -q -- "__finish pi p1" "$FAKE_HERDR_LOG" || fail "pi wrapper missing finish: $(cat "$FAKE_HERDR_LOG")"
pi_bar=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none "$BIN" bar --dir "$tmp/repo" --no-color)
echo "start bar: $pi_bar"
[[ "$pi_bar" == *"| pi / ● p1.p"* ]] || fail "pi session not active in bar: $pi_bar"
sess=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none "$BIN" sessions)
[[ "$sess" == *"test-pi"* && "$sess" == *"p=flash/qwen3.8 b=qwen4/qwen4-35b"* ]] ||
  fail "sessions listing missing started pi: $sess"

out=$(HC_TERMINAL_ID=t2y HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none PATH="$fake_path" "$BIN" p1.p msg "hello pi")
[[ "$out" == *'delivered → pi p1.p · "hello pi"' ]] || fail "pi herdr msg failed: $out"
grep -q -- "send --json t999 hello pi" "$FAKE_HERDR_LOG" || fail "herdr send not called: $(cat "$FAKE_HERDR_LOG")"
grep -q -- "send-hc=<unset>" "$FAKE_HERDR_LOG" || fail "herdr send leaked HC_TERMINAL_ID: $(cat "$FAKE_HERDR_LOG")"
grep -q '"transport":"herdr-send"' "$tmp/start-state/inbox/pi-p1.jsonl" || fail "pi herdr send transport missing"

out=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none PATH="$fake_path" "$BIN" p1.b file a.txt)
[[ "$out" == *"sent → pi p1.b · a.txt" ]] || fail "pi herdr file failed: $out"
grep -q -- "put --json t999 $tmp/repo/a.txt" "$FAKE_HERDR_LOG" || fail "herdr put not called: $(cat "$FAKE_HERDR_LOG")"
grep -q -- "send --json t999 File: /tmp/fake-herdr-files/a.txt" "$FAKE_HERDR_LOG" ||
  fail "herdr file send not called: $(cat "$FAKE_HERDR_LOG")"
grep -q '"transport":"herdr-put"' "$tmp/start-state/inbox/pi-p1.jsonl" || fail "pi herdr put transport missing"

HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none "$BIN" __finish pi p1
pi_bar_done=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none "$BIN" bar --dir "$tmp/repo" --no-color)
[[ "$pi_bar_done" != *"pi /"* && "$pi_bar_done" != *"✓ p1"* ]] ||
  fail "finished pi session should drop out of the bar: $pi_bar_done"

# --- hb list + hb quit <name>
cd "$tmp/repo"
: > "$FAKE_HERDR_LOG"
out=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none PATH="$fake_path" \
      "$BIN" pi p=flash/qwen3.8 b=qwen4/qwen4-35b --name quit-me)
[[ "$out" == *"started pi p2"* ]] || fail "second pi start failed: $out"
listed=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none PATH="$fake_path" "$BIN" list)
echo "list: $listed"
[[ "$listed" == *"HARNESS"* && "$listed" == *"quit-me"* && "$listed" == *"p2"* ]] ||
  fail "hb list missing started pi session: $listed"
out=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none PATH="$fake_path" "$BIN" quit quit-me)
[[ "$out" == *"quit pi p2"* && "$out" == *"quit-me"* ]] || fail "hb quit output wrong: $out"
grep -q -- "kill --json t999" "$FAKE_HERDR_LOG" || fail "herdr kill not called: $(cat "$FAKE_HERDR_LOG")"
sess=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none "$BIN" sessions)
[[ "$sess" == *"quit-me"* && "$sess" == *"done"* ]] || fail "quit session not marked done: $sess"
out=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none PATH="$fake_path" "$BIN" quit p2)
[[ "$out" == *"quit pi p2"* ]] || fail "hb quit by id failed: $out"
if HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none PATH="$fake_path" "$BIN" quit nope >"$tmp/o" 2>"$tmp/e"; then
  fail "unknown quit target should fail"
fi
grep -q "no session named 'nope'" "$tmp/e" || fail "bad unknown quit error: $(cat "$tmp/e")"

# --- hb open <name>
mkdir -p "$tmp/open-state/sessions"
cat > "$tmp/open-state/sessions/opencode-o1.session" <<'EOF'
harness=opencode
id=o1
role=p
status=active
label=demo oc
external_id=ses_open_me
planner_model=opencode-go/glm-5.4
builder_model=opencode-go/claude-sonnet-5
EOF
cat > "$tmp/open-state/sessions/pi-p9.session" <<'EOF'
harness=pi
id=p9
role=p
status=active
label=pi-only-terminal
terminal=t999
EOF
cat > "$tmp/open-state/sessions/claude-c9.session" <<'EOF'
harness=claude
id=c9
role=p
status=done
label=claude-resume
external_id=ses_claude_9
EOF
cat > "$tmp/open-state/sessions/grok-g9.session" <<'EOF'
harness=grok
id=g9
role=p
status=done
label=grok-resume
external_id=ses_grok_9
EOF
cat > "$tmp/open-state/sessions/codex-x9.session" <<'EOF'
harness=codex
id=x9
role=p
status=done
label=codex-resume
external_id=ses_codex_9
EOF
cat > "$tmp/open-state/sessions/goose-gs1.session" <<'EOF'
harness=goose
id=gs1
role=p
status=done
label=goose-resume
external_id=20260101_9
EOF
cat > "$tmp/open-state/sessions/goose-gs2.session" <<'EOF'
harness=goose
id=gs2
role=p
status=done
label=goose-by-name
EOF
cat > "$tmp/open-state/sessions/pi-p8.session" <<'EOF'
harness=pi
id=p8
role=p
status=done
label=nowhere
EOF
cat > "$tmp/fakebin/opencode" <<'EOF'
#!/usr/bin/env bash
printf '%s\n' "$*" >> "${FAKE_OPEN_LOG:?}"
printf 'env=%s\n' "${OPENCODE_CONFIG_CONTENT-}" >> "$FAKE_OPEN_LOG"
exit 0
EOF
chmod +x "$tmp/fakebin/opencode"
export FAKE_OPEN_LOG="$tmp/open.log"
: > "$FAKE_OPEN_LOG"
cat > "$tmp/fakebin/goose" <<'EOF'
#!/usr/bin/env bash
printf '%s\n' "$*" >> "${FAKE_GOOSE_LOG:?}"
exit 0
EOF
chmod +x "$tmp/fakebin/goose"
export FAKE_GOOSE_LOG="$tmp/goose-open.log"
: > "$FAKE_GOOSE_LOG"
open_env=(HB_STATE_DIR="$tmp/open-state" HB_OPENCODE_DB=none HB_HERDR_DISCOVERY=none PATH="$fake_path")
dry=$(env "${open_env[@]}" "$BIN" open o1 --dry-run)
echo "open dry: $dry"
[[ "$dry" == *"session: opencode o1"* && "$dry" == *"--session ses_open_me"* &&
   "$dry" == *'"plan":{"model":"opencode-go/glm-5.4"}'* &&
   "$dry" == *'"build":{"model":"opencode-go/claude-sonnet-5"}'* ]] ||
  fail "open opencode dry-run wrong: $dry"
out=$(env "${open_env[@]}" "$BIN" open o1.p)
[[ "$out" == *"open opencode o1"* ]] || fail "open opencode output wrong: $out"
grep -q -- "--session ses_open_me" "$FAKE_OPEN_LOG" || fail "open did not exec opencode: $(cat "$FAKE_OPEN_LOG")"
grep -q 'glm-5.4' "$FAKE_OPEN_LOG" || fail "open opencode missing model env: $(cat "$FAKE_OPEN_LOG")"
dry_pi=$(env "${open_env[@]}" "$BIN" open pi-only-terminal --dry-run)
[[ "$dry_pi" == *"session: pi p9"* && "$dry_pi" == *"herdr-core attach t999"* ]] ||
  fail "open herdr dry-run wrong: $dry_pi"
: > "$FAKE_HERDR_LOG"
out=$(env "${open_env[@]}" "$BIN" open p9)
[[ "$out" == *"open pi p9"* ]] || fail "open herdr output wrong: $out"
grep -q -- "attach t999" "$FAKE_HERDR_LOG" || fail "open did not attach herdr: $(cat "$FAKE_HERDR_LOG")"
dry_c=$(env "${open_env[@]}" "$BIN" open c9 --dry-run)
[[ "$dry_c" == *"claude --resume ses_claude_9"* ]] || fail "open claude dry-run wrong: $dry_c"
dry_g=$(env "${open_env[@]}" "$BIN" open g9 --dry-run)
[[ "$dry_g" == *"grok --resume ses_grok_9"* ]] || fail "open grok dry-run wrong: $dry_g"
dry_x=$(env "${open_env[@]}" "$BIN" open x9 --dry-run)
[[ "$dry_x" == *"codex resume ses_codex_9"* ]] || fail "open codex dry-run wrong: $dry_x"
dry_g1=$(env "${open_env[@]}" "$BIN" open gs1 --dry-run)
[[ "$dry_g1" == *"goose session --resume --session-id 20260101_9"* ]] || fail "open goose dry-run wrong: $dry_g1"
dry_g2=$(env "${open_env[@]}" "$BIN" open goose-by-name --dry-run)
[[ "$dry_g2" == *"goose session --resume --name goose-by-name"* ]] || fail "open goose-by-name dry-run wrong: $dry_g2"
out=$(env "${open_env[@]}" "$BIN" open gs2)
[[ "$out" == *"open goose gs2"* ]] || fail "open goose output wrong: $out"
grep -q -- "session --resume --name goose-by-name" "$FAKE_GOOSE_LOG" || fail "open did not exec goose: $(cat "$FAKE_GOOSE_LOG")"
if env "${open_env[@]}" "$BIN" open nowhere >"$tmp/o" 2>"$tmp/e"; then
  fail "session with nothing to open should fail"
fi
grep -q "has no pi id or managed terminal" "$tmp/e" || fail "bad open error: $(cat "$tmp/e")"
if env "${open_env[@]}" "$BIN" open nope >"$tmp/o" 2>"$tmp/e"; then
  fail "unknown open target should fail"
fi
grep -q "no session named 'nope'" "$tmp/e" || fail "bad unknown open error: $(cat "$tmp/e")"

# --- herdr discovery of live claude/grok sessions (foreground cwd decides the directory)
mkdir -p "$tmp/herdr_fake"
cat > "$tmp/herdr_fake/ls.json" <<EOF
{"terminals":[
  {"address":"t5","agent":"claude-code","cwd":"/elsewhere","state":"live","status":"working"},
  {"address":"t6","agent":"claude-code","cwd":"$tmp/repo","state":"live","status":"done"},
  {"address":"t7","agent":"grok","cwd":"$tmp/repo","state":"live","status":"idle"},
  {"address":"t8","agent":"opencode","cwd":"$tmp/repo","state":"live","status":"working"},
  {"address":"t9","agent":"claude-code","cwd":"$tmp/repo","state":"live","status":"working"},
  {"address":"t10","agent":"bash","cwd":"$tmp/repo","state":"live"}
]}
EOF
cat > "$tmp/herdr_fake/t5.json" <<EOF
{"address":"t5","cwd":"/elsewhere","state":"live","status":{"app":"claude-code","state":"working"},"title":"Claude planner","foreground":{"name":"claude","cwd":"$tmp/repo"}}
EOF
cat > "$tmp/herdr_fake/t6.json" <<EOF
{"address":"t6","cwd":"$tmp/repo","state":"live","status":{"app":"claude-code","state":"done"},"title":"Claude done","foreground":{"name":"claude","cwd":"$tmp/repo"}}
EOF
cat > "$tmp/herdr_fake/t7.json" <<EOF
{"address":"t7","cwd":"$tmp/repo","state":"live","status":{"app":"grok","state":"idle"},"title":"Grok idle","foreground":{"name":"grok","cwd":"$tmp/repo"}}
EOF
cat > "$tmp/herdr_fake/t8.json" <<EOF
{"address":"t8","cwd":"$tmp/repo","state":"live","status":{"app":"opencode","state":"working"},"title":"OC","foreground":{"name":"opencode","cwd":"$tmp/repo"}}
EOF
cat > "$tmp/herdr_fake/t9.json" <<EOF
{"address":"t9","cwd":"$tmp/repo","state":"live","status":{"app":"claude-code","state":"working"},"title":"Claude elsewhere","foreground":{"name":"claude","cwd":"/tmp"}}
EOF
mkdir -p "$tmp/empty-state2"
hd_base=(HB_STATE_DIR="$tmp/empty-state2" HB_OPENCODE_DB=none HB_OPENCODE_SERVICE_JSON=none HB_HERDR_DISCOVERY=1 FAKE_HERDR_DIR="$tmp/herdr_fake" PATH="$fake_path")
cd "$tmp/repo"
hd_bar=$(env "${hd_base[@]}" "$BIN" bar --dir "$tmp/repo" --no-color)
echo "herdr bar: $hd_bar"
[[ "$hd_bar" == *"claude / ● c1.p"* && "$hd_bar" == *"grok / ● g1.p"* && "$hd_bar" != *"✓ c2"* ]] ||
  fail "herdr discovery bar wrong: $hd_bar"
[[ "$hd_bar" != *"opencode /"* && "$hd_bar" != *"c3"* && "$hd_bar" != *"g2"* ]] ||
  fail "herdr discovery included unwanted sessions: $hd_bar"
hd_sessions=$(env "${hd_base[@]}" "$BIN" sessions)
[[ "$hd_sessions" == *"Claude planner"* && "$hd_sessions" == *"Grok idle"* && "$hd_sessions" == *"Claude done"* ]] ||
  fail "herdr sessions listing wrong: $hd_sessions"
: > "$FAKE_HERDR_LOG"
out=$(env "${hd_base[@]}" "$BIN" c1.p msg "hello claude")
[[ "$out" == *'delivered → claude c1.p · "hello claude"' ]] || fail "herdr claude msg failed: $out"
grep -q -- "send --json t5 hello claude" "$FAKE_HERDR_LOG" || fail "herdr claude send missing: $(cat "$FAKE_HERDR_LOG")"
grep -q '"transport":"herdr-send"' "$tmp/empty-state2/inbox/claude-c1.jsonl" ||
  fail "herdr claude delivery transport missing"
echo hdfile > hd.txt
out=$(env "${hd_base[@]}" "$BIN" c1.p file hd.txt)
[[ "$out" == *"sent → claude c1.p · hd.txt" ]] || fail "herdr claude file failed: $out"
grep -q -- "put --json t5 $tmp/repo/hd.txt" "$FAKE_HERDR_LOG" || fail "herdr claude put missing"
grep -q '"transport":"herdr-put"' "$tmp/empty-state2/inbox/claude-c1.jsonl" ||
  fail "herdr claude put transport missing"

# --- starting opencode through hb (fake opencode API + fake herdr)
cat > "$tmp/fake_start_api.py" <<'PY'
import base64, http.server, json, sys
out_path, port_file = sys.argv[1], sys.argv[2]
kept = []
class H(http.server.BaseHTTPRequestHandler):
    def _send(self, code, payload=b''):
        self.send_response(code)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(payload)))
        self.end_headers()
        if payload:
            self.wfile.write(payload)
    def do_POST(self):
        n = int(self.headers.get('Content-Length', '0'))
        raw = self.rfile.read(n).decode() if n else ''
        body = json.loads(raw) if raw else None
        kept.append({'path': self.path, 'auth': self.headers.get('Authorization'), 'body': body})
        open(out_path, 'w').write(json.dumps(kept))
        if self.path == '/api/session':
            self._send(200, b'{"data":{"id":"ses_hb_new"}}')
        elif self.path.endswith('/prompt'):
            self._send(200, b'{"data":{"id":"msg_x"}}')
        else:
            self._send(204)
    def log_message(self, *a):
        pass
srv = http.server.HTTPServer(('127.0.0.1', 0), H)
open(port_file, 'w').write(str(srv.server_address[1]))
for _ in range(7):
    srv.handle_request()
PY
python3 "$tmp/fake_start_api.py" "$tmp/start_api_req.json" "$tmp/start_api_port" &
start_api_pid=$!
for _ in $(seq 1 200); do [ -s "$tmp/start_api_port" ] && break; sleep 0.02; done
cat > "$tmp/start-service.json" <<EOF
{"url":"http://127.0.0.1:$(cat "$tmp/start_api_port")","password":"secret"}
EOF
: > "$FAKE_HERDR_LOG"
out=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none HB_OPENCODE_SERVICE_JSON="$tmp/start-service.json" \
      PATH="$fake_path" "$BIN" opencode p=opencode-go/glm-5.4 b=opencode-go/claude-sonnet-5 --name oc-test)
echo "start oc: $out"
[[ "$out" == *"started opencode o1"* && "$out" == *"herdr hb-opencode-o1 (t999)"* ]] ||
  fail "opencode start output wrong: $out"
grep -q -- "OPENCODE_CONFIG_CONTENT=" "$FAKE_HERDR_LOG" || fail "opencode start missing config env"
grep -q -- "--session ses_hb_new" "$FAKE_HERDR_LOG" || fail "opencode start missing session flag"
grep -q -- "__finish opencode o1" "$FAKE_HERDR_LOG" || fail "opencode start missing finish"
oc_bar=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none "$BIN" bar --dir "$tmp/repo" --no-color)
# p1 is done by now (finished + quit earlier), so only the active o1 renders
[[ "$oc_bar" == *"opencode / ● o1.p"* && "$oc_bar" != *"pi /"* ]] ||
  fail "opencode started session wrong in bar: $oc_bar"
out=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none HB_OPENCODE_SERVICE_JSON="$tmp/start-service.json" \
      "$BIN" o1 msg "hello oc")
[[ "$out" == *'delivered → opencode o1 · "hello oc"' ]] || fail "opencode bare role msg failed: $out"
out=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none HB_OPENCODE_SERVICE_JSON="$tmp/start-service.json" \
      "$BIN" o1.p file a.txt)
[[ "$out" == *"sent → opencode o1.p · a.txt"* ]] || fail "opencode planner file failed: $out"
wait "$start_api_pid" || true
start_api_pid=""
python3 - "$tmp/start_api_req.json" "$tmp/repo/a.txt" <<'PY'
import json, sys
reqs = json.load(open(sys.argv[1]))
assert len(reqs) == 7, len(reqs)
create, a1, m1, p1, a2, m2, p2 = reqs
assert create['path'] == '/api/session', create
assert create['body']['title'] == 'oc-test', create
assert create['body']['location']['directory'].endswith('/repo'), create
assert a1['body'] == {'agent': 'build'}, a1
assert m1['body'] == {'model': {'providerID': 'opencode-go', 'id': 'claude-sonnet-5'}}, m1
assert p1['body'] == {'text': 'hello oc', 'delivery': 'queue'}, p1
assert a2['body'] == {'agent': 'plan'}, a2
assert m2['body'] == {'model': {'providerID': 'opencode-go', 'id': 'glm-5.4'}}, m2
assert p2['body']['text'] == 'a.txt', p2
assert p2['body']['delivery'] == 'queue', p2
assert p2['body']['files'][0]['uri'].startswith('file:///'), p2
PY

# --- starting goose through hb (fake herdr): always named so it can be resumed
: > "$FAKE_HERDR_LOG"
out=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none PATH="$fake_path" "$BIN" goose qwen4/qwen4-35b-a3b --name goose-test)
echo "start goose: $out"
[[ "$out" == *"started goose gs1"* && "$out" == *"herdr hb-goose-gs1 (t999)"* ]] ||
  fail "goose start output wrong: $out"
grep -q -- "GOOSE_PROVIDER=qwen4 GOOSE_MODEL=qwen4-35b-a3b" "$FAKE_HERDR_LOG" || fail "goose start missing model env"
grep -q -- "goose session --name goose-test" "$FAKE_HERDR_LOG" || fail "goose start missing session subcommand"
grep -q -- "__finish goose gs1" "$FAKE_HERDR_LOG" || fail "goose start missing finish"
goose_start_bar=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none "$BIN" bar --dir "$tmp/repo" --no-color)
[[ "$goose_start_bar" == *"goose / ● gs1.p"* ]] || fail "goose started session wrong in bar: $goose_start_bar"
out=$(HB_STATE_DIR="$tmp/start-state" HB_OPENCODE_DB=none PATH="$fake_path" "$BIN" open gs1)
[[ "$out" == *"open goose gs1"* ]] || fail "goose open output wrong: $out"
grep -q -- "attach t999" "$FAKE_HERDR_LOG" || fail "goose open did not attach: $(cat "$FAKE_HERDR_LOG")"

# --- CLI surface
"$BIN" --help >/dev/null
"$BIN" -j | grep -q '"name": "file"' || fail "-j missing file command"
"$BIN" -j | grep -q '"name": "msg"' || fail "-j missing msg command"
"$BIN" -j | grep -q '"name": "list"' || fail "-j missing list command"
"$BIN" -j | grep -q '"name": "quit"' || fail "-j missing quit command"
"$BIN" -j | grep -q '"name": "open"' || fail "-j missing open command"
"$BIN" -j | grep -q '"name": "opencode"' || fail "-j missing start harnesses"
"$BIN" -j | grep -q '"name": "goose"' || fail "-j missing goose start harness"
"$BIN" sessions | grep -q "opencode" || fail "sessions listing missing harness"

# --- width compression + right-aligned help hint
narrow=$("$BIN" bar --dir "$tmp/repo" --no-color --width 48)
echo "narrow: $narrow"
[[ "$narrow" == *"+"* ]] || fail "narrow bar did not fold harnesses: $narrow"
wide=$("$BIN" bar --dir "$tmp/repo" --no-color --width 120)
python3 - "$wide" <<'PY'
import sys
line = sys.argv[1]
assert line.endswith('hb -h'), line
assert len(line) == 120, (len(line), line)
PY
[[ "$wide" == *"hb -h" ]] || fail "right help missing: $wide"
color_wide=$(FORCE_COLOR=1 "$BIN" bar --dir "$tmp/repo" --width 120)
python3 - "$color_wide" <<'PY'
import re, sys
line = sys.argv[1]
plain = re.sub(r'\x1b\[[0-9;]*m', '', line)
assert plain.endswith('hb -h'), plain
assert len(plain) == 120, (len(plain), plain)
PY
piped=$("$BIN" bar --dir "$tmp/repo" --no-color)
[[ "$piped" == *"  hb -h" ]] || fail "piped bar missing help hint: $piped"

# --- bare invocation renders bar (plain when piped)
bare=$(cd "$tmp/repo" && "$BIN")
[[ "$bare" == *"feat/status-bar"* ]] || fail "bare hb did not render bar: $bare"

echo "smoke: ok"
