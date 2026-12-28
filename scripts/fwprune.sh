#!/bin/bash
main() {
set -euo pipefail
shopt -s nullglob globstar

root=${1:?usage: fwprune.sh ROOT}
fw=$root/usr/lib/firmware
kernel=("$root"/usr/lib/modules/*/kernel)

# Firmware (glob patterns under usr/lib/firmware) and the modules that load it. Firmware that no module in the
# image loads is removed, such as the firmware for 64-bit era hardware that the i686 kernel has no drivers for
declare -gA owners=(
    [amdgpu]="amdgpu"
    [xe]="xe"
    [cirrus]="snd-hda-scodec-cs35l41* snd-hda-scodec-cs35l56*"
    ["intel/sof*"]="snd-sof"
    [bnx2]="bnx2"
    [bnx2x]="bnx2x"
    [ath10k]="ath10k_core"
    ["ath10k/WCN3990"]="ath10k_snoc"
    ["amdgpu/isp_*"]="amd_isp4*"
    ["cirrus/cs35l41*"]="snd-hda-scodec-cs35l41*"
    ["intel/dsp_fw_*"]="snd-soc-avs snd-soc-skl"
    ["intel/ibt-*-pci.*"]="btintel_pcie"
    ["hfi1_*"]="hfi1"
    [ixp4xx]="ixp4xx_eth"
    ["nvidia/tegra*"]="tegra-drm"
    ["qca/*v[0-9][0-9]*"]="btqca"
    [ath11k]="ath11k"
    [ath12k]="ath12k"
    [rtw89]="rtw89_core"
    ["rtw89/rtw8922d*"]="rtw89_8922d*"
    [ath6k]="ath6kl_core"
    ["qca/*.tlv*"]="btqca"
    ["qca/*.mbn*"]="btqca"
    [qca/QCA6698]="btqca"
    [mediatek/mt7996]="mt7996e"
    ["mediatek/WIFI_MT7925*"]="mt7925-common"
    ["mediatek/WIFI_*MT7922*"]="mt7921e"
    ["mediatek/*MT7902*"]="mt7921e"
    ["mediatek/mt7650*"]="mt76x0e"
    ["mt7650*"]="mt76x0e"
    [mediatek/mt7928]="mt7925e"
    ["mediatek/WIFI_MT7961*"]="mt7921-common"
    ["mediatek/mt7615*"]="mt7615e"
    ["mediatek/mt7622*"]="mt7615e"
    ["mediatek/mt7915*"]="mt7915e"
    ["mediatek/mt7916*"]="mt7915e"
    ["mediatek/mt7925"]="mt7925-common btmtk"
    ["mediatek/mt7927"]="mt7925e"
    ["mediatek/mt7987*"]="mt7996e"
    ["mediatek/sof*"]="snd-sof"
    ["brcm/brcmfmac*"]="brcmfmac"
    ["brcm/bcm43xx*"]="brcmsmac"
    [cypress]="brcmfmac"
    [tigon]="tg3"
    ["wil6210*"]="wil6210"
)

size() {
    if [ -L "$1" ]; then echo 0; else stat -c %s "$1"; fi
}

for d in "${!owners[@]}"; do
    found=0
    read -ra names <<<"${owners[$d]}"
    for n in "${names[@]}"; do
        for k in "${kernel[@]}"; do
            for m in "$k"/**/$n.ko*; do
                found=1
                break 3
            done
        done
    done
    [ "$found" = 1 ] && continue
    paths=("$fw"/$d)
    [ -e "${paths[0]-}" ] || continue
    rm -rf "${paths[@]}"
    echo "fwprune.sh: removed usr/lib/firmware/$d, since no module in this image uses it"
done

brcm=()
for k in "${kernel[@]}"; do brcm+=("$k"/drivers/net/wireless/broadcom/brcm80211/brcmfmac/brcmfmac.ko*); done
if [ ${#brcm[@]} -gt 0 ] && ! modinfo -F alias "${brcm[@]}" | grep -q '^pci:'; then
    rm -f "$fw"/brcm/brcmfmac*-pcie* "$fw"/cypress/cyfmac*-pcie*
    echo "fwprune.sh: removed the PCIe firmware of brcmfmac, which is built without PCIe support in this image"
fi

if [ -d "$fw/updates/brcm" ]; then
    for f in "$fw"/brcm/brcmfmac*-sdio* "$fw"/cypress/cyfmac*-sdio*; do
        case ${f##*/} in
            *mac43430* | *mac43436* | *mac43439* | *mac43455* | *mac43456*) ;;
            *) rm -f "$f" ;;
        esac
    done
    echo "fwprune.sh: removed the SDIO firmware of brcmfmac for chips that no Raspberry Pi has"
fi

find "$fw" -xtype l -delete

i915dir=$fw/i915
i915mods=()
for k in "${kernel[@]}"; do i915mods+=("$k"/drivers/gpu/drm/i915/i915.ko*); done
if [ -d "$i915dir" ] && [ ${#i915mods[@]} -gt 0 ]; then
    declare -A keep=()
    for mod in "${i915mods[@]}"; do
        while read -r n; do
            case $n in i915/*) keep[${n#i915/}]=1 ;; esac
        done < <(modinfo -F firmware "$mod")
    done
    declare -A keepfile=()
    for path in "$i915dir"/*; do
        f=${path##*/}
        n=${f%.zst}
        if [ -n "${keep[${n%.xz}]:-}" ]; then
            keepfile[$f]=1
            [ -L "$path" ] && t=$(realpath "$path") && keepfile[${t##*/}]=1
        fi
    done
    freed=0
    for path in "$i915dir"/*; do
        if [ -z "${keepfile[${path##*/}]:-}" ]; then
            freed=$((freed + $(size "$path")))
            rm -f "$path"
        fi
    done
    echo "fwprune.sh: removed $((freed >> 20)) MiB of i915 firmware that the i915 module does not ask for"
fi

fwdir=$fw/intel/iwlwifi
mods=()
for k in "${kernel[@]}"; do mods+=("$k"/drivers/net/wireless/intel/iwlwifi/iwlwifi.ko*); done
[ -d "$fwdir" ] && [ ${#mods[@]} -gt 0 ] || exit 0
# The modules of the older chips (iwldvm, iwlmvm, and iwl3945 and iwl4965 in iwlegacy) declare firmware too
for k in "${kernel[@]}"; do mods+=("$k"/drivers/net/wireless/intel/iwl*/**/*.ko*); done
mapfile -t mods < <(printf '%s\n' "${mods[@]}" | sort -u)

ucode='^(.*)-(c?)([0-9]+)\.ucode(\.[a-z]+)?$'
declare -gA wanted=() family=()
for mod in "${mods[@]}"; do
    while read -r n; do
        if [[ $n =~ $ucode ]]; then
            chip=${BASH_REMATCH[1]}:${BASH_REMATCH[2]}
            v=$((10#${BASH_REMATCH[3]}))
            [ "$v" -gt "${wanted[$chip]:--1}" ] && wanted[$chip]=$v
        fi
    done < <(modinfo -F firmware "$mod")
done
for chip in "${!wanted[@]}"; do
    name=${chip%:*}
    IFS=- read -r a b _ <<<"$name"
    fam=$a${b:+-$b}:${chip##*:}
    [ "${wanted[$chip]}" -gt "${family[$fam]:--1}" ] && family[$fam]=${wanted[$chip]}
done

declare -gA files=()
for path in "$fwdir"/*; do
    f=${path##*/}
    [ -L "$path" ] && continue
    [[ $f =~ $ucode ]] || continue
    files[${BASH_REMATCH[1]}:${BASH_REMATCH[2]}]+="$((10#${BASH_REMATCH[3]})):$f "
done

freed=0
for chip in "${!files[@]}"; do
    name=${chip%:*}
    IFS=- read -r a b _ <<<"$name"
    cap=${wanted[$chip]:-${family[$a${b:+-$b}:${chip##*:}]:-}}
    best=
    if [ -n "$cap" ]; then
        best=$(printf '%s\n' ${files[$chip]} | awk -F: -v cap="$cap" '$1 <= cap' | sort -t: -k1,1n -k2,2 | tail -n 1)
        [ -n "$best" ] || continue
    fi
    for e in ${files[$chip]}; do
        [ "$e" = "$best" ] && continue
        freed=$((freed + $(size "$fwdir/${e#*:}")))
        rm -f "$fwdir/${e#*:}"
    done
done

for path in "$fwdir"/*; do
    f=${path##*/}
    [[ $f =~ ^(.*)\.pnvm(\.[a-z]+)?$ ]] || continue
    stem=${BASH_REMATCH[1]}
    used=0
    for chip in "${!wanted[@]}"; do
        case ${chip%:*} in "$stem"*) used=1 && break ;; esac
    done
    if [ "$used" = 0 ]; then
        freed=$((freed + $(size "$path")))
        rm -f "$path"
    fi
done

for path in "$fwdir"/* "$fw"/iwlwifi-*; do
    [ -L "$path" ] && [ ! -e "$path" ] && rm -f "$path"
done
echo "fwprune.sh: removed $((freed >> 20)) MiB of older iwlwifi firmware"
}
main "$@"; exit
