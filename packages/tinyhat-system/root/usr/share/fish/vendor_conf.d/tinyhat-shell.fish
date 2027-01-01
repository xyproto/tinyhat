set -g fish_greeting

set -q BROWSER; or set -gx BROWSER /usr/bin/tinysurf
set -q EDITOR; or set -gx EDITOR /usr/bin/o
set -q MANPAGER; or set -gx MANPAGER /usr/bin/o
if test "$TERM" = linux
    set -e O_THEME
else if set -q WAYLAND_DISPLAY
    set -q O_THEME; or set -gx O_THEME xoria
end

# OpenWatcom
set -gx WATCOM /usr/lib/watcom
set -gx INCLUDE $WATCOM/h
contains -- $WATCOM/bin $PATH; or set -a PATH $WATCOM/bin

# DosBox and emulators
set -gx DOSBOX_CONF /etc/tinyhat/dosbox-x.conf:/run/tinyhat-bench/dosbox-x.conf
set -gx PVSNESLIB_HOME /usr/share/pvsneslib
contains -- $PVSNESLIB_HOME/devkitsnes/bin $PATH; or set -a PATH $PVSNESLIB_HOME/devkitsnes/bin

if test -d ~/.local/bin; and not contains -- ~/.local/bin $PATH
    set -p PATH ~/.local/bin
end

status is-interactive; or return

function __history_previous_command
    switch (commandline -t)
        case "!"
            commandline -t $history[1]
            commandline -f repaint
        case "*"
            commandline -i !
    end
end

function __history_previous_command_arguments
    switch (commandline -t)
        case "!"
            commandline -t ""
            commandline -f history-token-search-backward
        case "*"
            commandline -i '$'
    end
end

bind ! __history_previous_command
bind '$' __history_previous_command_arguments

function history
    if set -q argv[1]
        builtin history $argv
    else
        builtin history --show-time='%F %T '
    end
end

function backup --argument filename
    cp $filename $filename.bak
end

function copy
    if test (count $argv) = 2; and test -d "$argv[1]"
        command cp -r (string trim -r -c / -- $argv[1]) $argv[2]
    else
        command cp $argv
    end
end

alias ls='command ls --color=auto --group-directories-first'
alias la='command ls -A --color=auto --group-directories-first'
alias ll='command ls -l --color=auto --group-directories-first'
alias l.="command ls -A | grep -e '^\.'"
alias lss='command ls --color=auto -N -F -ralS'
alias lsd='command ls --color=auto -N -F -ralt'
alias tarnow='tar acf '
alias untar='tar xvf '
alias psmem='ps auxf | sort -nr -k 4'
alias psmem10='ps auxf | sort -nr -k 4 | head -10'
alias ..='cd ..'
alias ...='cd ../..'
alias ....='cd ../../..'
alias .....='cd ../../../..'
alias grep='grep --color=auto'
alias mv='mv -i'

alias neofetch='fastfetch'

alias update='doas tipi upgrade'
alias p='doas tinyionice tipi upgrade'
alias psearch='tipi search'
alias pinfo='tipi info'
alias plist='tipi files'
alias pclean='doas tipi clean'

function cleanup --description 'Remove packages that nothing needs any more'
    doas tipi autoremove
end

function wget --description 'Download files with curl (wget -O, -q, -c and several URLs)'
    set -l opts -fL --retry 3
    set -l out
    set -l urls
    set -l i 1
    while test $i -le (count $argv)
        set -l a $argv[$i]
        switch $a
            case -O --output-document
                set i (math $i + 1)
                set out $argv[$i]
            case '-O?*'
                set out (string sub -s 3 -- $a)
            case '--output-document=*'
                set out (string replace -- --output-document= '' $a)
            case -q --quiet
                set -a opts -s
            case -nv --no-verbose
                set -a opts -sS
            case -c --continue
                set -a opts -C -
            case '-*'
                echo "wget: $a is not supported here, use curl directly" >&2
                return 2
            case '*'
                set -a urls $a
        end
        set i (math $i + 1)
    end
    if not set -q urls[1]
        echo 'usage: wget [-q] [-c] [-O FILE] URL...' >&2
        return 2
    end
    if test -z "$out"
        command curl $opts --remote-name-all -- $urls
    else if test "$out" = -
        command curl $opts -- $urls
    else
        command curl $opts -- $urls >$out
    end
end

function ssh --description 'ssh, with a TERM that machines without foot\'s terminfo know'
    if test "$TERM" = foot
        TERM=xterm-256color command ssh $argv
    else
        command ssh $argv
    end
end
alias host='drill'
alias nslookup='drill'

function dig --description 'Look up names with drill (dig [+short] [@SERVER] [-x] NAME [TYPE])'
    set -l args (string match -v -- '+*' $argv)
    if contains -- +short $argv
        command drill $args | awk '/^;; ANSWER SECTION/ { a = 1; next } /^;;/ { a = 0 } a && NF > 4 { $1 = $2 = $3 = $4 = ""; sub(/^ +/, ""); print }'
    else
        command drill $args
    end
end

function ssh-keygen --description 'Create SSH keys with dropbearkey (ssh-keygen [-t TYPE] [-b BITS] [-C COMMENT] [-f FILE], -y, -l or -R HOST)'
    argparse -n ssh-keygen 't=' 'b=' 'C=' 'f=' 'N=' 'R=' y l q -- $argv
    or return
    if set -q _flag_R
        set -l known ~/.ssh/known_hosts
        test -f $known; or return 0
        set -l kept (awk -v h="$_flag_R" '{ n = split($1, a, ","); for (i = 1; i <= n; i++) if (a[i] == h) next; print }' $known | string collect -N)
        printf '%s' "$kept" >$known
        echo "$_flag_R is no longer in $known"
        return
    end
    if test -n "$_flag_N"
        echo 'ssh-keygen: keys with a passphrase are not supported by dropbear' >&2
        return 2
    end
    set -q _flag_f; or set -l _flag_f ~/.ssh/id_dropbear
    if set -q _flag_l
        command dropbearkey -y -f $_flag_f | string match 'Fingerprint*'
        return
    end
    if set -q _flag_y
        command dropbearkey -y -f $_flag_f | string match -r '^(?:ssh|ecdsa|sk)-.*'
        return
    end
    if test -e $_flag_f
        echo "$_flag_f already exists:"
        command dropbearkey -y -f $_flag_f
        return 1
    end
    set -q _flag_t; or set -l _flag_t ed25519
    set -q _flag_C; or set -l _flag_C "$USER@$hostname"
    set -l bits
    set -q _flag_b; and test $_flag_t != ed25519; and set bits -s $_flag_b
    mkdir -p -m 700 (path dirname -- $_flag_f)
    command dropbearkey -t $_flag_t $bits -C $_flag_C -f $_flag_f
    or return
    test -e $_flag_f.pub; or command dropbearkey -y -f $_flag_f | string match -r '^(?:ssh|ecdsa|sk)-.*' >$_flag_f.pub
end

function ssh-copy-id --description 'Allow logging in to a machine with your SSH key (ssh-copy-id [-i FILE] [-p PORT] [USER@]HOST)'
    argparse -n ssh-copy-id 'i=' 'p=' -- $argv
    or return
    if test (count $argv) -ne 1
        echo 'usage: ssh-copy-id [-i FILE] [-p PORT] [USER@]HOST' >&2
        return 2
    end
    set -q _flag_i; or set -l _flag_i ~/.ssh/id_dropbear
    set -l key (string replace -r '\.pub$' '' -- $_flag_i)
    if not test -e $key
        echo "There is no key in $key yet. One can be created with: ssh-keygen" >&2
        return 1
    end
    set -l port
    set -q _flag_p; and set port -p $_flag_p
    command dropbearkey -y -f $key | string match -r '^(?:ssh|ecdsa|sk)-.*' |
        ssh $port $argv 'sh -c \'umask 077; mkdir -p .ssh && read -r k && { grep -qxF "$k" .ssh/authorized_keys 2>/dev/null || echo "$k" >> .ssh/authorized_keys; }\''
    and echo "$argv accepts the key now."
end

alias fixpacman='doas rm /var/lib/pacman/db.lck'

alias jctl='journalctl -p 3 -xb'

alias s='git status'
alias d='git diff'
alias gd='git diff --cached'

alias week='date +%V'
alias ukenr='date +%V'

function __dos_args
    string match -rv '^/[A-Za-z?]$' -- $argv
end

function dir --description 'List files (DOS: DIR)'
    command ls -l --color=auto --group-directories-first (__dos_args $argv)
end

function del --description 'Delete files (DOS: DEL)'
    command rm -I (__dos_args $argv)
end

function deltree --description 'Delete a directory and everything in it (DOS: DELTREE)'
    command rm -rI (__dos_args $argv)
end

function tree --description 'Show the directory tree (DOS: TREE)'
    set -l dirs (__dos_args $argv)
    set -q dirs[1]; or set dirs .
    for d in $dirs
        find $d -not -path '*/.*' | sort | sed -e 's|[^/]*/|  |g'
    end
end

function ver --description 'Show the system version (DOS: VER)'
    set -l name Tiny Hat
    set -l v (string replace -rf '^VERSION="?([^"]*)"?$' '$1' </etc/os-release)
    set -l id (string replace -rf '^VARIANT_ID="?([^"]*)"?$' '$1' </etc/os-release)
    set -q v[1]; and set -a name $v
    set -q id[1]; and set -a name "($id)"
    echo "$name on Linux $(uname -r), $(uname -m) CPU"
end

alias cls='clear'
alias edit='o'
alias sl='/usr/bin/sl -a -d -e -w -3'
alias md='mkdir -p'
alias mtr='doas mtr'
alias rd='rmdir'
alias ren='mv -i'
alias move='mv -i'
alias xcopy='cp -r'
alias mem='free -h'
alias cd..='cd ..'

function help --description 'DOS commands and their Linux names'
    set -l c (set_color 7dcfff) (set_color normal)
    printf '%sDOS%s          %sLinux%s        What it does
' $c[1] $c[2] $c[1] $c[2]
    printf '%-12s %-12s %s
' \
        dir ls 'list files' \
        cd cd 'change directory (cd .. goes up, cd alone goes home)' \
        'type file' 'cat file' 'show a text file' \
        'copy a b' 'cp a b' 'copy files' \
        'xcopy a b' 'cp -r a b' 'copy a directory' \
        'move a b' 'mv a b' 'move or rename' \
        'ren a b' 'mv a b' rename \
        'del file' 'rm file' 'delete files' \
        'deltree dir' 'rm -r dir' 'delete a directory and its contents' \
        'md dir' 'mkdir dir' 'make a directory' \
        'rd dir' 'rmdir dir' 'remove an empty directory' \
        cls clear 'clear the screen' \
        'edit file' 'o file' 'edit a text file (Ctrl+S saves, Ctrl+Q quits)' \
        tree find 'show the directory tree' \
        mem 'free -h' 'show memory use' \
        ver 'uname -a' 'show the system version'
    echo
    echo 'Paths use / instead of \\ and names are case sensitive. USB sticks and CDs are in /media.'
    echo 'Tab completes names, Up repeats commands, and "man ls" explains any command.'
end

if type -q o; and type -q fastfetch
    set -l nohelp (set -q XDG_CONFIG_HOME; and echo $XDG_CONFIG_HOME; or echo ~/.config)/tinyhat/no-first-help
    set -l seen (set -q XDG_STATE_HOME; and echo $XDG_STATE_HOME; or echo ~/.local/state)/tinyhat/fastfetch-seen
    if not test -e $nohelp; and not test -e $seen; and mkdir -p (path dirname $seen); and touch $seen
        if test (tput cols 2>/dev/null; or echo 80) -lt 80
            fastfetch --logo none
        else
            fastfetch
        end
    else
        o --upsie
    end
end
