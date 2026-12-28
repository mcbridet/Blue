################################################################################
#
# blue-splash
#
################################################################################

BLUE_SPLASH_VERSION = 1
BLUE_SPLASH_SITE = $(BR2_EXTERNAL_BLUE_PATH)/package/blue-splash/src
BLUE_SPLASH_SITE_METHOD = local
BLUE_SPLASH_LICENSE = AGPL-3.0-only

# Blue's icon at two sizes, from Blue's art (the same tree as Blue's: package/blue/blue.mk)
BLUE_SPLASH_ICONS = $(BLUE_TREE)/art/png/blue-128.png $(BLUE_TREE)/art/png/blue-256.png

define BLUE_SPLASH_BUILD_CMDS
	python3 $(@D)/png2h.py $(BLUE_SPLASH_ICONS) > $(@D)/icons.h
	$(TARGET_CC) $(TARGET_CFLAGS) -std=c11 -Wall -Wextra -o $(@D)/blue-splash $(@D)/blue-splash.c $(TARGET_LDFLAGS)
endef

define BLUE_SPLASH_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/blue-splash $(TARGET_DIR)/usr/bin/blue-splash
endef

$(eval $(generic-package))
