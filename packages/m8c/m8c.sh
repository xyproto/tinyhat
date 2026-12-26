#!/bin/sh
conf=${XDG_DATA_HOME:-$HOME/.local/share}/m8c/config.ini
if [ ! -e "$conf" ] && [ -d "${DEVICETREE:-/sys/firmware/devicetree/base}" ] &&
	read -r width _ 2>/dev/null <"${XDG_RUNTIME_DIR:-/nonexistent}/tinyhat-usable" && [ "$width" -le 640 ]; then
	mkdir -p "${conf%/*}" && printf '[graphics]\nfullscreen=true\n[gamepad]\ngamepad_analog_invert=false\n' >"$conf"
fi
exec /usr/lib/m8c/m8c "$@"
