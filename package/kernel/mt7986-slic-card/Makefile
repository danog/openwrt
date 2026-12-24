include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=mt7986-slic-card
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0

include $(INCLUDE_DIR)/package.mk

define KernelPackage/sound-soc-mt7986-slic
  SUBMENU:=Sound Support
  TITLE:=MT7986 ETDM PCM card for the Si3228x ProSLIC (Zyxel EX5601-T0 FXS)
  DEPENDS:=@TARGET_mediatek_filogic +kmod-sound-soc-mt7986
  FILES:=$(PKG_BUILD_DIR)/mt7986-slic.ko
  AUTOLOAD:=$(call AutoProbe,mt7986-slic)
endef

define KernelPackage/sound-soc-mt7986-slic/description
  ALSA SoC card linking the MT7986 AFE (DL1/UL1 -> ETDM) to the phone port's ProSLIC
  as 8 kHz PCM, MT7986 clock master, with ASoC's dummy codec.
endef

define Build/Compile
	$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" modules
endef

$(eval $(call KernelPackage,sound-soc-mt7986-slic))
