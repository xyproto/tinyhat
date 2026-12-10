set pkgver 7.4rc6
set -g _kver 7.4-rc6
set -g _xpadneo 0.10.5
set -q _variant[1]; or set -g _variant generic

function _karch
    switch $CARCH
        case i486 i686
            echo i386
        case x86_64 x86_64_v3
            echo x86_64
        case aarch64
            echo arm64
    end
end

function _kcflags
    set -l a $CARCH
    set -q MAKEP_ARCH[1]; and set a $MAKEP_ARCH
    switch $a-$_variant
        case x86_64_v3-generic
            echo -march=x86-64-v3
        case aarch64-rpi3
            echo -mcpu=cortex-a53
        case aarch64-rpi4
            echo -mcpu=cortex-a72
        case aarch64-rpi5
            echo -mcpu=cortex-a76
    end
end

function _kmake
    set -l args ARCH=(_karch)
    set -l kcflags (_kcflags)
    set -q kcflags[1]; and set -a args "KCFLAGS=$kcflags"
    if option clang; and contains -- $CARCH i486 i686 x86_64 x86_64_v3
        if test -x /host/usr/bin/ld.lld
            set -a args LLVM=/host/usr/bin/ HOSTCC=gcc HOSTCXX=g++
            contains -- /usr/lib/ccache/bin $PATH; and set -a args "CC=ccache /host/usr/bin/clang"
        else if command -q ld.lld
            set -a args LLVM=1
        end
        string match -q -- 'x86_64*' $CARCH; and set -a args OBJCOPY=objcopy
    end
    make $args $argv
end

function _hostenv
    set -e CFLAGS CXXFLAGS CPPFLAGS LDFLAGS PKG_CONFIG_LIBDIR PKG_CONFIG_SYSROOT_DIR PKG_CONFIG_FDO_SYSROOT_RULES
    if set -q TINYHAT_CROSS
        set -gx PATH (string match -v -- /usr/$TINYHAT_CROSS/bin $PATH)
        if test $CARCH = aarch64
            set -gx CROSS_COMPILE $TINYHAT_CROSS-
        end
    end
end

function _dtbs
    switch $_variant
        case rpi3
            printf 'broadcom/%s.dtb\n' bcm2837-rpi-3-b bcm2837-rpi-3-b-plus bcm2837-rpi-3-a-plus bcm2837-rpi-zero-2-w bcm2837-rpi-cm3-io3
        case rpi4
            printf 'broadcom/%s.dtb\n' bcm2711-rpi-4-b bcm2711-rpi-400 bcm2711-rpi-cm4-io
        case rpi5
            printf 'broadcom/%s.dtb\n' bcm2712-rpi-5-b bcm2712-d-rpi-5-b
    end
end

function prepare
    cd linux-$_kver; or return
    for p in panic sched kswapd slab_tiny
        patch -Np1 -i ../$p.patch; or return
    end
end

function build
    _hostenv
    cd linux-$_kver; or return
    set -l frags ../common.fragment ../slab_tiny.fragment
    set -l targets bzImage modules
    switch $CARCH
        case i686
            set -a frags ../x86.fragment ../i686.fragment
        case x86_64 x86_64_v3
            set -a frags ../x86.fragment ../x86_64.fragment
        case aarch64
            set -a frags ../arm64.fragment
            string match -q 'rpi*' $_variant; and set -a frags ../rpi.fragment ../$_variant.fragment
            set targets Image modules (_dtbs)
    end
    _kmake -s tinyconfig; or return
    ./scripts/kconfig/merge_config.sh -m -O . .config $frags; or return
    _kmake -s olddefconfig; or return
    python3 ../kcheck.py $frags .config; or return
    _kmake KBUILD_BUILD_USER=tinyhat KBUILD_BUILD_HOST=tinyhat KBUILD_BUILD_TIMESTAMP=@$SOURCE_DATE_EPOCH $targets; or return
    _kmake M=$srcdir/xpadneo-$_xpadneo/hid-xpadneo/src VERSION=v$_xpadneo modules; or return
end

function package
    _hostenv
    cd linux-$_kver; or return
    set -l kver (_kmake -s kernelrelease); or return
    set -l modules $pkgdir/usr/lib/modules/$kver
    _kmake INSTALL_MOD_PATH=$pkgdir/usr INSTALL_MOD_STRIP=1 DEPMOD=/doesnt/exist modules_install; or return
    _kmake M=$srcdir/xpadneo-$_xpadneo/hid-xpadneo/src INSTALL_MOD_PATH=$pkgdir/usr INSTALL_MOD_STRIP=1 DEPMOD=/doesnt/exist modules_install; or return
    rm -f $modules/build
    depmod -b $pkgdir/usr $kver; or return
    if test $CARCH = aarch64
        install -Dm644 arch/arm64/boot/Image $modules/vmlinuz; or return
    else
        install -Dm644 (_kmake -s image_name) $modules/vmlinuz; or return
    end
    for d in (_dtbs)
        install -Dm644 arch/arm64/boot/dts/$d -t $modules/dtbs/; or return
    end
    set -l xp $srcdir/xpadneo-$_xpadneo/hid-xpadneo
    install -Dm644 $xp/etc-udev-rules.d/60-xpadneo.rules $xp/etc-udev-rules.d/70-xpadneo-disable-hidraw.rules -t $pkgdir/usr/lib/udev/rules.d/; or return
    install -Dm644 $xp/etc-modprobe.d/xpadneo.conf -t $pkgdir/usr/lib/modprobe.d/; or return
    install -Dm644 COPYING LICENSES/preferred/GPL-2.0 LICENSES/exceptions/Linux-syscall-note -t $pkgdir/usr/share/licenses/$pkgname/; or return
    install -Dm644 $srcdir/xpadneo-$_xpadneo/LICENSE.md $pkgdir/usr/share/licenses/$pkgname/LICENSE.xpadneo.md; or return
    install -Dm644 $srcdir/xpadneo-$_xpadneo/LICENSES/LICENSE.gpl-2.0.txt $pkgdir/usr/share/licenses/$pkgname/LICENSE.xpadneo.gpl-2.0.txt; or return
end
