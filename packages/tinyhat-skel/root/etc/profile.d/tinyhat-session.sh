if [ -z "$WAYLAND_DISPLAY" ] && [ -z "${TINYHAT_DESKTOP-}" ] && [ -t 0 ]; then
	[ -n "${TINYHAT_ORBITON-}" ] && exec /usr/lib/tinyhat/orbiton-session
	if tinyhat-session-failed && [ -e /etc/tinyhat/login-required ] && ! grep -qw tinyhat.fish /proc/cmdline; then
		exec tinyhat-session
	fi
fi
