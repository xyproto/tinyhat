VERSION := 1.0.9

UNAME := $(shell uname -s)

# On macOS every goal is passed on to the build container, so file goals like build/tinyhat32.img are phony there too
.PHONY: help all img iso ova qemu up sumcheck i686 x86_64 32 64 arm64 aarch64 rpi4 i686_iso x86_64_iso aarch64_iso dist dist_nosign dist86 dist86_nosign dist_full dist_full_nosign sign packages cross orbiton x32packages aarch64packages x86_64packages fetch sources licenses lock lock-aarch64 lock-x86_64 lock-check vendor-release autoupdate latest import srcinfo test patchcheck sourcecheck fuzzelcheck fishcheck run boottest qemutest boottest-i686 boottest-x86_64 boottest-aarch64 boottest-rpi4 status cleantest cleanchroot clean distclean container FORCE $(if $(filter Darwin,$(UNAME)),$(or $(MAKECMDGOALS),help))

ifeq ($(UNAME),Darwin)
PODMAN ?= podman
BUILD_IMAGE ?= tinyhat-build
BUILD_VOLUME ?= tinyhat-build
HOME_VOLUME ?= tinyhat-home
QEMU_MEM ?= 1024
GOALS := $(filter-out run clean distclean,$(or $(MAKECMDGOALS),help))
IN_CONTAINER = $(PODMAN) run --rm --privileged --security-opt label=disable --userns=keep-id \
	-e HOME=/home/builder -v $(HOME_VOLUME):/home/builder \
	-v $(CURDIR):/tinyhat -v $(BUILD_VOLUME):/tinyhat/build -w /tinyhat $(BUILD_IMAGE)

container:
	@$(PODMAN) machine start >/dev/null 2>&1 || true
	$(PODMAN) build -q -t $(BUILD_IMAGE) - <Containerfile >/dev/null
	@for v in $(BUILD_VOLUME) $(HOME_VOLUME); do \
		$(PODMAN) volume exists $$v || { $(PODMAN) volume create $$v >/dev/null && \
		$(PODMAN) run --rm -v $$v:/v $(BUILD_IMAGE) chown $$(id -u):$$(id -g) /v; }; \
	done

ifneq ($(GOALS),)
$(firstword $(GOALS)): container
	$(IN_CONTAINER) make $(GOALS) $(MAKEOVERRIDES)

$(wordlist 2,$(words $(GOALS)),$(GOALS)): $(firstword $(GOALS))
	@:
endif

clean distclean: container
	$(PODMAN) run --rm --privileged --security-opt label=disable --userns=keep-id \
		-v $(CURDIR):/tinyhat -w /tinyhat $(BUILD_IMAGE) make $@
	$(PODMAN) volume rm -f $(BUILD_VOLUME) $(if $(filter distclean,$@),$(HOME_VOLUME)) >/dev/null

run: container
	$(IN_CONTAINER) make 32 $(MAKEOVERRIDES)
	@mkdir -p build
	cp -c build/tinyhat32.img build/test-usb.img
	dd if=/dev/null of=build/test-usb.img bs=1m seek=4096 2>/dev/null
	qemu-system-i386 -accel tcg,thread=multi -cpu max -smp 4 -m $(QEMU_MEM) \
		-drive if=none,id=stick,file=build/test-usb.img,format=raw \
		-device qemu-xhci -device usb-storage,drive=stick,bootindex=0 \
		-device usb-tablet -vga std \
		-audiodev coreaudio,id=snd -device intel-hda -device hda-duplex,audiodev=snd \
		-nic user,model=e1000 -display cocoa,zoom-to-fit=on
else
ifeq ($(MAKELEVEL),0)
TOOL_GOALS := autoupdate latest import srcinfo lock lock-aarch64 lock-x86_64 lock-check sumcheck fishcheck sourcecheck
CHECK_GOALS := $(filter-out help status clean distclean cleantest cleanchroot,$(or $(MAKECMDGOALS),help))
ifneq ($(CHECK_GOALS),)
HOST_DEPS := fish git python
HOST_DEPS += $(if $(filter-out $(TOOL_GOALS),$(CHECK_GOALS)),bubblewrap cpio ninja)
HOST_DEPS += $(if $(filter autoupdate latest,$(CHECK_GOALS)),nvchecker pacman-contrib python-jq python-lxml)
HOST_DEPS += $(if $(filter run qemutest boottest%,$(CHECK_GOALS)),qemu-system-x86 qemu-system-aarch64 edk2-aarch64 imagemagick)
HOST_MISSING := $(shell command -v pacman >/dev/null && for p in $$(pacman -T $(HOST_DEPS)); do \
	case $$p in (bubblewrap) c=bwrap ;; (python) c=python3 ;; (imagemagick) c=magick ;; (qemu-system-x86) c=qemu-system-x86_64 ;; (*) c=$$p ;; esac; \
	command -v $$c >/dev/null || echo $$p; done)
ifneq ($(HOST_MISSING),)
$(error Missing packages: $(HOST_MISSING) (install them with: sudo pacman -S --needed $(HOST_MISSING)))
endif
endif
endif
ifndef SOURCE_DATE_EPOCH
SOURCE_DATE_EPOCH := $(shell git log -1 --format=%ct 2>/dev/null || echo 315532800)
endif
export SOURCE_DATE_EPOCH
DIST_HOME ?= https://github.com/xyproto/tinyhat
B := build
SOURCES := $(addprefix vendor/src/,$(shell python3 scripts/distro.py sources | awk '{ print $$1 }'))
QEMU_MEM ?= 1024
DISK_SIZE ?= 20G

# Disk space and memory while building: how many packages build at once (one per 8 GB of memory, at least 1),
# how many compile jobs each of them may run (all cores, held back by the load limit PKG_LOAD so that packages
# building at the same time share the cores), the ccache size, and whether downloaded package sources and the
# kernel build tree are kept after building (KEEP_SOURCES=1).
ifeq ($(origin PKG_JOBS),undefined)
PKG_JOBS := $(shell awk '/^MemTotal:/ { n = int($$2 / 1048576 / 8 + 0.25); print (n < 1 ? 1 : n) }' /proc/meminfo)
endif

ifeq ($(origin PKG_MAKE_JOBS),undefined)
PKG_MAKE_JOBS := $(shell nproc)
endif

PKG_LOAD ?= $(shell nproc)
PKG_CARGO_JOBS ?= $(shell n=$$(( $$(nproc) / $(PKG_JOBS) )); echo $$(( n < 1 ? 1 : n )))
export PKG_JOBS PKG_MAKE_JOBS PKG_LOAD PKG_CARGO_JOBS
export CCACHE_MAXSIZE ?= 20G
export KEEP_SOURCES ?= 0
SB_KEYS ?= $(HOME)/.local/share/tinyhat/secureboot

ifeq (,$(findstring -j,$(MAKEFLAGS)))
MAKEFLAGS += -j$(shell nproc)
endif

IMG_I686 := $(B)/tinyhat32.img
IMG_X32 := $(B)/tinyhat64x32.img
IMG_X86_64 := $(B)/tinyhat64.img
IMG_AARCH64 := $(B)/tinyhat-aarch64.img
IMG_RPI4 := $(B)/tinyhat-rpi4.img
IMGS := $(IMG_I686) $(IMG_X86_64) $(IMG_AARCH64) $(IMG_RPI4)
ISOS := $(IMG_I686:.img=.iso) $(IMG_X86_64:.img=.iso) $(IMG_AARCH64:.img=.iso)
X86_IMGS := $(IMG_I686) $(IMG_X86_64)
QEMU_TARS := $(IMG_AARCH64:.img=.tar.gz)
OVAS := $(X86_IMGS:.img=.ova)
DIST86_FILES := $(X86_IMGS) $(X86_IMGS:.img=.iso) $(OVAS)
DIST_FULL_FILES := $(IMGS) $(ISOS) $(OVAS) $(QEMU_TARS)
NINJA = flock $(B)/.ninja.lock ninja -f $(B)/pkgs.ninja
NINJA_DEPS := $(B)/pkgs.ninja $(B)/pools.ninja $(B)/vars.ninja
MKDIST := DIST_HOME=$(DIST_HOME) DIST_URL=$(DIST_HOME)/releases/download scripts/mkdist.sh $(VERSION)

.DELETE_ON_ERROR:
.DEFAULT_GOAL := help

C_HEAD := \033[1;31m
C_HEAD2 := \033[1;34m
C_GRP := \033[1;36m
C_TGT := \033[1;33m
C_OFF := \033[0m
comma := ,

define target
	@printf '  $(C_TGT)%-17s$(C_OFF) %s\n' $(1) $(2)
endef

help:
	@printf '\n$(C_HEAD)Tiny Hat $(VERSION)$(C_OFF)\n'
	@printf '$(C_HEAD2)A tiny Linux distro for retro gamedev on limited devices$(C_OFF)\n\n'
	@printf '$(C_GRP)Images$(C_OFF)\n'
	$(call target,32,"32-bit x86 image ($(IMG_I686))$(comma) (make i686 also works)")
	$(call target,64,"64-bit x86 image ($(IMG_X86_64))$(comma) with Arch Linux packages (make x86_64 also works)")
	$(call target,arm64,"64-bit ARM UEFI image ($(IMG_AARCH64)) (make aarch64 also works)")
	$(call target,rpi4,"64-bit ARM Raspberry Pi 4 image ($(IMG_RPI4))")
	@printf '\n$(C_GRP)CD/DVD/USB ISO images$(C_OFF)\n'
	$(call target,i686_iso,"32-bit x86 ISO")
	$(call target,x86_64_iso,"64-bit x86 ISO")
	$(call target,aarch64_iso,"64-bit ARM UEFI ISO")
	$(call target,iso,"all three ISO images")
	@printf '\n$(C_GRP)Groups and releases$(C_OFF)\n'
	$(call target,ova,"VirtualBox appliances (i686 and x86_64)")
	$(call target,qemu,"aarch64 QEMU disk image and run script (.tar.gz)")
	$(call target,all,"every .img$(comma) .iso$(comma) .ova and .tar.gz")
	$(call target,dist86,"release files for the x86 images in $(B)/dist$(comma) signed (also: dist)")
	$(call target,dist86_nosign,"the same$(comma) not signed (also: dist_nosign)")
	$(call target,dist_full,"release files for every image$(comma) signed")
	$(call target,dist_full_nosign,"the same$(comma) not signed")
	@printf '\n$(C_GRP)Packages and maintenance$(C_OFF)\n'
	$(call target,packages,"build or fetch every package the images need")
	$(call target,cross,"build the i686 packages of [image-orbiton] from our TINYBUILDs$(comma) with the i686-cross toolchain")
	$(call target,orbiton,"$(IMG_I686) with only GRUB$(comma) Linux and Orbiton$(comma) from those packages")
	$(call target,lock,"update distro.lock")
	$(call target,lock-check,"check that distro.lock is up to date")
	$(call target,lock-x86_64,"lock the prebuilt Arch Linux packages for the x86_64 image")
	$(call target,autoupdate,"update TINYBUILDs to newer versions")
	$(call target,latest,"list TINYBUILDs that are behind upstream (pkgctl version check)")
	$(call target,test,"run the checks")
	$(call target,patchcheck,"run prepare() of the packages with patches$(comma) or of PKG=\"a b\"")
	$(call target,boottest,"boot every image headless in QEMU (also boottest-i686 and so on)")
	$(call target,qemutest,"boot the i686$(comma) x86_64 and aarch64 images in QEMU$(comma) one at a time")
	$(call target,run,"boot the i686 image in QEMU")
	$(call target,status,"show what still needs building")
	$(call target,clean,"remove build output")
	@printf '\n'

i686: $(NINJA_DEPS)
	$(NINJA) $(IMG_I686)

x86_64: $(NINJA_DEPS)
	$(NINJA) $(IMG_X86_64)

32: i686

64: x86_64

arm64: aarch64

aarch64: $(NINJA_DEPS)
	$(NINJA) $(IMG_AARCH64)

rpi4: $(NINJA_DEPS)
	$(NINJA) $(IMG_RPI4)

i686_iso: $(NINJA_DEPS)
	$(NINJA) $(IMG_I686:.img=.iso)

x86_64_iso: $(NINJA_DEPS)
	$(NINJA) $(IMG_X86_64:.img=.iso)

aarch64_iso: $(NINJA_DEPS)
	$(NINJA) $(IMG_AARCH64:.img=.iso)

img: $(NINJA_DEPS)
	$(NINJA) $(IMGS)

iso: $(NINJA_DEPS)
	$(NINJA) $(ISOS)

ova: $(NINJA_DEPS)
	$(NINJA) $(OVAS)

qemu: $(NINJA_DEPS)
	$(NINJA) $(QEMU_TARS)

all: $(NINJA_DEPS)
	$(NINJA) $(DIST_FULL_FILES)

# The package builds run in ninja: scripts/build_planner.py writes the plan as data (build/plan.json) and as the builds
# (build/pkgs.ninja), and make asks ninja for a build (build/pkg/KIND/BASE) or a group of them (build/pkg/group/NAME).
# A build's cache key (scripts/buildpackage.sh) decides whether it builds; its stamp changes only when its packages
# did, so what depends on it runs only then
$(B)/pkgs.ninja $(B)/plan.json &: scripts/build_planner.py scripts/pkg.py scripts/distro.py scripts/srcinfo.py distro.toml distro.lock $(shell find packages -type f ! -name .SRCINFO)
	@mkdir -p $(B)
	python3 scripts/srcinfo.py
	@# The x86_64 and aarch64 locks follow the TINYBUILDs and distro.toml (like the build tools of the cross builds),
	@# from the package databases already downloaded: newer Arch Linux packages come only with make lock-x86_64 and
	@# make lock-aarch64 with REFRESH=1
	python3 scripts/build_planner.py lock-arch x86_64
	python3 scripts/build_planner.py lock-arch aarch64
	python3 scripts/build_planner.py mk
	@touch $(B)/pkgs.ninja $(B)/plan.json

# How many packages build at once (PKG_JOBS, a heavy build counting as one), and one heavy build at a time
$(B)/pools.ninja: FORCE
	@mkdir -p $(B)
	@printf 'pool build\n  depth = %s\npool heavy\n  depth = 1\n' $$(( $(PKG_JOBS) > 1 ? $(PKG_JOBS) - 1 : 1 )) >$@.new
	@if cmp -s $@.new $@; then rm -f $@.new; else mv -f $@.new $@; fi

# One ninja at a time, and one ninja run for what one make asks for: the file goals on the command line (like make
# build/tinyhat32.img build/tinyhat64.img) go to ninja together. The image steps are in images.ninja
FILE_GOALS := $(filter-out $(NINJA_DEPS) $(B)/plan.json,$(filter $(B)/%,$(MAKECMDGOALS)))
ifneq ($(FILE_GOALS),)
$(firstword $(FILE_GOALS)): $(NINJA_DEPS) FORCE
	$(NINJA) $(FILE_GOALS)

$(wordlist 2,$(words $(FILE_GOALS)),$(FILE_GOALS)): $(firstword $(FILE_GOALS)) FORCE
	@:
endif

# What the image steps take from here
$(B)/vars.ninja: FORCE
	@mkdir -p $(B)
	@printf 'version = %s\nsb_keys = %s\ndisk_size = %s\n' "$(VERSION)" "$(SB_KEYS)" "$(DISK_SIZE)" >$@.new
	@if cmp -s $@.new $@; then rm -f $@.new; else mv -f $@.new $@; fi

FORCE:

lock:
	@mkdir -p $(B)
	python3 scripts/srcinfo.py
	python3 scripts/build_planner.py libs

# Lock the prebuilt Arch Linux ARM packages for the aarch64 and rpi4 images
lock-aarch64:
	python3 scripts/srcinfo.py
	python3 scripts/build_planner.py lock-arch aarch64

# Lock the prebuilt Arch Linux packages for the x86_64 image
lock-x86_64:
	python3 scripts/srcinfo.py
	python3 scripts/build_planner.py lock-arch x86_64

lock-check:
	@mkdir -p $(B)
	@cp distro.lock $(B)/distro.lock.before
	@$(MAKE) -s lock || { cp $(B)/distro.lock.before distro.lock; exit 1; }
	@if cmp -s distro.lock $(B)/distro.lock.before; then echo "distro.lock is up to date"; \
	else cp $(B)/distro.lock.before distro.lock; echo "distro.lock is stale, run make lock" >&2; exit 1; fi

vendor-release:
	scripts/vendorrelease.sh

import:
	python3 scripts/importpkg.py all

# Update TINYBUILDs and the lock to newer package versions, holding back updates that hit [image] deny
autoupdate:
	python3 scripts/autoupdate.py

latest:
	python3 scripts/latest.py

srcinfo:
	python3 scripts/srcinfo.py $(if $(ALL),packages/*/)

# After editing TINYBUILDs: pkgrel and _commit for new versions, checksums, .SRCINFO and the locks (no building)
up:
	MAKE="$(MAKE)" scripts/up.sh

sumcheck:
	fish scripts/sumcheck.fish

patchcheck: $(NINJA_DEPS)
	$(NINJA) $(B)/.buildroot
	scripts/patchcheck.sh $(PKG)

sourcecheck:
	scripts/sourcecheck.sh

fuzzelcheck:
	scripts/fuzzelcheck.sh

FISH_FILES := packages/makep/root/usr/bin/makep packages/makep/root/etc/makep.conf $(wildcard packages/makep/root/etc/makep.d/*.fish) $(wildcard packages/*/TINYBUILD)

fishcheck:
	@for f in $(FISH_FILES); do fish -n "$$f" && fish_indent --check "$$f" || { echo "$$f: run fish_indent -w $$f" >&2; exit 1; }; done
	@echo "fish files: ok"

test: patchcheck sourcecheck fuzzelcheck fishcheck
	@for f in packages/tinyhat-*/root/usr/bin/* scripts/*.sh; do head -1 "$$f" | grep -q fish || sh -n "$$f" || exit 1; done
	@echo "shell scripts: ok"
	@scripts/inbuildroot.sh $(B)/buildroot --bind $(CURDIR)/config /cfg grub-script-check /cfg/grub.cfg
	@echo "grub.cfg: ok"

dist: dist86

dist_nosign: dist86_nosign

dist86: dist86_nosign
	@$(MAKE) --no-print-directory sign

dist86_nosign: $(NINJA_DEPS)
	$(NINJA) $(DIST86_FILES)
	$(MKDIST) $(DIST86_FILES)
	@ls -l $(B)/dist

dist_full: dist_full_nosign
	@$(MAKE) --no-print-directory sign

dist_full_nosign: $(NINJA_DEPS)
	$(NINJA) $(DIST_FULL_FILES)
	$(MKDIST) $(DIST_FULL_FILES)
	@ls -l $(B)/dist

sign:
	@test -f $(B)/dist/SHA256SUMS || { echo "make sign: no $(B)/dist/SHA256SUMS, run make dist86_nosign or dist_full_nosign first" >&2; exit 1; }
	gpg --batch --yes --armor --detach-sign $${GPG_KEY:+-u "$$GPG_KEY"} -o $(B)/dist/SHA256SUMS.asc $(B)/dist/SHA256SUMS
	@ls -l $(B)/dist/SHA256SUMS.asc

fetch: sources

sources: $(SOURCES)

vendor/src/%:
	python3 scripts/pkg.py source vendor/src $*

packages: $(NINJA_DEPS)
	$(NINJA) $(B)/pkg/group/packages

cross: $(NINJA_DEPS)
	$(NINJA) $(B)/pkg/group/cross

# tinyhat32.img with only GRUB, Linux and Orbiton, from the packages that "make cross" builds
orbiton: $(NINJA_DEPS)
	$(NINJA) $(B)/pkg/group/cross $(B)/vmlinuz $(B)/.buildroot-x86_64 $(B)/pkg/x86_64/mtools
	scripts/userns.sh scripts/mkimg-orbiton.sh

x32packages: $(NINJA_DEPS)
	$(NINJA) $(B)/pkg/group/rootfs-x32

aarch64packages: $(NINJA_DEPS)
	$(NINJA) $(B)/pkg/group/aarch64

x86_64packages: $(NINJA_DEPS)
	$(NINJA) $(B)/pkg/group/x86_64

licenses: $(NINJA_DEPS)
	$(NINJA) $(B)/.licenses-i686

run:
	@[ -f $(IMG_I686) ] || $(MAKE) --no-print-directory $(IMG_I686)
	cp --sparse=always $(IMG_I686) $(B)/test-usb.img
	truncate -s 4G $(B)/test-usb.img
	qemu-system-i386 -enable-kvm -cpu host -smp 2 -m $(QEMU_MEM) \
		-drive if=none,id=stick,file=$(B)/test-usb.img,format=raw \
		-device qemu-xhci -device usb-storage,drive=stick,bootindex=0 \
		-device usb-tablet -vga std \
		-audiodev pa,id=snd -device intel-hda -device hda-duplex,audiodev=snd \
		-nic user,model=e1000

boottest: boottest-i686 boottest-x86_64 boottest-aarch64 boottest-rpi4

qemutest:
	$(MAKE) -j1 boottest-i686 boottest-x86_64 boottest-aarch64

boottest-i686:
	@[ -f $(IMG_I686) ] || $(MAKE) --no-print-directory $(IMG_I686)
	python3 scripts/qemutest.py $(IMG_I686)

boottest-x86_64:
	@[ -f $(IMG_X86_64) ] || $(MAKE) --no-print-directory $(IMG_X86_64)
	python3 scripts/qemutest.py $(IMG_X86_64)
	python3 scripts/qemutest.py $(IMG_X86_64) --uefi

boottest-aarch64:
	@[ -f $(IMG_AARCH64) ] || $(MAKE) --no-print-directory $(IMG_AARCH64)
	python3 scripts/qemutest.py $(IMG_AARCH64)

boottest-rpi4:
	@[ -f $(IMG_RPI4) ] || $(MAKE) --no-print-directory $(IMG_RPI4)
	python3 scripts/qemutest.py $(IMG_RPI4)

cleantest:
	rm -rf $(B)/qmt $(B)/test-usb.img

cleanchroot:
	scripts/userns.sh rm -rf $(B)/chroot

status:
	@python3 scripts/buildstatus.py $(IMG_I686)
	@python3 scripts/buildstatus.py cross

clean:
	scripts/userns.sh rm -rf $(B)
	rm -f $(IMGS) $(IMGS:=.tmp) $(ISOS) $(QEMU_TARS) $(QEMU_TARS:=.tmp) $(OVAS) $(OVAS:=.tmp.ova)

distclean: clean
	rm -rf vendor/pkg vendor/pkg-aarch64 vendor/pkg-x86_64

endif
