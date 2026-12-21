# harnessbar (hb)

A starlight-style agent status bar and handoff CLI, in C++20 with
[treeparsepp](third_party/treeparsepp).

![harnessbar terminal demo: start sessions, hand off files and messages, list and quit](assets/hb-demo.gif)

```
~/p/barness | feat/status-bar | ● 3 ↑2 ↓1 | opencode / ● o1.p | pi / ● p1    hb -h
```

- **Help hint** — `hb -h` is dimmed and flush right at the terminal width (or
  `--width`). When output is piped with no width, it follows the bar after two spaces.

- **Path** — two one-char hops + directory name
- **Branch** — current git branch (`@<hash>` when detached)
- **Status** — dirty count, commits ahead `↑n` / behind `↓n` (`✓ clean` when synced)
- **Harnesses** — grouped with `|`, sessions separated with `/`
  - `●` amber: active session, with its role suffix (`o1.p` = planner of `o1`)
  - only active sessions render: finished or quit sessions drop out of the bar
    (herdr style — finished terminals stay hidden); `hb list` shows every
    session with its status

The bar compresses when it exceeds the available width (or `--width`) to leave
room for the right-aligned `hb -h` hint: roles and the dirty count drop,
harness names abbreviate, hops hide, extra harnesses fold behind `+n`, and the
branch ellipsizes. Colors follow `NO_COLOR` / `FORCE_COLOR` and are only emitted
on a terminal.

## Build and test

Requires a C++20 compiler and `libsqlite3` (used to read opencode's session DB).

```sh
make              # list targets (self-documenting)
make build        # builds build/hb + build/harnessbar symlink (g++ or clang++, C++20)
make test         # smoke tests (temp git repos + registry)
make demo         # render the mockup's example state
make demo-gif     # regenerate assets/hb-demo.gif (README animation)
make install      # ~/.local/bin/hb + harnessbar symlink (override PREFIX=...)
make install-config  # copy examples/config.toml to ~/.config/harnessbar/config.toml if absent
make install-statusline  # install the hb bar prompt hook into ~/.bashrc and fish
```

CMake is also supported:

```sh
cmake -S . -B build && cmake --build build
```

## Usage

```sh
hb                         # render the bar for the current directory
hb bar -C ~/p/barness      # render for another directory
hb bar --width 60          # compress to at most 60 visible columns
hb bar --no-color          # force plain text

# hand a file to the planner of session o1
hb o1.p file src/status_bar.cpp

# pass a message to that planner
hb o1.p msg "check the narrow bar layout"

hb sessions                # list registered sessions
hb list                    # short alias for sessions (id + display name for open/quit)
hb open o1                 # open that session's CLI (opencode --session …)
hb open o1 --dry-run       # print the command without launching it
hb quit o1                 # quit a session by id or display name
hb quit "fast oc"          # quit a session started from a setup by its label
hb -h                      # treeparsepp help tree
hb -j                      # machine-readable CLI schema
```

Target syntax is `<session>[.<role>]`: `o1` (or `o1.b`) is the builder role
(default when no suffix is given), and `o1.p` is the planner role of session
`o1`. Files must exist relative to the current directory.

## Starting sessions

### Configured setups

A config file defines named setups — each is a harness plus optional planner and
builder models. Default path: `~/.config/harnessbar/config.toml`
(`$XDG_CONFIG_HOME/harnessbar/config.toml`, override with `$HB_CONFIG`). See
`examples/config.toml`:

```toml
[setups.oc-fast]
harness = "opencode"
planner = "opencode-go/glm-5.4"
builder = "opencode-go/claude-sonnet-5"
label = "fast oc"

# opencode profiles (also in examples/config.toml)
[setups.oc-ds41]        # hb oc-ds41
harness = "opencode"
planner = "opencode-go/deepseek-v4.1-flash"
builder = "opencode-go/deepseek-v4.1-flash"

[setups.oc-mm4]         # hb oc-mm4
harness = "opencode"
planner = "opencode-go/minimax-m4"
builder = "opencode-go/deepseek-v4.1-flash"

[setups.oc-glm54]       # hb oc-glm54
harness = "opencode"
planner = "opencode-go/glm-5.4"
builder = "opencode-go/glm-5.3-flash"

[setups.grok47]         # hb grok47 — both roles on grok-4.7
harness = "grok"
planner = "grok-4.7"
builder = "grok-4.7"

[pi-local]
harness = "pi"          # quoted or bare values, aliases oc/pi/gk/cl/cx/gs work
planner = "flash/qwen3.8-flash-next"
builder = "qwen4/qwen4-35b-a3b"
label = "pi local"

[setups.claude-review]
harness = "claude"
planner = "opus"
builder = "sonnet"

[setups.goose-local]   # goose is single-model: builder (or the only model) wins
harness = "goose"
builder = "qwen4/qwen4-35b-a3b"
```

Select a setup by name (any of these forms):

```sh
hb oc-fast                      # shorthand: setup name
hb start oc-fast                # explicit
hb oc oc-fast                   # harness + setup (must match)
hb setups                       # list configured setups
hb -h                           # help: commands + configured setups as selectable entries

hb oc-fast --dry-run            # print launch plan, no state written
hb oc-fast --name review        # extra options override setup label
hb oc-fast --foreground         # run in current terminal
```

Section headers may be `[setups.<name>]`, `[setup.<name>]`, or `[<name>]`. Keys:
`harness` (required), `planner`/`plan`/`p`, `builder`/`build`/`b`, `label`
(optional session name), `description` (optional). Comments start with `#`,
quotes are optional. Relative setup selection from a running shell is unaffected
by a broken config when using `hb`, `hb bar`, or `hb o1.p …`; `hb setups`
and `hb <setup>` report parse errors with file and line.

### Ad-hoc model shorthand

Setup-free shorthand still works for each harness:

```sh
# positional shorthand: [planner] [builder]
hb opencode opencode-go/glm-5.4 opencode-go/claude-sonnet-5

# named shorthand (p= / b=) or long options (-p / -b)
hb opencode p=opencode-go/glm-5.4 b=opencode-go/claude-sonnet-5
hb pi p=flash/qwen3.8-flash-next b=qwen4/qwen4-35b-a3b
hb grok p=grok-4.6 b=grok-4.7
hb claude p=opus b=sonnet
hb codex p=<planner-model> b=<builder-model>
hb goose qwen4/qwen4-35b-a3b          # single model: builder (or the only one) wins

# harness aliases and naming
hb oc p=opencode-go/glm-5.4 b=opencode-go/claude-sonnet-5 --name refactor
hb cl opus sonnet -n review
hb pi flash/qwen3.8-flash-next qwen4/qwen4-35b-a3b
hb gs p=anthropic/claude-sonnet-4-6 --name review

hb opencode p=opencode-go/glm-5.4 b=opencode-go/claude-sonnet-5 --dry-run
hb pi p=fast b=smart --foreground
```

Options for every harness: `--planner/-p`, `--builder/-b`, `--name/-n`,
`--dry-run` (print alias + command/env without starting or writing state), and
`--foreground/--fg` (skip herdr and run in this terminal). Harness aliases: `oc`
(opencode), `pi`, `gk` (grok), `cl` (claude), `cx` (codex), `gs` (goose).
Explicit `hb start <harness> …` works too.

### Listing, opening, and quitting sessions

`hb list` (same output as `hb sessions`) shows each session's harness, id,
status, label and models. `hb open <name>` opens that session in its CLI and
waits until the CLI exits:

| harness | open command |
| --- | --- |
| opencode | `opencode --session <external_id>`, with recorded planner/builder models in `OPENCODE_CONFIG_CONTENT` |
| pi | `pi --session <external_id>` |
| claude | `claude --resume <external_id>` |
| grok | `grok --resume <external_id>` |
| codex | `codex resume <external_id>` |
| goose | `goose session --resume --session-id <external_id>`, or `goose session --resume --name <label>` when only a label is known |

A session that has no native id but does have a herdr terminal (typical for
sessions `hb` started in pi, claude, grok, codex, or goose) is opened with
`herdr-core attach <terminal>`. `--dry-run` prints the command and does not
launch it.

`hb quit <name>` ends a running session through its herdr terminal and marks it
done; the session then drops out of the bar but stays in `hb list`. `<name>` for
both `open` and `quit` can be a session id (`o1` or `o1.p`),
a display name/label (`--name` or setup label), `harness/id`, or a configured
setup name. Sessions started outside herdr (no managed terminal) report an error
on quit and must be quit in their harness.

How each harness gets the models:

| harness | launch behavior |
| --- | --- |
| opencode | Creates the session via the opencode API, then opens `opencode --session <id>` with `agent.plan.model` / `agent.build.model` in `OPENCODE_CONFIG_CONTENT`. `.p`/`.b` delivery switches the opencode agent (`plan`/`build`) and model before queuing the prompt. |
| pi | `--model <builder>` (or the only model given), with both models in `--models <planner>,<builder>` for the model cycle |
| claude | `--model <builder>` (or the only model given), `--name` when given |
| grok | `--model <builder>` (or the only model given) |
| codex | `-m <builder>` (or the only model given) |
| goose | `goose session --name <label>` with `GOOSE_MODEL` (builder model, or the only one given); a `provider/model` shorthand also sets `GOOSE_PROVIDER`. Every hb-started goose session gets a name so `hb open` can resume it by name |

Every launch also exports `HB_PLANNER_MODEL` and `HB_BUILDER_MODEL` to the
harness and records both models in the session registry, so adapters and
extensions can use them. Sessions are launched with
`herdr-core run --bg --outlive-parent` in a terminal named
`hb-<harness>-<id>` (labelled `hb.harness`/`hb.session`) so they stay alive
and appear in herdr; a wrapper calls `hb __finish <harness> <id>` on exit to
mark the session done. If `herdr-core` is unavailable, `hb` falls back to
running the harness in the foreground. If the harness binary is missing,
`hb` reports it.

### tmux

```tmux
set -g status-right '#(hb bar)'
set -g status-interval 5
```

Or embed it from a shell prompt: `PS1='$(hb bar)'`. Fish gets the same
line from `make install-statusline`, which writes
`~/.config/fish/conf.d/harnessbar-statusline.fish`. That prints `hb bar`
before the existing prompt, so starship stays in place.

## Session registry

Harnesses (opencode, pi, claude, codex, grok, goose, …) register sessions as
`*.session` files in the state directory. The state directory is
`$HB_STATE_DIR`, else `$XDG_STATE_HOME/harnessbar`, else `~/.local/state/harnessbar`.

### opencode auto-discovery

opencode sessions for the current directory are discovered automatically from
`~/.local/share/opencode/opencode.db` (or `$XDG_DATA_HOME/opencode/opencode.db`),
so no hook is needed for opencode:

- top-level, unarchived sessions whose `directory` matches the current
  directory are shown, most recently updated first, as `o1`, `o2`, … (up to 9)
- a session is **active** while an opencode process runs in that directory: the
  most recently updated session is the one the open TUI works on, and
  `time_busy > time_idle` counts as generating. With no opencode process
  running, a leftover `time_busy > time_idle` is stale — the harness died
  mid-turn without writing its idle timestamp — and counts as **done**, so dead
  sessions drop out of the bar
- the session title becomes the label in `hb sessions`
- `hb o1.p …` resolves `o1` to that opencode session; the real `ses_…` id is
  recorded as `external_id` in the inbox record

Set `HB_OPENCODE_DB=/path/to/opencode.db` to point at another database, or
`HB_OPENCODE_DB=none` to disable discovery (the tests do this).

### goose auto-discovery

goose sessions for the current directory are discovered automatically from
`~/.local/share/goose/sessions/sessions.db` (or `$XDG_DATA_HOME/goose/sessions/
sessions.db`; goose ≥ 1.10 stores sessions in SQLite, not `.jsonl` files), so
no hook is needed:

- unarchived `user` sessions whose `working_dir` matches the current directory
  are shown, most recently updated first, as `gs1`, `gs2`, … (up to 9)
- the session name (falling back to its description) becomes the label in
  `hb sessions`; the `YYYYMMDD_<n>` id is recorded as `external_id`
- goose's database has no busy/idle state, so the newest session is **active**
  only while a goose process runs in that directory; otherwise it is **done**
- `hb open gs1` resumes the real session with
  `goose session --resume --session-id <external_id>`

Set `HB_GOOSE_DB=/path/to/sessions.db` to point at another database, or
`HB_GOOSE_DB=none` to disable discovery (the tests do this).

### herdr session discovery

Live non-opencode agent terminals managed by herdr are discovered automatically
via `herdr-core ls --json` and `herdr-core get <t> --json`:

- maps `claude-code` → `claude` (`c1`, `c2`, …), `pi` → `pi` (`p1`, …),
  `grok` → `grok` (`g1`, …), `codex` → `codex` (`x1`, …); shells, opencode, and
  goose terminals are ignored (opencode and goose come from their own
  session databases)
- matches the terminal's **foreground process cwd** to the bar directory, so a
  terminal launched elsewhere with `cd` into the repo is picked up
- `working`/`blocked`/`idle` map to active sessions; `done`/`error` map to
  done sessions, which stay out of the bar and appear only in `hb sessions`
- titles become labels in `hb sessions`; aliases skip IDs already used by
  registry/hb-started sessions, and terminals owned by a registry session are
  not duplicated
- delivery to these sessions uses `herdr-core send` / `put` directly

Disable discovery with `HB_HERDR_DISCOVERY=none`.

### Registry files

`$HB_STATE_DIR/sessions/opencode-o1.session`:

```ini
harness=opencode
id=o1
role=p
status=active
label=planner
```

- `status` is `active` or `done`; the bar shows active sessions only, `hb
  sessions` shows both
- `role` defaults to `p`; `.p` and `.b` are always valid target roles
- `label` is free-form and shown by `hb sessions`
- `external_id` is optional (defaults to `id`) and identifies the session in its harness
- `planner_model` / `builder_model` record the model shorthand used at launch
- `terminal` stores the herdr terminal address for sessions started by `hb`
- files are read sorted; invalid or partial files are ignored, and a registry
  file with the same harness/id takes precedence over auto-discovery
- `examples/add-session.sh` writes them atomically:

```sh
examples/add-session.sh opencode o1 active planner   # on start
examples/add-session.sh opencode o1 done             # on exit
```

Harness display order is `opencode`, `pi`, `claude`, `codex`, `grok`, `goose`,
then others alphabetically; sessions within a harness sort naturally (`o2`
before `o10`).

## Delivery

`hb <target> file <filename>` and `hb <target> msg <message>` deliver to the
session's planner:

- **opencode** (auto-discovered or registry entries with `external_id`): posts
  to the running opencode server's session prompt API
  (`POST $url/api/session/<id>/prompt`) with `delivery: "queue"`, so the message
  waits for the current turn and then resumes the session. `file` attaches the
  file as a `file://` URI. For sessions started with planner/builder models,
  `.p`/`.b` first switches the opencode agent and model via
  `/api/session/<id>/agent` and `/api/session/<id>/model`. The server URL and
  password come from `$XDG_STATE_HOME/opencode/service.json` /
  `~/.local/state/opencode/service.json` (override with
  `HB_OPENCODE_SERVICE_JSON`, or `none` to disable).
- **herdr-started non-opencode sessions** (`terminal` set): `msg` uses
  `herdr-core send <terminal> <text>`; `file` uses `herdr-core put <terminal>
  <file>` then sends the landed path. `HC_TERMINAL_ID` is cleared for these
  sends, so herdr pastes the message verbatim instead of wrapping it as an
  agent report (`<hc from="…">…</hc>`).
- otherwise (or when the opencode service is unavailable/disabled), the
  delivery is queued locally in `$HB_STATE_DIR/inbox/<harness>-<id>.jsonl`.

The confirmation line reports the transport that actually carried the
message: live transports print `✓ delivered` / `✓ sent`; an inbox-only
message prints `✓ queued … · inbox` plus a hint that no live transport
existed and an adapter must pick the message up. Nothing ever claims
delivery that did not happen.

Every successful delivery appends one JSON line to the inbox file as an audit
record (`transport` is `opencode-api`, `herdr-send`, `herdr-put`, or `inbox`):

```json
{"ts":"2026-12-17T10:57:00Z","target":"o1.p","harness":"opencode","session":"o1","role":"p","kind":"file","value":"src/status_bar.cpp","external_id":"ses_d7cbd2c62ffeWpUdU73wM8TMHQ","cwd":"/home/wr/projects/misc/barness"}
```

A harness adapter can tail that file (or replace it with its own transport)
and inject `file`/`msg` payloads into the session's planner. `hb` prints a
confirmation line on success and exits non-zero with a hint on bad targets,
unknown sessions, wrong roles, or missing files.

## Layout

```
src/main.cpp        treeparsepp CLI: bar, start, send, open, quit, sessions, setups
scripts/            install-statusline.sh (bash) and install-statusline-fish.sh
src/bar.cpp         rendering, ANSI palette, width compression
src/config.cpp      config.toml parser for named setups
src/git.cpp         git branch/status/ahead-behind, path hops
src/start.cpp       session launchers, model shorthand, herdr wrapper
src/process.cpp     process capture/PATH helpers
src/state.cpp       session registry, opencode SQLite discovery/API, JSONL inbox
dev/mockup.html     visual mockup this implementation follows
dev/demo-state/     sample sessions used by `make demo`
examples/           hook helper for registering sessions + config.toml sample
tests/smoke.sh      end-to-end checks
```
