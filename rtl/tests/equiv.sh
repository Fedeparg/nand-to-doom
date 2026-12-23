#!/usr/bin/env bash
# equiv.sh NHDL CYCLES ENTRY...   ENTRY = file:Module[:PARAM=VALUE]..., file relative to rtl/ without .nhdl
# Compares the gate-level and the fast simulator on each module under random stimulus.
set -euo pipefail
cd "$(dirname "$0")/.."
nhdl=$1
cycles=$2
shift 2
for entry in "$@"; do
    IFS=: read -ra part <<<"$entry"
    args=("${part[0]}.nhdl" --top "${part[1]}" --cycles "$cycles")
    for param in "${part[@]:2}"; do
        args+=(-P "$param")
    done
    [ ${#part[@]} -le 2 ] || echo "with ${part[*]:2}:"
    "$nhdl" equiv "${args[@]}"
done
