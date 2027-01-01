#!/bin/sh
conf=${XDG_DATA_HOME:-$HOME/.local/share}/m8c/config.ini
tree=${DEVICETREE:-/sys/firmware/devicetree/base}
if [ ! -e "$conf" ] && [ -d "$tree" ] &&
	read -r width _ 2>/dev/null <"${XDG_RUNTIME_DIR:-/nonexistent}/tinyhat/state/display" && [ "$width" -le 640 ]; then
	pad=
	case $(tr -d '\0' 2>/dev/null <"$tree/model") in
	*RG351*) pad='gamepad_opt=0\ngamepad_edit=1\ngamepad_analog_threshold=16000\ngamepad_analog_axis_select=-1\ngamepad_analog_axis_start=-1\n' ;;
	esac
	mkdir -p "${conf%/*}" && printf "[graphics]\nfullscreen=true\n[gamepad]\ngamepad_analog_invert=false\n$pad" >"$conf"
fi
exec /usr/lib/m8c/m8c "$@"
