[ -n "$BROWSER" ] || export BROWSER=/usr/bin/tinysurf
if command -v o > /dev/null; then
  tinyhat_editor=/usr/bin/o
else
  tinyhat_editor=/usr/bin/tinyhat-edit
fi
[ -n "$EDITOR" ] || export EDITOR=$tinyhat_editor
[ -n "$MANPAGER" ] || ! command -v o > /dev/null || export MANPAGER=/usr/bin/o
if [ "$TERM" = linux ]; then
  unset O_THEME
elif [ -n "$WAYLAND_DISPLAY" ]; then
  [ -n "$O_THEME" ] || export O_THEME=xoria
fi

export WATCOM=/usr/lib/watcom
export INCLUDE=$WATCOM/h
case ":$PATH:" in *":$WATCOM/bin:"*) ;; *) PATH=$PATH:$WATCOM/bin ;; esac

export DOSBOX_CONF=/etc/tinyhat/dosbox-x.conf:/run/tinyhat-bench/dosbox-x.conf
export PVSNESLIB_HOME=/usr/share/pvsneslib
case ":$PATH:" in *":$PVSNESLIB_HOME/devkitsnes/bin:"*) ;; *) PATH=$PATH:$PVSNESLIB_HOME/devkitsnes/bin ;; esac

if [ -d "$HOME/.local/bin" ]; then
  case ":$PATH:" in *":$HOME/.local/bin:"*) ;; *) PATH=$HOME/.local/bin:$PATH ;; esac
fi
export PATH

HISTTIMEFORMAT='%F %T '

backup() {
  cp "$1" "$1.bak"
}

copy() {
  if [ $# -eq 2 ] && [ -d "$1" ]; then
    command cp -r "${1%/}" "$2"
  else
    command cp "$@"
  fi
}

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
alias cleanup='doas tipi autoremove'

wget() {
  local opts=(-fL --retry 3) out= urls=() a
  while [ $# -gt 0 ]; do
    a=$1
    case $a in
      -O | --output-document)
        shift
        out=$1
        ;;
      -O?*) out=${a#-O} ;;
      --output-document=*) out=${a#--output-document=} ;;
      -q | --quiet) opts+=(-s) ;;
      -nv | --no-verbose) opts+=(-sS) ;;
      -c | --continue) opts+=(-C -) ;;
      -*)
        echo "wget: $a is not supported here, use curl directly" >&2
        return 2
        ;;
      *) urls+=("$a") ;;
    esac
    shift
  done
  if [ ${#urls[@]} -eq 0 ]; then
    echo 'usage: wget [-q] [-c] [-O FILE] URL...' >&2
    return 2
  fi
  if [ -z "$out" ]; then
    command curl "${opts[@]}" --remote-name-all -- "${urls[@]}"
  elif [ "$out" = - ]; then
    command curl "${opts[@]}" -- "${urls[@]}"
  else
    command curl "${opts[@]}" -- "${urls[@]}" > "$out"
  fi
}

ssh() {
  if [ "$TERM" = foot ]; then
    TERM=xterm-256color command ssh "$@"
  else
    command ssh "$@"
  fi
}

alias fixpacman='doas rm /var/lib/pacman/db.lck'
alias jctl='journalctl -p 3 -xb'
alias s='git status'
alias d='git diff'
alias gd='git diff --cached'
alias week='date +%V'
alias ukenr='date +%V'

tinyhat_dos_args() {
  local a
  for a in "$@"; do
    [[ $a =~ ^/[A-Za-z?]$ ]] || printf '%s\n' "$a"
  done
}

dir() {
  local args
  mapfile -t args < <(tinyhat_dos_args "$@")
  command ls -l --color=auto --group-directories-first "${args[@]}"
}

del() {
  local args
  mapfile -t args < <(tinyhat_dos_args "$@")
  command rm -I "${args[@]}"
}

deltree() {
  local args
  mapfile -t args < <(tinyhat_dos_args "$@")
  command rm -rI "${args[@]}"
}

tree() {
  local dirs d
  mapfile -t dirs < <(tinyhat_dos_args "$@")
  [ ${#dirs[@]} -gt 0 ] || dirs=(.)
  for d in "${dirs[@]}"; do
    find "$d" -not -path '*/.*' | sort | sed -e 's|[^/]*/|  |g'
  done
}

ver() {
  (
    . /etc/os-release
    echo "Tiny Hat${VERSION:+ $VERSION}${VARIANT_ID:+ ($VARIANT_ID)} on Linux $(uname -r), $(uname -m) CPU"
  )
}

alias cls='clear'
alias edit=$tinyhat_editor
alias sl='/usr/bin/sl -a -d -e -w -3'
alias md='mkdir -p'
alias mtr='doas mtr'
alias rd='rmdir'
alias ren='mv -i'
alias move='mv -i'
alias xcopy='cp -r'
alias mem='free -h'
alias cd..='cd ..'

help() {
  if [ $# -gt 0 ]; then
    builtin help "$@"
    return
  fi
  printf '\033[38;2;125;207;255mDOS\033[0m          \033[38;2;125;207;255mLinux\033[0m        What it does\n'
  printf '%-12s %-12s %s\n' \
    'dir' 'ls' 'list files' \
    'cd' 'cd' 'change directory (cd .. goes up, cd alone goes home)' \
    'type file' 'cat file' 'show a text file' \
    'copy a b' 'cp a b' 'copy files' \
    'xcopy a b' 'cp -r a b' 'copy a directory' \
    'move a b' 'mv a b' 'move or rename' \
    'ren a b' 'mv a b' 'rename' \
    'del file' 'rm file' 'delete files' \
    'deltree dir' 'rm -r dir' 'delete a directory and its contents' \
    'md dir' 'mkdir dir' 'make a directory' \
    'rd dir' 'rmdir dir' 'remove an empty directory' \
    'cls' 'clear' 'clear the screen' \
    "edit file" "${tinyhat_editor##*/} file" 'edit a text file' \
    'tree' 'find' 'show the directory tree' \
    'mem' 'free -h' 'show memory use' \
    'ver' 'uname -a' 'show the system version'
  echo
  echo 'Paths use / instead of \ and names are case sensitive. USB sticks and CDs are in /media.'
  echo 'Tab completes names, Up repeats commands, and "man ls" explains any command.'
}

if command -v fastfetch > /dev/null; then
  tinyhat_seen=${XDG_STATE_HOME:-$HOME/.local/state}/tinyhat/fastfetch-seen
  if [ ! -e "${XDG_CONFIG_HOME:-$HOME/.config}/tinyhat/no-first-help" ] && [ ! -e "$tinyhat_seen" ] && mkdir -p "${tinyhat_seen%/*}" && : > "$tinyhat_seen"; then
    if [ "$(tput cols 2> /dev/null || echo 80)" -lt 80 ]; then
      fastfetch --logo none
    else
      fastfetch
    fi
  elif command -v o > /dev/null; then
    o --upsie
  fi
  unset tinyhat_seen
fi
