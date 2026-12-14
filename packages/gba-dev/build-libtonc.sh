#!/bin/sh
set -eu
src=$1
out=$2
sys=$3
cc="clang --no-default-config --target=arm-none-eabi -mcpu=arm7tdmi -mfloat-abi=soft --sysroot=$sys -ffile-prefix-map=$src=libtonc"
mkdir -p obj
for f in "$src"/asm/*.s "$src"/src/*.c "$src"/src/font/*.s "$src"/src/tte/*.c "$src"/src/tte/*.s "$src"/src/pre1.3/*.c "$src"/src/pre1.3/*.s; do
	[ -e "$f" ] || continue
	case $f in */tte_iohook.c) continue ;; esac
	o=obj/$(basename "$f").o
	case $f in
	*.iwram.c) $cc -I"$src"/include -Wall -fno-strict-aliasing -O2 -marm -c -o "$o" "$f" ;;
	*.c) $cc -I"$src"/include -Wall -fno-strict-aliasing -O2 -mthumb -c -o "$o" "$f" ;;
	*.s) $cc -x assembler-with-cpp -I"$src"/include -mthumb -c -o "$o" "$f" ;;
	esac
done
llvm-ar rcs "$out" obj/*.o
