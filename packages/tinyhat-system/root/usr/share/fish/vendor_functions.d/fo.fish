function fo --description 'Open the files whose path ends with the given text in o (searching from here, skipping .git)'
    find . -type f -wholename "*$argv[1]" -not -path './.git/*' -exec /usr/bin/o {} $argv[2..] \;
end
