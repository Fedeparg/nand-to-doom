#!/usr/bin/env bash
# equiv.sh NHDL CYCLES ENTRY...   ENTRY = file:Module[:PARAM=VALUE], file relative to rtl/ without .nhdl
# Compares the gate-level and the fast simulator on each module under random stimulus.
set -euo pipefail
cd "$(dirname "$0")/.."
nhdl=$1
cycles=$2
shift 2
for entry in "$@"; do
    IFS=: read -r file top param <<<"$entry"
    args=("$file.nhdl" --top "$top" --cycles "$cycles")
    if [ -n "$param" ]; then
        args+=(-P "$param")
    fi
    "$nhdl" equiv "${args[@]}"
done
