set -g fish_greeting
if status is-login; and test -z "$WAYLAND_DISPLAY"; and isatty stdin
    if set -q TINYHAT_ORBITON
        exec /usr/lib/tinyhat/orbiton-session
    end
    if tinyhat-session-failed; and test -e /etc/tinyhat/login-required; and not set -q TINYHAT_DESKTOP; and not contains tinyhat.fish (string split " " </proc/cmdline)
        exec tinyhat-session
    end
end
if status is-interactive; and set -q TINYHAT_KMSCON
    bind alt-W exit
end
