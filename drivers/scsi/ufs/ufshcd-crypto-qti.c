// SPDX-License-Identifier: GPL-2.0-only
/*
 * UFS Crypto ops QTI implementation.
 *
 * Copyright (c) 2020-2021, Linux Foundation. All rights reserved.
 */

#include <linux/blk-crypto-profile.h>
#include <linux/crypto-qti-common.h>
#include <linux/platform_device.h>
#include <ufs/ufshci.h>

#include "ufs-qcom.h"
#include "ufshcd-crypto-qti.h"

#define MINIMUM_DUN_SIZE 512
#define MAXIMUM_DUN_SIZE 65536

static void *ufshcd_crypto_qti_priv(struct ufs_hba *hba)
{
	struct ufs_qcom_host *host = ufshcd_get_variant(hba);

	return host->crypto_priv;
}

static uint8_t get_data_unit_size_mask(unsigned int data_unit_size)
{
	if (data_unit_size < MINIMUM_DUN_SIZE ||
		data_unit_size > MAXIMUM_DUN_SIZE ||
	    !is_power_of_2(data_unit_size))
		return 0;

	return data_unit_size / MINIMUM_DUN_SIZE;
}

static enum blk_crypto_mode_num ufshcd_blk_crypto_qti_mode_num_for_alg_dusize(
					enum ufs_crypto_alg ufs_crypto_alg,
					enum ufs_crypto_key_size key_size)
{
	/*
	 * This is currently the only mode that UFS and blk-crypto both support.
	 */
	if (ufs_crypto_alg == UFS_CRYPTO_ALG_AES_XTS &&
		key_size == UFS_CRYPTO_KEY_SIZE_256)
		return BLK_ENCRYPTION_MODE_AES_256_XTS;

	return BLK_ENCRYPTION_MODE_INVALID;
}

static int ufshcd_crypto_qti_cap_find(struct ufs_hba *hba,
				      const struct blk_crypto_key *key,
				      u8 data_unit_mask)
{
	int i;

	for (i = 0; i < hba->crypto_capabilities.num_crypto_cap; i++) {
		union ufs_crypto_cap_entry cap = hba->crypto_cap_array[i];

		if (ufshcd_blk_crypto_qti_mode_num_for_alg_dusize(
				cap.algorithm_id, cap.key_size) ==
		    key->crypto_cfg.crypto_mode &&
		    (cap.sdus_mask & data_unit_mask))
			return i;
	}

	return -EINVAL;
}

/*
 * The block layer resumes the controller before it calls these functions, and
 * the UFS core calls the first one while it resumes the controller itself.
 */
static int ufshcd_crypto_qti_keyslot_program(struct blk_crypto_profile *profile,
					     const struct blk_crypto_key *key,
					     unsigned int slot)
{
	struct ufs_hba *hba = ufs_hba_from_crypto_profile(profile);
	int err;
	u8 data_unit_mask;
	int crypto_alg_id;

	data_unit_mask = get_data_unit_size_mask(key->crypto_cfg.data_unit_size);
	if (!data_unit_mask)
		return -EINVAL;

	crypto_alg_id = ufshcd_crypto_qti_cap_find(hba, key, data_unit_mask);
	if (crypto_alg_id < 0)
		return crypto_alg_id;

	ufshcd_hold(hba);
	err = crypto_qti_keyslot_program(ufshcd_crypto_qti_priv(hba), key, slot,
					 data_unit_mask, crypto_alg_id);
	ufshcd_release(hba);
	if (err)
		pr_err("%s: failed with error %d\n", __func__, err);

	return err;
}

static int ufshcd_crypto_qti_keyslot_evict(struct blk_crypto_profile *profile,
					   const struct blk_crypto_key *key,
					   unsigned int slot)
{
	struct ufs_hba *hba = ufs_hba_from_crypto_profile(profile);
	int err;

	/*
	 * The UFS core clears all slots at boot, without a key. They are empty
	 * then, and the key manager reports an error for an empty slot.
	 */
	if (!key)
		return 0;

	ufshcd_hold(hba);
	err = crypto_qti_keyslot_evict(ufshcd_crypto_qti_priv(hba), slot);
	ufshcd_release(hba);
	if (err)
		pr_err("%s: failed with error %d\n", __func__, err);

	return err;
}

static int ufshcd_crypto_qti_derive_sw_secret(struct blk_crypto_profile *profile,
					      const u8 *eph_key,
					      size_t eph_key_size,
					      u8 sw_secret[BLK_CRYPTO_SW_SECRET_SIZE])
{
	struct ufs_hba *hba = ufs_hba_from_crypto_profile(profile);
	int err;

	ufshcd_hold(hba);
	err = crypto_qti_derive_raw_secret(ufshcd_crypto_qti_priv(hba),
					   eph_key, eph_key_size, sw_secret,
					   BLK_CRYPTO_SW_SECRET_SIZE);
	ufshcd_release(hba);

	return err;
}

static const struct blk_crypto_ll_ops ufshcd_crypto_qti_ops = {
	.keyslot_program	= ufshcd_crypto_qti_keyslot_program,
	.keyslot_evict		= ufshcd_crypto_qti_keyslot_evict,
	.derive_sw_secret	= ufshcd_crypto_qti_derive_sw_secret,
};

static int ufshcd_hba_init_crypto_qti_spec(struct ufs_hba *hba)
{
	struct blk_crypto_profile *profile = &hba->crypto_profile;
	int cap_idx;
	int err;
	enum blk_crypto_mode_num blk_mode_num;

	hba->crypto_capabilities.reg_val =
			  cpu_to_le32(ufshcd_readl(hba, REG_UFS_CCAP));
	hba->crypto_cfg_register =
		 (u32)hba->crypto_capabilities.config_array_ptr * 0x100;
	hba->crypto_cap_array =
		 devm_kcalloc(hba->dev,
				hba->crypto_capabilities.num_crypto_cap,
				sizeof(hba->crypto_cap_array[0]),
				GFP_KERNEL);
	if (!hba->crypto_cap_array)
		return -ENOMEM;

	/* The actual number of configurations supported is (CFGC+1) */
	err = devm_blk_crypto_profile_init(hba->dev, profile,
				hba->crypto_capabilities.config_count + 1);
	if (err)
		return err;

	profile->ll_ops = ufshcd_crypto_qti_ops;
	/* UFS only supports 8 bytes for any DUN */
	profile->max_dun_bytes_supported = 8;
	profile->key_types_supported = BLK_CRYPTO_KEY_TYPE_HW_WRAPPED;
	profile->dev = hba->dev;

	/*
	 * Store all the capabilities now so that we don't need to repeatedly
	 * access the device each time we want to know its capabilities
	 */
	for (cap_idx = 0; cap_idx < hba->crypto_capabilities.num_crypto_cap;
	     cap_idx++) {
		hba->crypto_cap_array[cap_idx].reg_val =
				cpu_to_le32(ufshcd_readl(hba,
						REG_UFS_CRYPTOCAP +
						cap_idx * sizeof(__le32)));
		blk_mode_num = ufshcd_blk_crypto_qti_mode_num_for_alg_dusize(
				hba->crypto_cap_array[cap_idx].algorithm_id,
				hba->crypto_cap_array[cap_idx].key_size);
		if (blk_mode_num == BLK_ENCRYPTION_MODE_INVALID)
			continue;
		profile->modes_supported[blk_mode_num] |=
			hba->crypto_cap_array[cap_idx].sdus_mask * 512;
	}

	return 0;
}

/* The controller works without crypto too, only the lack of memory is fatal */
int ufshcd_crypto_qti_init_crypto(struct ufs_hba *hba)
{
	struct ufs_qcom_host *host = ufshcd_get_variant(hba);
	struct platform_device *pdev = to_platform_device(hba->dev);
	void __iomem *mmio_base;
	void __iomem *hwkm_ice_mmio;
	int err;

	/* The core must not set up the crypto of the UFS standard */
	hba->quirks |= UFSHCD_QUIRK_CUSTOM_CRYPTO_PROFILE;
	hba->caps &= ~UFSHCD_CAP_CRYPTO;

	if (!(ufshcd_readl(hba, REG_CONTROLLER_CAPABILITIES) &
	      MASK_CRYPTO_SUPPORT))
		return 0;

	mmio_base = devm_platform_ioremap_resource_byname(pdev, "ufs_ice");
	if (IS_ERR(mmio_base)) {
		pr_err("%s: Unable to get ufs_crypto mmio base\n", __func__);
		return 0;
	}

	hwkm_ice_mmio = devm_platform_ioremap_resource_byname(pdev,
							      "ufs_ice_hwkm");
	if (IS_ERR(hwkm_ice_mmio)) {
		pr_err("%s: Error = %ld mapping HWKM memory\n",
			__func__, PTR_ERR(hwkm_ice_mmio));
		return 0;
	}

	err = ufshcd_hba_init_crypto_qti_spec(hba);
	if (err) {
		pr_err("%s: Error initiating crypto capabilities, err %d\n",
					__func__, err);
		return err;
	}

	err = crypto_qti_init_crypto(hba->dev, mmio_base, hwkm_ice_mmio,
				     &host->crypto_priv);
	if (err) {
		pr_err("%s: Error initiating crypto, err %d\n",
					__func__, err);
		host->crypto_priv = NULL;
		return err == -ENOMEM ? err : 0;
	}

	hba->caps |= UFSHCD_CAP_CRYPTO;
	return 0;
}

void ufshcd_crypto_qti_enable(struct ufs_hba *hba)
{
	int err;

	if (!(hba->caps & UFSHCD_CAP_CRYPTO))
		return;

	err = crypto_qti_enable(ufshcd_crypto_qti_priv(hba));
	if (err) {
		pr_err("%s: Error enabling crypto, err %d\n",
				__func__, err);
		ufshcd_crypto_qti_disable(hba);
	}
}

void ufshcd_crypto_qti_disable(struct ufs_hba *hba)
{
	if (hba->caps & UFSHCD_CAP_CRYPTO)
		crypto_qti_disable(ufshcd_crypto_qti_priv(hba));
}

int ufshcd_crypto_qti_resume(struct ufs_hba *hba)
{
	if (!(hba->caps & UFSHCD_CAP_CRYPTO))
		return 0;

	return crypto_qti_resume(ufshcd_crypto_qti_priv(hba));
}

int ufshcd_crypto_qti_debug(struct ufs_hba *hba)
{
	if (!(hba->caps & UFSHCD_CAP_CRYPTO))
		return 0;

	return crypto_qti_debug(ufshcd_crypto_qti_priv(hba));
}

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("UFS Crypto ops QTI implementation");
