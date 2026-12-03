if [ -z "$WAYLAND_DISPLAY" ] && [ -z "$TINYHAT_SESSION_STOPPED" ] && [ "$XDG_VTNR" = 1 ] && ! grep -qw tinyhat.fish /proc/cmdline; then
	exec tinyhat-session
fi
