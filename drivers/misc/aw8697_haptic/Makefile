# SPDX-License-Identifier: GPL-2.0-only
# for AWINIC AW8697 Haptic, both phones are sold as OnePlus
ccflags-y += -DOPLUS_FEATURE_CHG_BASIC -DCONFIG_OPLUS_HAPTIC_OOS

obj-$(CONFIG_AW8697_HAPTIC) += aw8697.o
obj-$(CONFIG_AW8697_HAPTIC) += haptic.o
haptic-objs := aw8692x.o haptic_hv.o
