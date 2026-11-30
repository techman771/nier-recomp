#!/bin/sh
# Steam Deck launcher for the game under Proton. Steam launch options:
#
#     "/path/to/NieR-Recomp/deck-launch.sh" %command%
#
# What it does, and why:
#
# 1. Holds the GPU at a fixed clock while the game is running. Left to itself SteamOS moves the
#    Deck's GPU between 200 and about 1040 MHz under this game (the GPU is idle for part of every
#    frame, waiting for the game's CPU work, so it is clocked down and up again all the time), and
#    the frames that catch it on the way up come late: 60 fps with a slight judder. At a fixed
#    clock the judder goes. The default is 1300 MHz, which the recommended settings (720p with
#    FSR 3.1, 60 fps) need; 1600 brought nothing more there: the GPU's work took as long, the Deck
#    ran hotter and the CPU was slowed. Without upscaling 1100 is enough, about what the automatic
#    setting reaches anyway, and the Deck then draws a little less than on automatic (7.8 W
#    against 8.6 in the same scene). The clock is set through steamosctl, the same service the
#    Performance menu's "Manual GPU Clock" uses, and what was set before is put back when the
#    game exits. NIER_GPU_CLOCK=<MHz> asks for another clock, NIER_GPU_CLOCK=max for the highest
#    the device allows, NIER_GPU_CLOCK=auto leaves the setting alone.
#
# 2. Makes Proton load the d3dcompiler_47.dll shipped beside nier.exe (Wine's own cannot compile
#    the game's shaders: only videos would draw).
#
# 3. Carries out an update the player accepted in the game. The game cannot do it itself under
#    Proton (the game's code is built with Linux tools here), so it writes update/request.txt and
#    shows what is written to update/status.txt. While the game runs this script looks for that
#    request once a second and hands it to deck_install.py (--update-requested), which downloads
#    and checks the release and has the new version's own deck_install.py make it ready in
#    update/new; the game then closes itself. Once it has gone, the new version's script puts
#    the new files in place (--apply-update) and the game is started again, here, with the same
#    command. What the scripts say is kept in recomp/update.log. If the game is closed before
#    the update is ready, the work is stopped and what it made is removed. This part must go on
#    working with every later version: what a later version needs done differently, its own
#    deck_install.py does. NIER_NO_UPDATE_WATCH=1 leaves all of this out.
#
# Without steamosctl (another Linux, an older SteamOS) the first step is left out.
#
# Settings can be kept in a file beside this script instead of in the launch options:
# deck-launch.env, lines such as   export NIER_GPU_CLOCK=1100   (read by the shell before anything
# else here; an update leaves the file alone).

if [ -f "$(dirname "$0")/deck-launch.env" ]; then . "$(dirname "$0")/deck-launch.env"; fi

clock=${NIER_GPU_CLOCK:-1300}
restore=

value() { sed -n 's/^[^:]*: *//p' | head -n 1; }   # "GPU performance level: auto" -> "auto"

if [ "$clock" != auto ] && command -v steamosctl >/dev/null 2>&1; then
    level_before=$(steamosctl get-gpu-performance-level 2>/dev/null | value)
    clock_before=$(steamosctl get-manual-gpu-clock 2>/dev/null | value)
    highest=$(steamosctl get-manual-gpu-clock-max 2>/dev/null | value)
    [ "$clock" = max ] && clock=$highest
    case "$clock" in ''|*[!0-9]*) clock= ;; esac
    case "$highest" in ''|*[!0-9]*) ;; *) [ -n "$clock" ] && [ "$clock" -gt "$highest" ] && clock=$highest ;; esac
    if [ -n "$level_before" ] && [ -n "$clock" ]; then
        if steamosctl set-gpu-performance-level manual >/dev/null 2>&1 && steamosctl set-manual-gpu-clock "$clock" >/dev/null 2>&1; then
            restore=yes
            echo "deck-launch: GPU clock $clock MHz while the game runs (was: $level_before${clock_before:+, $clock_before MHz})" >&2
        else
            steamosctl set-gpu-performance-level "$level_before" >/dev/null 2>&1
        fi
    fi
fi

put_back() {
    [ -n "$restore" ] || return 0
    restore=
    if [ "$level_before" = manual ]; then
        case "$clock_before" in ''|*[!0-9]*) ;; *) steamosctl set-manual-gpu-clock "$clock_before" >/dev/null 2>&1 ;; esac
    else
        steamosctl set-gpu-performance-level "$level_before" >/dev/null 2>&1
    fi
}
here=$(cd "$(dirname "$0")" && pwd)
update="$here/update"
watcher=

# Waits for the game's request and has it answered; ends when that is done.
watch_for_update() {
    while :; do
        if [ -f "$update/request.txt" ]; then
            if command -v python3 >/dev/null 2>&1 && [ -f "$here/deck_install.py" ]; then
                # (Without what Steam adds to its own programs' surroundings: its older libraries and its
                # overlay are not for the system's python or for the compiler.)
                env -u LD_PRELOAD -u LD_LIBRARY_PATH python3 "$here/deck_install.py" --update-requested >"$here/recomp/update.log" 2>&1
            else
                echo "ERROR: python3 or deck_install.py was not found, so the update cannot be done here" >>"$update/status.txt"
            fi
            return
        fi
        sleep 1
    done
}

# Stops the watcher and an update that is not ready, and removes what that update had made.
stop_update() {
    [ -n "$watcher" ] && kill "$watcher" 2>/dev/null
    watcher=
    if [ -f "$update/updater.pid" ]; then
        # (Only if that process is still the updater: the file may be left from before a restart.)
        group=$(cat "$update/updater.pid" 2>/dev/null)
        case "$group" in
            ''|*[!0-9]*) ;;
            *) grep -q deck_install.py "/proc/$group/cmdline" 2>/dev/null && kill -TERM -- "-$group" 2>/dev/null ;;
        esac
    fi
    if [ -n "$here" ] && [ -d "$update" ]; then
        rm -rf "$update/new"
        rm -f "$update/request.txt" "$update/ready.txt" "$update/updater.pid" "$update/package.zip"
    fi
}

trap put_back EXIT
trap 'stop_update; put_back; exit 143' INT TERM HUP

export WINEDLLOVERRIDES="d3dcompiler_47=n,b${WINEDLLOVERRIDES:+;$WINEDLLOVERRIDES}"
while :; do
    if [ -z "$NIER_NO_UPDATE_WATCH" ] && [ -d "$here/recomp" ]; then
        stop_update   # (what a start that was cut short may have left)
        watch_for_update &
        watcher=$!
    fi
    "$@"
    status=$?
    if [ -n "$watcher" ] && [ -f "$update/ready.txt" ] && [ -f "$update/new/deck_install.py" ]; then
        # The game closed for its update: the new version's files in, and the game again (whichever
        # version is there now).
        wait "$watcher" 2>/dev/null
        watcher=
        env -u LD_PRELOAD -u LD_LIBRARY_PATH python3 "$update/new/deck_install.py" --apply-update "$here" >>"$here/recomp/update.log" 2>&1
        rm -f "$update/ready.txt"
        continue
    fi
    [ -n "$watcher" ] && stop_update
    break
done
put_back
exit $status
