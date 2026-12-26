#!/usr/bin/env bash
# Run on the laptop. Synchronize the Pi first, then open the Flutter GUI.
set -euo pipefail

pi_host=root@10.42.0.3
gui_dir=$(cd -- "$(dirname -- "$0")/../gui/phonostethos_gui" && pwd)
gui_mode=${1:-open}
if [[ "$gui_mode" != open && "$gui_mode" != --sync-only ]]; then
    printf 'Uso: %s [--sync-only]\n' "${0##*/}" >&2
    exit 2
fi

control_dir=$(mktemp -d)
control_socket=$control_dir/ssh
ssh_args=(-o ConnectTimeout=5 -o StrictHostKeyChecking=yes -S "$control_socket")
if [[ -n ${PHONO_SSH_KEY:-} ]]; then
    ssh_args+=(-i "$PHONO_SSH_KEY" -o IdentitiesOnly=yes)
fi
close_session() {
    ssh -S "$control_socket" -O exit "$pi_host" >/dev/null 2>&1 || true
    rmdir "$control_dir" 2>/dev/null || true
}
trap close_session EXIT

# Authenticate first so time spent typing a password does not offset the clock.
ssh "${ssh_args[@]}" -fMN "$pi_host"
pi_time=$(ssh "${ssh_args[@]}" "$pi_host" 'date +%s')
laptop_time=$(date +%s)
offset=$((laptop_time - pi_time))

if (( offset > 2 || offset < -2 )); then
    printf 'A acertar o relógio da Raspberry Pi.\n'
    ssh "${ssh_args[@]}" "$pi_host" "date -u -s '@$(date +%s)'"
fi
pi_time=$(ssh "${ssh_args[@]}" "$pi_host" 'date +%s')
offset=$(($(date +%s) - pi_time))
if (( offset > 2 || offset < -2 )); then
    printf 'A hora da Pi ficou com uma diferença de %s segundos.\n' "$offset" >&2
    exit 1
fi
printf 'Hora da Pi: %s\n' "$(date -d "@$pi_time" '+%Y-%m-%d %H:%M:%S %Z')"
close_session
trap - EXIT

if [[ "$gui_mode" == open ]]; then
    cd "$gui_dir"
    exec flutter run -d linux
fi
