#!/bin/sh
# Wrapper to launch Nautilus with nautilus-swipe gesture support.
# Used by .desktop and D-Bus service overrides to ensure LD_PRELOAD
# is applied regardless of how Nautilus is activated.
#
# The @@LIB_PATH@@ placeholder is replaced with the actual library
# path during installation by setup.sh / make install.

LIB="@@LIB_PATH@@"

if [ -f "$LIB" ]; then
    export LD_PRELOAD="$LIB${LD_PRELOAD:+:$LD_PRELOAD}"
fi

exec /usr/bin/nautilus "$@"
