function ag --description 'Search like ag (The Silver Searcher), using rg'
    if command -q ag
        command ag $argv
        return
    end
    if not command -q rg
        echo 'ag: rg (ripgrep) is not installed' >&2
        return 2
    end
    set -l opts --smart-case --no-require-git --line-number
    set -l fileregex
    set -l listregex
    set -l listonly 0
    set -l rest
    test -r ~/.agignore; and set -a opts --ignore-file ~/.agignore
    while set -q argv[1]
        set -l a $argv[1]
        set -e argv[1]
        switch $a
            case --
                set -a rest $argv
                set argv
            case -G --file-search-regex
                set fileregex $argv[1]
                set -e argv[1]
            case '-G*'
                set fileregex (string sub -s 3 -- $a)
            case '--file-search-regex=*'
                set fileregex (string replace -- --file-search-regex= '' $a)
            case -g
                set listregex $argv[1]
                set -e argv[1]
                set listonly 1
            case -i --ignore-case
                set -a opts -i
            case -s --case-sensitive
                set -a opts -s
            case -S --smart-case
                set -a opts -S
            case -Q --literal
                set -a opts -F
            case -w --word-regexp
                set -a opts -w
            case -v --invert-match
                set -a opts -v
            case -o --only-matching
                set -a opts -o
            case -l --files-with-matches
                set -a opts -l
            case -L --files-without-matches
                set -a opts --files-without-match
            case -c --count
                set -a opts -c
            case -u --unrestricted
                set -a opts -uu
            case -U --skip-vcs-ignores
                set -a opts --no-ignore-vcs
            case -a --all-types
                set -a opts --no-ignore
            case --hidden
                set -a opts --hidden
            case -f --follow
                set -a opts -L
            case -z --search-zip
                set -a opts -z
            case -n --norecurse
                set -a opts --max-depth 1
            case --depth
                set -a opts --max-depth (math $argv[1] + 1)
                set -e argv[1]
            case -A --after
                set -a opts -A $argv[1]
                set -e argv[1]
            case -B --before
                set -a opts -B $argv[1]
                set -e argv[1]
            case -C --context
                set -a opts -C $argv[1]
                set -e argv[1]
            case -m --max-count
                set -a opts -m $argv[1]
                set -e argv[1]
            case -W --width
                set -a opts -M $argv[1]
                set -e argv[1]
            case --ignore
                set -a opts -g "!$argv[1]"
                set -e argv[1]
            case --ignore-dir
                set -a opts -g "!$argv[1]/"
                set -e argv[1]
            case -p --path-to-ignore
                set -a opts --ignore-file $argv[1]
                set -e argv[1]
            case --nocolor
                set -a opts --color never
            case --color
                set -a opts --color always
            case --nogroup --noheading
                set -a opts --no-heading
            case --group --heading
                set -a opts --heading
            case --break --nobreak --print-long-lines -t --all-text
            case -H --filename
                set -a opts -H
            case --nofilename
                set -a opts -I
            case -0 --null --print0
                set -a opts -0
            case --list-file-types
                rg --type-list
                return
            case --version
                rg --version
                return
            case '--*'
                set -l t (string sub -s 3 -- $a)
                if contains -- $t (rg --type-list | string replace -r ':.*' '')
                    set -a opts -t $t
                else
                    set -a opts $a
                end
            case '-*'
                set -a opts $a
            case '*'
                set -a rest $a
        end
    end
    if test $listonly = 1
        rg --files $opts $rest | rg -- $listregex
        return
    end
    if test -n "$fileregex"
        if not set -q rest[1]
            echo 'ag: no search pattern given' >&2
            return 2
        end
        rg --files --null $opts $rest[2..] | rg --null-data -- $fileregex | xargs -0r rg -H $opts -- $rest[1]
        return
    end
    rg $opts $rest
end
