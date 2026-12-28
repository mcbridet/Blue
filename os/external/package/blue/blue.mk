################################################################################
#
# blue
#
################################################################################

# Blue's tree: os/build.sh's copy of what builds it (else the tree this is in, disk images and all)
BLUE_TREE ?= $(realpath $(BR2_EXTERNAL_BLUE_PATH)/../..)
BLUE_VERSION = $(shell sed -n 's/^\#define BLUE_VERSION "\(.*\)"/\1/p' $(BLUE_TREE)/src/version.h)
BLUE_SITE = $(BLUE_TREE)
BLUE_SITE_METHOD = local
BLUE_LICENSE = AGPL-3.0-only
BLUE_LICENSE_FILES = LICENSE THIRD-PARTY-NOTICES.md
# (loaded as it runs, not linked)
BLUE_DEPENDENCIES = sdl2 slirp libusb

# (CFLAGS from the environment, so that Blue's Makefile adds its own to them)
define BLUE_BUILD_CMDS
	$(TARGET_MAKE_ENV) CC="$(TARGET_CC)" CXX="$(TARGET_CXX)" CFLAGS="-O3 -g" CXXFLAGS="-O3 -g" \
		LDFLAGS="$(TARGET_LDFLAGS) -g" $(MAKE) -C $(@D) build/blue
endef

define BLUE_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/build/blue $(TARGET_DIR)/usr/bin/blue
endef

$(eval $(generic-package))
