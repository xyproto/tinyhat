#!/bin/bash
main() {
set -u -o pipefail
root=${1:?usage: symcheck.sh ROOT}
top=$(dirname "$(dirname "$(readlink -f "$0")")")
if ! command -v readelf >/dev/null; then
	readelf() { "$top/scripts/x86_64-tool.sh" readelf "$@"; }
fi

{
	for d in /usr/lib /lib; do
		[ -d "$root$d" ] || continue
		find "$root$d" -maxdepth 1 -type l -printf "L $d/%f %l\n"
	done
	find "$root/usr/lib" -mindepth 2 -type l -name 'lib*.so*' -printf "L /%P %l\n" | sed "s| /| /usr/lib/|"
	for f in "$root"/usr/bin/* "$root"/usr/lib/*.so* "$root"/usr/lib/ld-linux*; do
		[ -L "$f" ] && continue
		[ "$(head -c4 "$f" 2>/dev/null | tail -c3)" = ELF ] || continue
		printf 'F %s\n' "${f#"$root"}"
		readelf -W -d --dyn-syms "$f" 2>/dev/null
	done
	find "$root/usr/lib" -mindepth 2 -type f -name 'lib*.so*' | while read -r f; do
		[ "$(head -c4 "$f" 2>/dev/null | tail -c3)" = ELF ] || continue
		printf 'P %s\n' "${f#"$root"}"
		readelf -W -d --dyn-syms "$f" 2>/dev/null
	done
} | awk '
function dirof(p) { sub(/\/[^\/]*$/, "", p); return p }
function real(p,   n, t) {
	for (n = 0; n < 40 && (p in link); n++) {
		t = link[p]
		p = (t ~ /^\//) ? t : dirof(p) "/" t
		while (p ~ /\/[^\/]+\/\.\.\//) sub(/\/[^\/]+\/\.\.\//, "/", p)
		gsub(/\/\.\//, "/", p)
	}
	return p
}
function find(so, from,   dirs, n, i, d, p) {
	n = split(rpath[from], dirs, ":")
	dirs[++n] = "/usr/lib"
	dirs[++n] = "/lib"
	for (i = 1; i <= n; i++) {
		d = dirs[i]
		if (d == "") continue
		gsub(/\$ORIGIN/, dirof(from), d)
		p = real(d "/" so)
		if (p in elf) return p
	}
	return ""
}
$1 == "L" { link[$2] = $3; next }
$1 == "F" { cur = $2; elf[cur] = 1; order[++nfiles] = cur; next }
$1 == "P" { cur = $2; elf[cur] = 1; next }
/\(NEEDED\)/ { s = $0; sub(/.*\[/, "", s); sub(/\].*/, "", s); needed[cur] = needed[cur] " " s; next }
/\((RUNPATH|RPATH)\)/ { s = $0; sub(/.*\[/, "", s); sub(/\].*/, "", s); rpath[cur] = s; next }
$1 ~ /^[0-9]+:$/ && $8 != "" {
	name = $8
	sub(/@.*/, "", name)
	if ($7 != "UND" && ($5 == "GLOBAL" || $5 == "WEAK" || $5 == "UNIQUE")) def[cur, name] = 1
	else if ($7 == "UND" && $5 == "GLOBAL" && $8 !~ /@GLIBC_PRIVATE/) und[cur] = und[cur] " " name
}
END {
	for (f in elf) if (f ~ /\/ld-linux[^\/]*$/) loaders = loaders " " f
	bad = 0
	for (i = 1; i <= nfiles; i++) {
		f = order[i]
		if (f ~ /^\/usr\/lib\/libthread_db\.so\./ || f ~ /^\/usr\/lib\/libtss2-tcti-/) continue
		if (und[f] == "") continue
		delete seen
		nq = split(f loaders, q, " ")
		cl = ""
		for (h = 1; h <= nq; h++) {
			g = q[h]
			if (g == "" || (g in seen)) continue
			seen[g] = 1
			cl = cl " " g
			nn = split(needed[g], ns, " ")
			for (k = 1; k <= nn; k++) {
				p = find(ns[k], g)
				if (p != "" && !(p in seen)) q[++nq] = p
			}
		}
		nc = split(cl, cs, " ")
		nu = split(und[f], us, " ")
		delete reported
		for (u = 1; u <= nu; u++) {
			sym = us[u]
			if (sym in reported) continue
			ok = 0
			for (c = 1; c <= nc && !ok; c++) if ((cs[c], sym) in def) ok = 1
			if (!ok) {
				print "symcheck: " f ": undefined symbol: " sym
				reported[sym] = 1
				bad = 1
			}
		}
	}
	exit bad
}'
}
main "$@"; exit
