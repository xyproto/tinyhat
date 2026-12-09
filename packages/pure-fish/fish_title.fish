function fish_title --description 'Set the title to the running command, or the current folder'
    set --local command (status current-command 2>/dev/null)[1]
    if test -n "$command" -a "$command" != fish
        echo -- $command
    else
        echo -- (prompt_pwd)
    end
end
