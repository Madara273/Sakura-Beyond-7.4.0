/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2020, The Linux Foundation. All rights reserved.
 */

#ifndef _UFSHCD_CRYPTO_QTI_H
#define _UFSHCD_CRYPTO_QTI_H

#include <ufs/ufshcd.h>

#if IS_ENABLED(CONFIG_SCSI_UFS_CRYPTO_QTI)
int ufshcd_crypto_qti_init_crypto(struct ufs_hba *hba);
void ufshcd_crypto_qti_enable(struct ufs_hba *hba);
void ufshcd_crypto_qti_disable(struct ufs_hba *hba);
int ufshcd_crypto_qti_resume(struct ufs_hba *hba);
int ufshcd_crypto_qti_debug(struct ufs_hba *hba);
#else
static inline int ufshcd_crypto_qti_init_crypto(struct ufs_hba *hba)
{
	return 0;
}
static inline void ufshcd_crypto_qti_enable(struct ufs_hba *hba) {}
static inline void ufshcd_crypto_qti_disable(struct ufs_hba *hba) {}
static inline int ufshcd_crypto_qti_resume(struct ufs_hba *hba)
{
	return 0;
}
static inline int ufshcd_crypto_qti_debug(struct ufs_hba *hba)
{
	return 0;
}
#endif /* CONFIG_SCSI_UFS_CRYPTO_QTI */
#endif /* _UFSHCD_CRYPTO_QTI_H */
