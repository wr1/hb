#!/usr/bin/env bash
# Install the harnessbar prompt status line (hb bar) into ~/.bashrc idempotently.
set -euo pipefail

rc="${1:-${HOME}/.bashrc}"
hb_bin="${HB_BIN:-${HOME}/.local/bin/hb}"

if [ ! -x "$hb_bin" ]; then
    echo "hb binary not found at $hb_bin (run: make install)" >&2
    exit 1
fi

mkdir -p "$(dirname "$rc")"
touch "$rc"
tmp="$(mktemp)"
trap 'rm -f "$tmp"' EXIT

awk '
    BEGIN { skip = 0 }
    /^# >>> harnessbar statusline >>>$/ { skip = 1; next }
    /^# <<< harnessbar statusline <<</ { skip = 0; next }
    !skip { print }
' "$rc" > "$tmp"

cat >> "$tmp" <<'BLOCK'
# >>> harnessbar statusline >>>
# Default prompt status line: hb bar (falls back to the grok/starship-style line if hb is missing).
if [[ $- == *i* ]] && command -v hb >/dev/null 2>&1; then
    __hb_statusline() {
        local status=$?
        hb bar
        return "$status"
    }
    case ";${PROMPT_COMMAND:-};" in
        *";__hb_statusline;"*) ;;
        *) PROMPT_COMMAND="${PROMPT_COMMAND:+$PROMPT_COMMAND; }__hb_statusline" ;;
    esac
elif [[ $- == *i* && -x "$HOME/.grok/statusline.sh" ]]; then
    __statusline() {
        local status=$?
        STATUSLINE_EXIT=$status "$HOME/.grok/statusline.sh" </dev/null
        return "$status"
    }
    case ";${PROMPT_COMMAND:-};" in
        *";__statusline;"*) ;;
        *) PROMPT_COMMAND="${PROMPT_COMMAND:+$PROMPT_COMMAND; }__statusline" ;;
    esac
fi
# <<< harnessbar statusline <<<
BLOCK

mv "$tmp" "$rc"
echo "installed harnessbar statusline in $rc"
