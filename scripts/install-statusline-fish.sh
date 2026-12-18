#!/usr/bin/env bash
# Install the harnessbar prompt status line into fish, idempotently.
# conf.d is read before config.fish, so the hb lookup happens at prompt time,
# after config.fish has put ~/.local/bin on PATH. The handler prints hb bar
# and leaves the existing fish_prompt (starship) in place.
set -euo pipefail

config_home="${XDG_CONFIG_HOME:-${HOME}/.config}"
dest="${1:-${config_home}/fish/conf.d/harnessbar-statusline.fish}"
hb_bin="${HB_BIN:-${HOME}/.local/bin/hb}"

if [ ! -x "$hb_bin" ]; then
    echo "hb binary not found at $hb_bin (run: make install)" >&2
    exit 1
fi

mkdir -p "$(dirname "$dest")"
cat > "$dest" <<'EOF'
# >>> harnessbar statusline >>>
# Default prompt status line: hb bar (falls back to the grok/starship-style line if hb is missing).
if status is-interactive
    function __hb_statusline --on-event fish_prompt
        if command -q hb
            hb bar
        else if test -x "$HOME/.grok/statusline.sh"
            set -lx STATUSLINE_EXIT $status
            "$HOME/.grok/statusline.sh" </dev/null
        end
    end
end
# <<< harnessbar statusline <<<
EOF

echo "installed harnessbar statusline in $dest"
