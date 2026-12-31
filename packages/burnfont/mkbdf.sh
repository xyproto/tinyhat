#!/bin/bash
main() {
  local LC_ALL=C levels=(00 55 AA FF) line code width rows row out bits pad i x glyph
  local -a cells
  local -A glyphs
  while read -r line; do
    [[ $line =~ ^\{\ 0x([0-9a-f]+),\ ([0-9]),\ \{\ (.*)\ \}\ \},$ ]] || continue
    code=$((16#${BASH_REMATCH[1]})) width=${BASH_REMATCH[2]}
    IFS=', ' read -ra rows <<<"${BASH_REMATCH[3]}"
    out= pad=$(((7 - width) / 2))
    for row in "${rows[@]}"; do
      cells=(00 00 00 00 00 00 00)
      for ((x = 0; x < width; x++)); do
        cells[pad + x]=${levels[row >> 2 * x & 3]}
      done
      printf -v row %s "${cells[@]}"
      out+=$row$'\n'
    done
    glyphs[$code]=${out}00000000000000$'\n'
  done <"$1"
  while read -r line; do
    case $line in
    STARTCHAR*) glyph=$line ;;
    ENCODING*) code=${line#* } ;;
    BITMAP)
      out=
      for ((i = 0; i < 7; i++)); do
        read -r row
        bits=$((16#$row >> 3 << 1))
        if ((code >= 0x2500 && code < 0x25a0)); then
          bits=$((bits | bits << 1 & 64 | bits >> 1 & 1))
        fi
        for ((x = 6; x >= 0; x--)); do
          out+=${levels[(bits >> x & 1) * 3]}
        done
        out+=$'\n'
      done
      printf '%s\nENCODING %s\nSWIDTH 960 0\nDWIDTH 7 0\nBBX 7 7 0 -1\nBITMAP\n%sENDCHAR\n' "$glyph" "$code" "${glyphs[$code]-$out}"
      unset "glyphs[$code]"
      ;;
    "FONT "*) echo 'FONT -xyproto-burnfont-medium-r-normal--7-70-75-75-c-70-iso10646-1' ;;
    SIZE*) echo 'SIZE 7 75 75 8' ;;
    FONTBOUNDINGBOX*) echo 'FONTBOUNDINGBOX 7 7 0 -1' ;;
    FOUNDRY*) echo 'FOUNDRY "xyproto"' ;;
    FAMILY_NAME*) echo 'FAMILY_NAME "burnfont"' ;;
    AVERAGE_WIDTH*) echo 'AVERAGE_WIDTH 70' ;;
    COMMENT* | COPYRIGHT* | _XMBDFED_INFO* | FONTNAME_REGISTRY* | DESTINATION*) ;;
    STARTPROPERTIES*) echo 'STARTPROPERTIES 19' ;;
    STARTFONT* | WEIGHT_NAME* | SLANT* | SETWIDTH_NAME* | ADD_STYLE_NAME* | PIXEL_SIZE* | POINT_SIZE* | RESOLUTION* | SPACING* | CHARSET* | FONT_* | DEFAULT_CHAR* | *_HEIGHT* | ENDPROPERTIES | CHARS* | ENDFONT) echo "$line" ;;
    esac
  done <"$2"
  ((${#glyphs[@]} == 0)) || {
    echo "not in $2: ${!glyphs[*]}" >&2
    return 1
  }
}
main "$@"
exit
