set -g fish_greeting
if status is-login; and test -z "$WAYLAND_DISPLAY"; and test -z "$TINYHAT_SESSION_STOPPED"; and test "$XDG_VTNR" = 1; and not contains tinyhat.fish (string split " " </proc/cmdline)
    exec tinyhat-session
end
