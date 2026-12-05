function makep_lib64check --on-event makep_check -a name dir
    test "$pkgbase" = filesystem; and return
    set -l re '/lib64([/:;"\'[:space:]]|$)'
    for f in (find $dir/usr/lib $dir/usr/share/pkgconfig \( -name '*.pc' -o -name '*Targets*.cmake' -o -name '*.la' \) -type f 2>/dev/null)
        set -l lines
        switch $f
            case '*.pc'
                set lines (string match -r '^(libdir|Libs|Libs\.private)\s*[=:].*' <$f)
            case '*.la'
                set lines (string match -r '^libdir=.*' <$f)
            case '*'
                set lines (string match -r '.*(IMPORTED_LOCATION|IMPORTED_SONAME|INTERFACE_LINK_DIRECTORIES|_IMPORT_PREFIX}/lib).*' <$f)
        end
        if string match -qr -- $re $lines
            set -ga makep_problems "$name: "(string replace -- $dir/ '' $f)" points to lib64, where Tiny Hat has no libraries"
        end
    end
    for f in (find $dir -type f \( -name '*.so' -o -name '*.so.*' -o -perm -u+x \))
        set -l rpath (readelf -d -- $f 2>/dev/null | string match -r '\((?:RUNPATH|RPATH)\).*\[(.*)\]')[2]
        if string match -qr -- $re "$rpath"
            set -ga makep_problems "$name: "(string replace -- $dir/ '' $f)" has the run path $rpath, with lib64, where Tiny Hat has no libraries"
        end
    end
end
