function makep_lib64check --on-event makep_check -a name dir
    test "$pkgbase" = filesystem; and return
    set -l re '/lib64([/:;"\'[:space:]]|$)'
    for f in (find $dir \( -name '*.pc' -o -name '*.cmake' -o -name '*.la' \) -type f)
        if grep -qE -- $re $f
            set -ga makep_problems "$name: "(string replace -- $dir/ '' $f)" refers to lib64, where Tiny Hat has no libraries"
        end
    end
    for f in (find $dir -type f \( -name '*.so' -o -name '*.so.*' -o -perm -u+x \))
        set -l rpath (readelf -d -- $f 2>/dev/null | string match -r '\((?:RUNPATH|RPATH)\).*\[(.*)\]')[2]
        if string match -qr -- $re "$rpath"
            set -ga makep_problems "$name: "(string replace -- $dir/ '' $f)" has the run path $rpath, with lib64, where Tiny Hat has no libraries"
        end
    end
end
