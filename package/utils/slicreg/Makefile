include $(TOPDIR)/rules.mk

PKG_NAME:=slicreg
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-or-later

include $(INCLUDE_DIR)/package.mk

define Package/slicreg
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Read/write Silicon Labs ProSLIC (Si3228x) registers through spidev
  DEPENDS:=+kmod-spi-dev
endef

define Package/slicreg/description
  Debug tool for the Zyxel EX5601-T0 phone port: reads and writes the Si3228x ProSLIC's
  registers over /dev/spidev1.0 with the framing MediaTek's GPL driver uses (SPI mode 3, 4 MHz,
  read = write [0x60|chan, reg] then read 2 bytes; write = [0x20|chan, reg, val, val]).
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -Wall -o $(PKG_BUILD_DIR)/slicreg $(PKG_BUILD_DIR)/slicreg.c
endef

define Package/slicreg/install
	$(INSTALL_DIR) $(1)/usr/bin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/slicreg $(1)/usr/bin/
endef

$(eval $(call BuildPackage,slicreg))
