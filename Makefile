VERSION := 1.0.11

UNAME := $(shell uname -s)

.PHONY: help all img iso ova up sumcheck tinybuildcheck $(PLATFORMS) $(addsuffix _iso,$(PLATFORMS)) 486 686 64 64v3 arm64 dist dist_nosign dist86 dist86_nosign dist_full dist_full_nosign sign createsign package check scriptcheck bump-patch bump-minor bump-major release verify upgrade upgrade-base packages cross orbiton aarch64packages x86_64packages fetch sources licenses lock lock-aarch64 lock-x86_64 lock-check vendor-release autoupdate latest import srcinfo icons alpine-pins abicheck test compilers patchcheck sourcecheck fuzzelcheck tinyshellcheck run boottest qemutest $(addprefix boottest-,$(PLATFORMS)) status cleantest cleanchroot clean distclean FORCE

ifeq ($(UNAME),Darwin)
include mac/mac.mk
else
ifeq ($(MAKELEVEL),0)
TOOL_GOALS := autoupdate latest import srcinfo icons alpine-pins abicheck lock lock-aarch64 lock-x86_64 lock-check sumcheck tinyshellcheck sourcecheck
CHECK_GOALS := $(filter-out help status clean distclean cleantest cleanchroot,$(or $(MAKECMDGOALS),help))
ifneq ($(CHECK_GOALS),)
HOST_DEPS := bash git python rust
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
SIGN_HOME ?= $(HOME)/.config/tinyhat/gnupg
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
export CCACHE_MAXSIZE ?= 30G
export KEEP_SOURCES ?= 0
SB_KEYS ?= $(HOME)/.local/share/tinyhat/secureboot

ifeq (,$(findstring -j,$(MAKEFLAGS)))
MAKEFLAGS += -j$(shell nproc)
endif

PLATFORMS := $(shell sed -n 's/^\[platform\.\(.*\)\]$$/\1/p' distro.toml)
X86_PLATFORMS := $(filter i% x86%,$(PLATFORMS))
platform_files = $(foreach f,$(shell python3 scripts/distro.py platform $(1) formats 2>/dev/null),$(B)/tinyhat-$(1).$(f))
IMG_I686 := $(B)/tinyhat-i686.img
IMGS := $(foreach p,$(PLATFORMS),$(B)/tinyhat-$(p).img)
DIST86_FILES := $(foreach p,$(X86_PLATFORMS),$(call platform_files,$(p)))
DIST_FULL_FILES := $(foreach p,$(PLATFORMS),$(call platform_files,$(p)))
ISOS := $(filter %.iso,$(DIST_FULL_FILES))
OVAS := $(filter %.ova,$(DIST_FULL_FILES))
NINJA = scripts/withlock.sh $(B)/.ninja.lock ninja $(NINJA_FLAGS) -f $(B)/pkgs.ninja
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
define nl


endef

define target
	@printf '  $(C_TGT)%-17s$(C_OFF) %s\n' $(1) $(2)
endef

help:
	@printf '\n$(C_HEAD)Tiny Hat $(VERSION)$(C_OFF)\n'
	@printf '$(C_HEAD2)A tiny Linux distro for retro gamedev on limited devices$(C_OFF)\n\n'
	@printf '$(C_GRP)Working on packages$(C_OFF)\n'
	$(call target,up,"after editing or upgrading packages: pkgrel$(comma) checksums$(comma) .SRCINFO$(comma) locks (PKG=\"a b\"$(comma) ALL=1)")
	$(call target,package,"build one package: make package NAME=foo (ARCH=i486$(comma) x86_64$(comma) aarch64; x86_64 by default)")
	$(call target,check,"the quick checks to run before a commit or push")
	$(call target,test,"make check$(comma) plus the slower checks (lock$(comma) patches$(comma) sources$(comma) fuzzel)")
	$(call target,status,"show what still needs building")
	@printf '\n$(C_GRP)Versions and releases$(C_OFF)\n'
	$(call target,bump-patch,"$(VERSION) -> the next patch version (also bump-minor and bump-major)")
	$(call target,release,"everything for tagging v$(VERSION): checks$(comma) full build and QEMU tests$(comma) upgrade layers$(comma) signature")
	$(call target,verify,"check the signature and checksums of $(B)/dist against the keyring that Tiny Hat ships")
	$(call target,upgrade-base,"after publishing a release: make it the base that later upgrade layers go over")
	$(call target,createsign,"make the key that make sign uses$(comma) certified by your smartcard key")
	@printf '\n$(C_GRP)Images$(C_OFF)\n'
	$(foreach p,$(PLATFORMS),$(call target,$(p),"$(B)/tinyhat-$(p).img$(comma) the Tiny Hat $(shell python3 scripts/distro.py platform $(p) label) image")$(nl))
	@printf '  (also 486$(comma) 686$(comma) 64$(comma) 64v3 and arm64; PLATFORM_iso makes the .iso)\n'
	@printf '\n$(C_GRP)Groups and release steps$(C_OFF)\n'
	$(call target,iso,"every .iso")
	$(call target,ova,"every VirtualBox appliance (.ova)")
	$(call target,all,"every file of every platform")
	$(call target,dist86,"release files for the x86 images in $(B)/dist$(comma) signed (also: dist)")
	$(call target,dist86_nosign,"the same$(comma) not signed (also: dist_nosign)")
	$(call target,dist_full,"release files for every image$(comma) signed")
	$(call target,dist_full_nosign,"the same$(comma) not signed")
	$(call target,upgrade,"upgrade layers for running systems in $(B)/dist$(comma) after make dist* (before make sign)")
	$(call target,sign,"sign $(B)/dist/SHA256SUMS")
	@printf '\n$(C_GRP)Packages and maintenance$(C_OFF)\n'
	$(call target,packages,"build or fetch every package the images need")
	$(call target,cross,"build the i486 packages of [image-orbiton] from our TINYBUILDs$(comma) with the i486-cross toolchain")
	$(call target,orbiton,"$(B)/tinyhat-orbiton.img with only GRUB$(comma) Linux and Orbiton$(comma) from those packages")
	$(call target,sumcheck,"check the checksums of the files in the package directories")
	$(call target,icons,"draw the Tiny Hat icon theme of tinyhat-desktop (scripts/mkicons.py)")
	$(call target,alpine-pins,"update the pinned Alpine packages of tinyhat-alpine")
	$(call target,abicheck,"check that our libraries export what Arch's do (ARCH=x86_64 or aarch64)")
	$(call target,lock,"update distro.lock")
	$(call target,lock-check,"check that distro.lock is up to date")
	$(call target,lock-x86_64,"lock the prebuilt Arch Linux packages for the x86_64 image")
	$(call target,autoupdate,"update TINYBUILDs to newer versions")
	$(call target,latest,"list TINYBUILDs that are behind upstream (pkgctl version check)")
	$(call target,patchcheck,"run prepare() of the packages with patches$(comma) or of PKG=\"a b\"")
	$(call target,boottest,"boot every image headless in QEMU (also boottest-i486 and so on)")
	$(call target,qemutest,"boot the i486$(comma) i686$(comma) x86_64 and aarch64 images in QEMU$(comma) one at a time")
	$(call target,run,"boot the i686 image in QEMU")
	$(call target,clean,"remove build output")
	@printf '\n'

define platform_rules
$(1): $$(NINJA_DEPS)
	$$(NINJA) $(B)/tinyhat-$(1).img

$(1)_iso: $$(NINJA_DEPS)
	$$(NINJA) $(B)/tinyhat-$(1).iso

boottest-$(1):
	@[ -f $(B)/tinyhat-$(1).img ] || $$(MAKE) --no-print-directory $(B)/tinyhat-$(1).img
	python3 scripts/qemutest.py $(B)/tinyhat-$(1).img
	$(if $(filter x86_64%,$(1)),python3 scripts/qemutest.py $(B)/tinyhat-$(1).img --uefi)
endef
$(foreach p,$(PLATFORMS),$(eval $(call platform_rules,$(p))))

486: i486

686: i686

64: x86_64

64v3: x86_64_v3

arm64: aarch64

img: $(NINJA_DEPS)
	$(NINJA) $(IMGS)

iso: $(NINJA_DEPS)
	$(NINJA) $(ISOS)

ova: $(NINJA_DEPS)
	$(NINJA) $(OVAS)

all: $(NINJA_DEPS)
	$(NINJA) $(DIST_FULL_FILES)

# The package builds run in ninja: scripts/build_planner.py writes the plan as data (build/plan.json) and as the builds
# (build/pkgs.ninja), and make asks ninja for a build (build/pkg/KIND/BASE) or a group of them (build/pkg/group/NAME).
# A build's cache key (scripts/buildpackage.sh) decides whether it builds; its stamp changes only when its packages
# did, so what depends on it runs only then
$(B)/pkgs.ninja $(B)/plan.json &: scripts/build_planner.py scripts/pkg.py scripts/distro.py scripts/srcinfo.py scripts/plan.sh scripts/mkinitramfs.sh distro.toml distro.lock $(wildcard packages/*) $(shell find packages -type f ! -name .SRCINFO)
	@# The x86_64 and aarch64 locks follow the TINYBUILDs and distro.toml (like the build tools of the cross builds),
	@# from the package databases already downloaded: newer Arch Linux packages come only with make lock-x86_64 and
	@# make lock-aarch64 with REFRESH=1
	scripts/plan.sh

# How many packages build at once (PKG_JOBS, a heavy build counting as one), and one heavy build at a time
$(B)/pools.ninja: FORCE
	@mkdir -p $(B)
	@printf 'pool build\n  depth = %s\npool heavy\n  depth = 1\n' $$(( $(PKG_JOBS) > 1 ? $(PKG_JOBS) - 1 : 1 )) >$@.new
	@if cmp -s $@.new $@; then rm -f $@.new; else mv -f $@.new $@; fi

# One ninja at a time, and one ninja run for what one make asks for: the file goals on the command line (like make
# build/tinyhat-i686.img build/tinyhat-x86_64.img) go to ninja together. The image steps come from [platform.*] in
# distro.toml (build/images.ninja, written by scripts/build_planner.py)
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
	python3 scripts/build_planner.py toolpkgs

# Lock the prebuilt Arch Linux ARM packages for the aarch64 and Raspberry Pi images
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
	scripts/sumcheck.sh

tinybuildcheck:
	scripts/checktinybuilds.sh

icons:
	python3 scripts/mkicons.py packages/tinyhat-desktop/root/usr/share/icons/tinyhat

alpine-pins:
	scripts/alpine-pins.sh

abicheck:
	scripts/abicheck.sh $(or $(ARCH),x86_64)

compilers: $(NINJA_DEPS)
	$(NINJA) $(B)/.buildroot $(B)/.buildroot-x86_64 $(B)/.buildroot-aarch64 $(B)/pkg/x86_64/i486-cross $(B)/pkg/x86_64/aarch64-cross

patchcheck: $(NINJA_DEPS)
	$(NINJA) $(B)/.buildroot
	scripts/patchcheck.sh $(PKG)

sourcecheck:
	scripts/sourcecheck.sh

fuzzelcheck:
	scripts/fuzzelcheck.sh

TINYSHELL_FILES := packages/makep/root/usr/bin/makep packages/makep/root/etc/makep.conf $(wildcard packages/makep/root/etc/makep.d/*.tsh) $(wildcard packages/*/TINYBUILD) $(wildcard packages/tinyhat-tinybuilds/*/TINYBUILD) packages/linux-tinyhat/kernel.tsh

tinyshellcheck:
	@scripts/tinyshell.sh -n $(TINYSHELL_FILES)
	@scripts/tinyshell.sh --test
	@echo "tinyshell files: ok"

package:
	@test -n "$(NAME)" || { echo "usage: make package NAME=foo [ARCH=x86_64]" >&2; exit 1; }
	scripts/rebuild.sh $(or $(ARCH),x86_64) $(NAME)

check: sumcheck tinybuildcheck tinyshellcheck scriptcheck

test: check lock-check patchcheck sourcecheck fuzzelcheck

scriptcheck:
	@for f in packages/tinyhat-*/root/usr/bin/* scripts/*.sh; do head -1 "$$f" | grep -qE 'fish|tinyshell' || sh -n "$$f" || exit 1; done
	@for f in *.sh scripts/*.sh scripts/rust-cross/* scripts/makeinfo-stub; do grep -qx 'main() {' "$$f" && [ "$$(tail -n 1 "$$f")" = 'main "$$@"; exit' ] || { echo "$$f: put the script body in main() { ... } and end with: main \"\$$@\"; exit (so that editing it cannot break a running build)" >&2; exit 1; }; done
	@echo "shell scripts: ok"
	@if [ -d $(B)/buildroot ] && grub=$$(python3 scripts/pkg.py repofile $(B)/repo i486 grub 2>/dev/null); then \
		mkdir -p $(B)/qmt/gsc && bsdtar -xf "$$grub" -C $(B)/qmt/gsc usr/bin/grub-script-check && \
		scripts/inbuildroot.sh $(B)/buildroot --bind $(CURDIR)/config /cfg --bind $(CURDIR)/$(B)/qmt/gsc /gsc /gsc/usr/bin/grub-script-check /cfg/grub.cfg; \
	else grub-script-check config/grub.cfg; fi
	@echo "grub.cfg: ok"
	@python3 -c 'import ast, sys; [ast.parse(open(f).read(), f) for f in sys.argv[1:]]' scripts/*.py
	@echo "python scripts: ok"
	@clang -Wall -Wextra -Werror -fsyntax-only packages/tinyhat-mountroot/main.c
	@echo "tinyhat-mountroot: ok"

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

upgrade:
	scripts/mkupgrade.sh layers $(VERSION) $(PLATFORMS)

upgrade-base:
	scripts/mkupgrade.sh base $(VERSION) $(PLATFORMS)

bump-patch bump-minor bump-major:
	@new=$$(echo $(VERSION) | awk -F. -v p=$(@:bump-%=%) '{ if (p == "major") print $$1 + 1 ".0.0"; else if (p == "minor") print $$1 "." $$2 + 1 ".0"; else print $$1 "." $$2 "." $$3 + 1 }'); \
	sed -i "s/^VERSION := $(VERSION)$$/VERSION := $$new/" Makefile && \
	sed -i "s/^\* Version: $(VERSION)$$/* Version: $$new/" README.md && \
	echo "Tiny Hat $(VERSION) -> $$new (Makefile and README.md)"

release: check
	./build.sh --test
	@$(MAKE) --no-print-directory upgrade sign verify
	@echo
	@echo "Tiny Hat $(VERSION) is ready in $(B)/dist. Next:"
	@echo "  git commit -a && git tag v$(VERSION) && git push && git push --tags"
	@echo "  upload $(B)/dist/* to the GitHub release v$(VERSION)"
	@echo "  make upgrade-base, if later releases should be upgrade layers over this one"
	@echo "  make bump-patch, to start on the next version"

verify:
	@test -f $(B)/dist/SHA256SUMS.asc || { echo "make verify: no $(B)/dist/SHA256SUMS.asc, run make sign first" >&2; exit 1; }
	@gpgv --keyring $(CURDIR)/packages/tinyhat-keyring/tinyhat.gpg $(B)/dist/SHA256SUMS.asc $(B)/dist/SHA256SUMS 2>/dev/null || \
		{ echo "make verify: SHA256SUMS.asc is not signed by a key in packages/tinyhat-keyring, so Tiny Hat would refuse the upgrade" >&2; exit 1; }
	@cd $(B)/dist && sha256sum --quiet -c SHA256SUMS
	@echo "make verify: $(B)/dist is signed by a key that Tiny Hat trusts, and every checksum matches"

sign:
	@test -f $(B)/dist/SHA256SUMS || { echo "make sign: no $(B)/dist/SHA256SUMS, run make dist86_nosign or dist_full_nosign first" >&2; exit 1; }
	@if [ -z "$$GPG_KEY" ] && [ -d $(SIGN_HOME) ]; then export GNUPGHOME=$(SIGN_HOME); fi; \
	gpg --batch --yes --armor --detach-sign $${GPG_KEY:+-u "$$GPG_KEY"} -o $(B)/dist/SHA256SUMS.asc $(B)/dist/SHA256SUMS
	@[ ! -f config/tinyhat-signing.asc ] || cp config/tinyhat-signing.asc $(B)/dist/
	@ls -l $(B)/dist/SHA256SUMS.asc

createsign:
	@mkdir -p -m 700 $(SIGN_HOME)
	@GNUPGHOME=$(SIGN_HOME) gpg --list-secret-keys --with-colons 2>/dev/null | grep -q '^sec' || \
		GNUPGHOME=$(SIGN_HOME) gpg --batch --passphrase '' --quick-gen-key 'Tiny Hat image signing key' ed25519 sign 2y
	@fpr=$$(GNUPGHOME=$(SIGN_HOME) gpg --list-secret-keys --with-colons | awk -F: '/^fpr/ { print $$10; exit }'); \
	cert=$${CERT_KEY:-$$(gpg --card-status --with-colons 2>/dev/null | awk -F: '/^fpr/ { print $$2; exit }')}; \
	[ -n "$$cert" ] || { echo "make createsign: insert the smartcard, or set CERT_KEY to the key that certifies $$fpr" >&2; exit 1; }; \
	GNUPGHOME=$(SIGN_HOME) gpg --armor --export $$fpr | gpg --quiet --import && \
	gpg -u "$$cert!" --quick-sign-key $$fpr && \
	gpg --armor --export-options export-clean --export $$fpr > config/tinyhat-signing.asc && \
	GNUPGHOME=$(SIGN_HOME) gpg --quiet --import config/tinyhat-signing.asc && \
	gpg --check-sigs $$fpr | grep -q "^sig!.*$${cert#$${cert%????????????????}}" && \
	echo "make createsign: $$fpr is certified by $$cert; its public key is in config/tinyhat-signing.asc"

fetch: sources

sources: $(SOURCES)

vendor/src/%:
	python3 scripts/pkg.py source vendor/src $*

packages: $(NINJA_DEPS)
	$(NINJA) $(B)/pkg/group/packages

cross: $(NINJA_DEPS)
	$(NINJA) $(B)/pkg/group/cross

# tinyhat-orbiton.img with only GRUB, Linux and Orbiton, from the packages that "make cross" builds
orbiton: $(NINJA_DEPS)
	$(NINJA) $(B)/pkg/group/cross $(B)/vmlinuz-i486 $(B)/.buildroot-x86_64 $(B)/pkg/x86_64/mtools
	scripts/userns.sh scripts/mkimg-orbiton.sh

aarch64packages: $(NINJA_DEPS)
	$(NINJA) $(B)/pkg/group/aarch64

x86_64packages: $(NINJA_DEPS)
	$(NINJA) $(B)/pkg/group/x86_64

licenses: $(NINJA_DEPS)
	$(NINJA) $(foreach p,$(PLATFORMS),$(B)/.licenses-$(p))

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

boottest: $(addprefix boottest-,$(PLATFORMS))

qemutest:
	$(MAKE) -j1 $(addprefix boottest-,$(filter-out rpi3 rpi4 rpi5,$(PLATFORMS)))

cleantest:
	rm -rf $(B)/qmt $(B)/test-usb.img

cleanchroot:
	scripts/userns.sh rm -rf $(B)/chroot

status:
	@python3 scripts/buildstatus.py $(B)/tinyhat-i486.img
	@python3 scripts/buildstatus.py $(B)/tinyhat-i686.img
	@python3 scripts/buildstatus.py cross

clean:
	scripts/userns.sh rm -rf $(B)
	rm -f $(IMGS) $(IMGS:=.tmp) $(ISOS) $(OVAS) $(OVAS:=.tmp.ova)

distclean: clean
	rm -rf vendor/pkg vendor/pkg-aarch64 vendor/pkg-x86_64

endif
