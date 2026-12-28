#!/bin/sh
# Makes "osci-motion" work in a terminal: a link to the app in /usr/local/bin,
# which macOS already looks in. Never fails the install.
app="/Applications/osci-motion.app/Contents/MacOS/osci-motion"
link="/usr/local/bin/osci-motion"

[ -x "$app" ] || exit 0
# Anything of that name that isn't a link is somebody else's.
if [ -e "$link" ] && [ ! -L "$link" ]; then exit 0; fi
mkdir -p /usr/local/bin && ln -sfn "$app" "$link"
exit 0
