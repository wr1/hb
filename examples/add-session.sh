#!/usr/bin/env sh
# Register or update a harness session for hb.
# Usage: examples/add-session.sh <harness> <id> [active|done] [role] [label]
set -eu

if [ "$#" -lt 2 ]; then
    echo "usage: $0 <harness> <id> [active|done] [role] [label]" >&2
    exit 2
fi

harness=$1
id=$2
status=${3:-active}
role=${4:-p}
label=${5:-}

root=${HB_STATE_DIR:-${XDG_STATE_HOME:-$HOME/.local/state}/harnessbar}
dir="$root/sessions"
mkdir -p "$dir"
tmp="$dir/.$harness-$id.$$.tmp"
cat > "$tmp" <<EOF
harness=$harness
id=$id
role=$role
status=$status
label=$label
EOF
mv "$tmp" "$dir/$harness-$id.session"
