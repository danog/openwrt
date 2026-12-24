include $(TOPDIR)/rules.mk

PKG_NAME:=fxsd
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-or-later

include $(INCLUDE_DIR)/package.mk

# The Silicon Labs ProSLIC API is proprietary ("no dissemination") and is NOT part of this tree.
# Build with: make package/fxsd/compile PROSLIC_API_DIR=/path/to/api   (containing src/, inc/,
# patch_files/ of the Si3228x API, e.g. recovered from Zyxel's EX5601-T0 GPL release). The
# resulting binary contains that API: don't redistribute it.
PROSLIC_API_DIR ?=

define Package/fxsd
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Phone port (FXS) daemon for the Zyxel EX5601-T0 (Si3228x ProSLIC)
  DEPENDS:=@TARGET_mediatek_filogic +alsa-lib +kmod-spi-dev +kmod-sound-soc-mt7986-slic
endef

define Package/fxsd/description
  Initialises the EX5601-T0's Si32282 ProSLIC through spidev with the Silicon Labs ProSLIC API
  (not included, see the Makefile), keeps the PCM clock running through the mt7986-slic ALSA
  card, polls hook state and accepts ring/tone/linefeed commands. Experimental, see README.md.
endef

define Build/Prepare
	@if [ -z "$(PROSLIC_API_DIR)" ] || [ ! -f "$(PROSLIC_API_DIR)/src/si3228x_intf.c" ]; then \
		echo "fxsd: set PROSLIC_API_DIR to a Silicon Labs ProSLIC API copy (src/ inc/ patch_files/); it is not distributed" >&2; \
		exit 1; \
	fi
	mkdir -p $(PKG_BUILD_DIR)/api
	$(CP) ./src/. $(PKG_BUILD_DIR)/
	$(CP) $(PROSLIC_API_DIR)/src $(PROSLIC_API_DIR)/inc $(PROSLIC_API_DIR)/patch_files $(PKG_BUILD_DIR)/api/
endef

define Build/Compile
	$(MAKE) -C $(PKG_BUILD_DIR) CC="$(TARGET_CC)" CFLAGS="$(TARGET_CFLAGS) $(TARGET_CPPFLAGS)" \
		LDFLAGS="$(TARGET_LDFLAGS)" API=api fxsd
endef

define Package/fxsd/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/fxsd $(1)/usr/sbin/
endef

$(eval $(call BuildPackage,fxsd))
