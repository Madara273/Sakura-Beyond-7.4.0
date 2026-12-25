/* SPDX-License-Identifier: GPL-2.0-only */
/* Copyright (c) 2010-2015, 2018-2021 The Linux Foundation. All rights reserved.
 * Copyright (C) 2015 Linaro Ltd.
 */
#ifndef __LINUX_QCOM_SCM_H
#define __LINUX_QCOM_SCM_H

/* What the Qualcomm vendor drivers need on top of the SCM API of the kernel */
#include <linux/firmware/qcom/qcom_scm.h>

enum qcom_download_mode {
	QCOM_DOWNLOAD_NODUMP	= 0x00,
	QCOM_DOWNLOAD_EDL	= 0x01,
	QCOM_EDLOAD_PCI_MODE = 0X04,
	QCOM_DOWNLOAD_FULLDUMP	= 0x10,
	QCOM_DOWNLOAD_MINIDUMP	= 0x20,
};

struct qcom_scm_current_perm_info {
	__le32 vmid;
	__le32 perm;
	__le64 ctx;
	__le32 ctx_size;
	__le32 unused;
};

struct qcom_scm_mem_map_info {
	__le64 mem_addr;
	__le64 mem_size;
};

static inline void qcom_scm_populate_vmperm_info(
		struct qcom_scm_current_perm_info *destvm, int vmid, int perm)
{
	if (!destvm)
		return;

	destvm->vmid = cpu_to_le32(vmid);
	destvm->perm = cpu_to_le32(perm);
	destvm->ctx = 0;
	destvm->ctx_size = 0;
}

static inline void qcom_scm_populate_mem_map_info(
				struct qcom_scm_mem_map_info *mem_to_map,
				phys_addr_t mem_addr, size_t mem_size)
{
	if (!mem_to_map)
		return;

	mem_to_map->mem_addr = cpu_to_le64(mem_addr);
	mem_to_map->mem_size = cpu_to_le64(mem_size);
}

int qcom_scm_sec_wdog_deactivate(void);
void qcom_scm_disable_sdi(void);
int qcom_scm_get_sec_dump_state(u32 *dump_state);
int qcom_scm_io_reset(void);
int qcom_scm_mem_protect_video(u32 cp_start, u32 cp_size,
				u32 cp_nonpixel_start, u32 cp_nonpixel_size);
int qcom_scm_mem_protect_region_id(phys_addr_t paddr, size_t size);
int qcom_scm_mem_protect_sd_ctrl(u32 devid, phys_addr_t mem_addr,
					u64 mem_size, u32 vmid);
bool qcom_scm_dcvs_core_available(void);
bool qcom_scm_dcvs_ca_available(void);
int qcom_scm_dcvs_reset(void);
int qcom_scm_dcvs_init_v2(phys_addr_t addr, size_t size, int *version);
int qcom_scm_dcvs_init_ca_v2(phys_addr_t addr, size_t size);
int qcom_scm_dcvs_update(int level, s64 total_time, s64 busy_time);
int qcom_scm_dcvs_update_v2(int level, s64 total_time, s64 busy_time);
int qcom_scm_dcvs_update_ca_v2(int level, s64 total_time, s64 busy_time,
				      int context_count);
int qcom_scm_smmu_notify_secure_lut(u64 dev_id, bool secure);
int qcom_scm_camera_protect_phy_lanes(bool protect, u64 regmask);
int qcom_scm_tsens_reinit(int *tsens_ret);
int qcom_scm_invoke_smc(phys_addr_t in_buf, size_t in_buf_size,
		phys_addr_t out_buf, size_t out_buf_size, int32_t *result,
		u64 *response_type, unsigned int *data);
int qcom_scm_invoke_smc_legacy(phys_addr_t in_buf, size_t in_buf_size,
		phys_addr_t out_buf, size_t out_buf_size, int32_t *result,
		u64 *response_type, unsigned int *data);
int qcom_scm_invoke_callback_response(phys_addr_t out_buf,
		size_t out_buf_size, int32_t *result, u64 *response_type,
		unsigned int *data);
void qcom_scm_set_download_mode(enum qcom_download_mode mode,
				       phys_addr_t tcsr_boot_misc);
int qcom_scm_get_download_mode(unsigned int *mode, phys_addr_t tcsr_boot_misc);
int qcom_scm_assign_mem_regions(struct qcom_scm_mem_map_info *mem_regions,
			    size_t mem_regions_sz, u32 *srcvms, size_t src_sz,
			    struct qcom_scm_current_perm_info *newvms,
			    size_t newvms_sz);

static inline int qcom_scm_kgsl_set_smmu_aperture(unsigned int num_context_bank)
{
	return qcom_scm_set_gpu_smmu_aperture(num_context_bank);
}

static inline int qcom_scm_create_shm_bridge(u64 pfn_and_ns_perm_flags,
			u64 ipfn_and_s_perm_flags, u64 size_and_flags,
			u64 ns_vmids, u64 *handle)
{
	return qcom_scm_shm_bridge_create(pfn_and_ns_perm_flags,
					  ipfn_and_s_perm_flags, size_and_flags,
					  ns_vmids, handle);
}

static inline int qcom_scm_delete_shm_bridge(u64 handle)
{
	return qcom_scm_shm_bridge_delete(handle);
}

#endif
