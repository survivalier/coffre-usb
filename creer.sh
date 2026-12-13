#!/bin/sh
cd "$(dirname "$0")"
# recompile à chaque lancement : jamais d'ancien outil
mkdir -p bin && gcc -O2 -Wall -Wno-unused-function -o bin/coffre-creer src/creer.c -lsodium || exit 1
exec app/node_modules/.bin/electron --ozone-platform=x11 creer
