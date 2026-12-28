# SPDX-License-Identifier: GPL-2.0-only
LAHAINA_BASES := lahaina.dtb lahaina-v2.dtb lahaina-v2.1.dtb
LAHAINA_OVERLAYS := lemonadep-19815-overlay.dtbo lemonadep-19815-overlay-t0.dtbo \
	lemonade-19825-overlay.dtbo lemonadev-2080a-overlay.dtbo

# The SELinux labels of the ROM need the PCIe node name "qcom,pcie"
DTC_FLAGS += -Wno-pci_bridge

# Apply every overlay to every base to find errors at build time
add-overlays = $(foreach o,$1,$(foreach b,$2,$(eval $(basename $b)-$(basename $o)-dtbs = $b $o) $(basename $b)-$(basename $o).dtb))

dtb-$(CONFIG_ARCH_LAHAINA) += $(LAHAINA_BASES) $(LAHAINA_OVERLAYS)
dtb-$(CONFIG_ARCH_LAHAINA) += $(call add-overlays,$(LAHAINA_OVERLAYS),$(LAHAINA_BASES))

# The overlays keep the .dts names of the 5.4 kernel
$(obj)/%.dtbo: $(src)/%.dts FORCE
	$(call if_changed_dep,dtc)
