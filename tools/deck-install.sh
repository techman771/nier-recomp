#!/bin/sh
# Sets the port up on a Steam Deck (or another Linux with Steam and Proton). In Desktop Mode, open
# this folder in Dolphin, right-click an empty spot > Open Terminal Here, and type:
#
#     bash deck-install.sh
#
# It asks for your own copy of NieR (a folder or a disc image), copies it here, builds the game's
# code from it and tells you how to start the game from Steam. deck_install.py beside this file
# does the work and says more about each step; its options (--game, --dlc, ...) can be given here.
here=$(cd "$(dirname "$0")" && pwd)
if ! command -v python3 >/dev/null 2>&1; then
    echo "python3 was not found; it is part of SteamOS and of most Linux systems." >&2
    exit 1
fi
exec python3 "$here/deck_install.py" "$@"
