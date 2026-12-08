#!/bin/sh
# Launcher (Steam, a desktop): runs the game from its own folder, where its settings and saves are kept.
cd "$(dirname "$0")" && exec ./VirtuaFighter4 "$@"
