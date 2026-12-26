/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2017-2021, The Linux Foundation. All rights reserved.
 *
 */

#ifndef __LLCC_SLICE_H__
#define __LLCC_SLICE_H__

#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/soc/qcom/llcc-qcom.h>

/* Names of the use cases in the slice tables of the vendor */
#define LLCC_MDMHW		LLCC_MODHW
#define LLCC_WLNHW		LLCC_WLHW
#define LLCC_DRE		LLCC_ECC
#define LLCC_MDMVPE		LLCC_MODPE
#define LLCC_WRTCH		LLCC_WRCACHE
#define LLCC_CMPT1		LLCC_CAMEXP0
#define LLCC_MDMCLD2		LLCC_MDMCLAD2

/**
 * llcc_slice_config - Data associated with the llcc slice
 * @usecase_id: usecase id for which the llcc slice is used
 * @slice_id: llcc slice id assigned to each slice
 * @max_cap: maximum capacity of the llcc slice
 * @priority: priority of the llcc slice
 * @fixed_size: whether the llcc slice can grow beyond its size
 * @bonus_ways: bonus ways associated with llcc slice
 * @res_ways: reserved ways associated with llcc slice
 * @cache_mode: mode of the llcc slice
 * @probe_target_ways: Probe only reserved and bonus ways on a cache miss
 * @dis_cap_alloc: Disable capacity based allocation
 * @write_scid_en: Enables write cache support for a given scid.
 * @retain_on_pc: Retain through power collapse
 * @activate_on_init: activate the slice on init
 */
struct llcc_slice_config {
	u32 usecase_id;
	u32 slice_id;
	u32 max_cap;
	u32 priority;
	bool fixed_size;
	u32 bonus_ways;
	u32 res_ways;
	u32 cache_mode;
	u32 probe_target_ways;
	bool dis_cap_alloc;
	bool write_scid_en;
	bool retain_on_pc;
	bool activate_on_init;
};

/**
 * llcc_slice_drv_data - Data associated with the llcc driver
 * @regmap: regmap associated with the llcc device
 * @bcast_regmap: regmap associated with llcc broadcast offset
 * @cfg: pointer to the data structure for slice configuration
 * @lock: mutex associated with each slice
 * @cfg_size: size of the config data table
 * @max_slices: max slices as read from device tree
 * @num_banks: Number of llcc banks
 * @bitmap: Bit map to track the active slice ids
 * @offsets: Pointer to the bank offsets array
 * @ecc_irq: interrupt for llcc cache error detection and reporting
 */
struct llcc_slice_drv_data {
	struct regmap *regmap;
	struct regmap *bcast_regmap;
	const struct llcc_slice_config *cfg;
	struct mutex lock;
	u32 cfg_size;
	u32 max_slices;
	u32 num_banks;
	unsigned long *bitmap;
	u32 *offsets;
	int ecc_irq;
	bool cap_based_alloc_and_pwr_collapse;
};

/**
 * qcom_llcc_probe - program the sct table
 * @pdev: platform device pointer
 * @table: soc sct table
 * @sz: Size of the config table
 */
int qcom_llcc_probe(struct platform_device *pdev,
		    const struct llcc_slice_config *table, u32 sz);

/**
 * qcom_llcc_remove - remove the sct table
 * @pdev: Platform device pointer
 */
int qcom_llcc_remove(struct platform_device *pdev);

int qcom_llcc_tcm_probe(struct platform_device *pdev,
			const struct llcc_slice_config *table, size_t size,
			struct device_node *node);

#endif
