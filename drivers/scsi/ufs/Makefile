# SPDX-License-Identifier: GPL-2.0
# The UFS host driver of the Qualcomm vendor kernel, on the UFS core of Linux 7.3
ccflags-y := -I$(srctree)/drivers/ufs/core -I$(srctree)/drivers/ufs/host

obj-$(CONFIG_SCSI_UFSHCD_QTI) += ufs_qcom.o
ufs_qcom-y := ufs-qcom.o
ufs_qcom-$(CONFIG_SCSI_UFS_CRYPTO_QTI) += ufshcd-crypto-qti.o
obj-$(CONFIG_OPLUS_FEATURE_UFS_DRIVER) += oplus_ufs/
