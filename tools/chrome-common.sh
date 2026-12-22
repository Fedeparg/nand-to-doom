# Shared by tools/chrome-shot and tools/chrome-dump (sourced, not executed).
# CHROME_TIMEOUT (60 s) bounds each run; CHROME_SIZE (1280,800) sets the window;
# CHROME_NO_SANDBOX=1 is only for hosts where the sandbox cannot start.

wait_ms=5000

# page_url <url-or-file>
page_url() {
    case $1 in
    *://* | data:* | about:*) printf '%s\n' "$1" ;;
    *)
        [ -f "$1" ] || { echo "$0: no such file: $1" >&2; return 2; }
        python3 -I -c 'import pathlib,sys; print(pathlib.Path(sys.argv[1]).resolve().as_uri())' "$1"
        ;;
    esac
}

# run_chrome <chrome-args...>: stdout is Chrome's; its stderr is kept in
# $work/stderr and shown only if the run fails.
run_chrome() {
    local flags=(--headless=new --disable-gpu --disable-dev-shm-usage
        --no-first-run --no-default-browser-check --disable-extensions
        --disable-background-networking --disable-component-update --disable-sync
        --disable-breakpad --mute-audio --hide-scrollbars
        --password-store=basic --use-mock-keychain
        --user-data-dir="$work/profile" --disk-cache-size=1048576
        --renderer-process-limit=2 --js-flags=--max-old-space-size=512
        --window-size="${CHROME_SIZE:-1280,800}"
        --virtual-time-budget="$wait_ms" --run-all-compositor-stages-before-draw)
    [ "${CHROME_NO_SANDBOX:-0}" = 1 ] && flags+=(--no-sandbox)
    # A headless start occasionally hangs; a timed-out run is retried once with a
    # fresh profile. Output is buffered so a failed try prints nothing.
    local status try
    for try in 1 2; do
        status=0
        rm -rf "$work/profile"
        timeout -k 5 "${CHROME_TIMEOUT:-60}" google-chrome "${flags[@]}" "$@" \
            >"$work/stdout" 2>"$work/stderr" || status=$?
        [ "$status" -eq 124 ] && [ "$try" -eq 1 ] || break
        echo "$0: google-chrome timed out, retrying" >&2
    done
    if [ "$status" -ne 0 ]; then
        echo "$0: google-chrome failed with status $status" >&2
        tail -20 "$work/stderr" >&2
        return "$status"
    fi
    cat "$work/stdout"
}

work=$(mktemp -d)
# Chrome helpers may still be writing the profile for a moment after exit.
trap 'rm -rf "$work" 2>/dev/null || { sleep 1; rm -rf "$work"; }' EXIT
