// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) 2015,2020-2021 The Linux Foundation. All rights reserved.
 */

/*
 * Secure calls of the Qualcomm vendor drivers. The calls themselves go
 * through the SCM driver of the kernel in qcom/qcom_scm.c.
 */

#include <linux/arm-smccc.h>
#include <linux/errno.h>
#include <linux/export.h>
#include <linux/init.h>
#include <linux/qcom_scm.h>
#include <linux/reboot.h>
#include <linux/string.h>
#include <linux/types.h>

#include <soc/qcom/qseecom_scm.h>

#include "qcom/qcom_scm.h"

#define QCOM_SCM_BOOT_SEC_WDOG_DIS		0x07
#define QCOM_SCM_BOOT_WDOG_DEBUG_PART		0x09
#define QCOM_SCM_SVC_UTIL			0x03
#define QCOM_SCM_UTIL_GET_SEC_DUMP_STATE	0x10
#define QCOM_SCM_IO_RESET			0x03
#define QCOM_SCM_MP_MEM_PROTECT_VIDEO		0x08
#define QCOM_SCM_MP_MEM_PROTECT_REGION_ID	0x10
#define QCOM_SCM_MP_CMD_SD_CTRL			0x18
#define QCOM_SCM_SVC_DCVS			0x0D
#define QCOM_SCM_DCVS_RESET			0x07
#define QCOM_SCM_DCVS_UPDATE			0x08
#define QCOM_SCM_DCVS_INIT			0x09
#define QCOM_SCM_DCVS_UPDATE_V2			0x0a
#define QCOM_SCM_DCVS_INIT_V2			0x0b
#define QCOM_SCM_DCVS_INIT_CA_V2		0x0c
#define QCOM_SCM_DCVS_UPDATE_CA_V2		0x0d
#define QCOM_SCM_SMMU_SECURE_LUT		0x03
#define QCOM_SCM_SVC_CAMERA			0x18
#define QCOM_SCM_CAMERA_PROTECT_PHY_LANES	0x07
#define QCOM_SCM_SVC_TSENS			0x1E
#define QCOM_SCM_TSENS_INIT_ID			0x5
#define QCOM_SCM_SVC_OEM_POWER			0x09
#define QCOM_SCM_OEM_POWER_REBOOT		0x22

#define SCM_ATOMIC	BIT(0)
#define SCM_NORETRY	BIT(1)

static int scm_vendor_call(struct qcom_scm_desc *desc, u64 *res, u32 options)
{
	struct qcom_scm_res scm_res = {};
	int ret;

	desc->no_retry = options & SCM_NORETRY;
	ret = qcom_scm_vendor_call(desc, &scm_res, options & SCM_ATOMIC);
	if (res)
		memcpy(res, scm_res.result, sizeof(scm_res.result));

	return ret;
}

int qcom_scm_sec_wdog_deactivate(void)
{
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_BOOT,
		.cmd = QCOM_SCM_BOOT_SEC_WDOG_DIS,
		.owner = ARM_SMCCC_OWNER_SIP
	};

	desc.args[0] = 1;
	desc.arginfo = QCOM_SCM_ARGS(1);

	return scm_vendor_call(&desc, NULL, 0);
}
EXPORT_SYMBOL(qcom_scm_sec_wdog_deactivate);

void qcom_scm_disable_sdi(void)
{
	int ret;
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_BOOT,
		.cmd = QCOM_SCM_BOOT_WDOG_DEBUG_PART,
		.owner = ARM_SMCCC_OWNER_SIP
	};

	desc.args[0] = 1;
	desc.args[1] = 0;
	desc.arginfo = QCOM_SCM_ARGS(2);

	ret = scm_vendor_call(&desc, NULL, SCM_ATOMIC);
	if (ret)
		pr_err("Failed to disable secure wdog debug: %d\n", ret);
}
EXPORT_SYMBOL(qcom_scm_disable_sdi);

int qcom_scm_get_sec_dump_state(u32 *dump_state)
{
	int ret;
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_UTIL,
		.cmd = QCOM_SCM_UTIL_GET_SEC_DUMP_STATE,
		.owner = ARM_SMCCC_OWNER_SIP
	};
	u64 res[MAX_QCOM_SCM_RETS] = {};

	ret = scm_vendor_call(&desc, res, 0);

	if (dump_state)
		*dump_state = res[0];

	return ret;
}
EXPORT_SYMBOL(qcom_scm_get_sec_dump_state);

int qcom_scm_io_reset(void)
{
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_IO,
		.cmd = QCOM_SCM_IO_RESET,
		.owner = ARM_SMCCC_OWNER_SIP
	};

	desc.arginfo = QCOM_SCM_ARGS(2);

	return scm_vendor_call(&desc, NULL, SCM_ATOMIC);
}
EXPORT_SYMBOL(qcom_scm_io_reset);

int qcom_scm_mem_protect_video(u32 cp_start, u32 cp_size,
			       u32 cp_nonpixel_start, u32 cp_nonpixel_size)
{
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_MP,
		.cmd = QCOM_SCM_MP_MEM_PROTECT_VIDEO,
		.owner = ARM_SMCCC_OWNER_SIP
	};

	desc.args[0] = cp_start;
	desc.args[1] = cp_size;
	desc.args[2] = cp_nonpixel_start;
	desc.args[3] = cp_nonpixel_size;
	desc.arginfo = QCOM_SCM_ARGS(4);

	return scm_vendor_call(&desc, NULL, 0);
}
EXPORT_SYMBOL(qcom_scm_mem_protect_video);

int qcom_scm_mem_protect_region_id(phys_addr_t paddr, size_t size)
{
	int ret;
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_MP,
		.cmd = QCOM_SCM_MP_MEM_PROTECT_REGION_ID,
		.owner = ARM_SMCCC_OWNER_SIP
	};

	desc.args[0] = paddr;
	desc.args[1] = size;
	desc.arginfo = QCOM_SCM_ARGS(2, QCOM_SCM_RO, QCOM_SCM_VAL);

	ret = scm_vendor_call(&desc, NULL, 0);

	return ret;
}
EXPORT_SYMBOL(qcom_scm_mem_protect_region_id);

int qcom_scm_mem_protect_sd_ctrl(u32 devid, phys_addr_t mem_addr, u64 mem_size,
				u32 vmid)
{
	int ret;
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_MP,
		.cmd = QCOM_SCM_MP_CMD_SD_CTRL,
		.owner = ARM_SMCCC_OWNER_SIP
	};
	u64 res[MAX_QCOM_SCM_RETS] = {};

	desc.args[0] = devid;
	desc.args[1] = mem_addr;
	desc.args[2] = mem_size;
	desc.args[3] = vmid;
	desc.arginfo = QCOM_SCM_ARGS(4, QCOM_SCM_VAL,
				     QCOM_SCM_RW, QCOM_SCM_VAL, QCOM_SCM_VAL);
	ret = scm_vendor_call(&desc, res, 0);

	return ret ? : res[0];
}
EXPORT_SYMBOL(qcom_scm_mem_protect_sd_ctrl);

bool qcom_scm_dcvs_core_available(void)
{
	return qcom_scm_vendor_call_available(QCOM_SCM_SVC_DCVS,
					    QCOM_SCM_DCVS_INIT) &&
	       qcom_scm_vendor_call_available(QCOM_SCM_SVC_DCVS,
					    QCOM_SCM_DCVS_UPDATE) &&
	       qcom_scm_vendor_call_available(QCOM_SCM_SVC_DCVS,
					    QCOM_SCM_DCVS_RESET);
}
EXPORT_SYMBOL(qcom_scm_dcvs_core_available);

bool qcom_scm_dcvs_ca_available(void)
{
	return qcom_scm_vendor_call_available(QCOM_SCM_SVC_DCVS,
					    QCOM_SCM_DCVS_INIT_CA_V2) &&
	       qcom_scm_vendor_call_available(QCOM_SCM_SVC_DCVS,
					    QCOM_SCM_DCVS_UPDATE_CA_V2);
}
EXPORT_SYMBOL(qcom_scm_dcvs_ca_available);

int qcom_scm_dcvs_reset(void)
{
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_DCVS,
		.cmd = QCOM_SCM_DCVS_RESET,
		.owner = ARM_SMCCC_OWNER_SIP
	};

	return scm_vendor_call(&desc, NULL, 0);
}
EXPORT_SYMBOL(qcom_scm_dcvs_reset);

int qcom_scm_dcvs_init_v2(phys_addr_t addr, size_t size, int *version)
{
	int ret;
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_DCVS,
		.cmd = QCOM_SCM_DCVS_INIT_V2,
		.owner = ARM_SMCCC_OWNER_SIP
	};
	u64 res[MAX_QCOM_SCM_RETS] = {};

	desc.args[0] = addr;
	desc.args[1] = size;
	desc.arginfo = QCOM_SCM_ARGS(2, QCOM_SCM_RW, QCOM_SCM_VAL);

	ret = scm_vendor_call(&desc, res, 0);

	if (ret >= 0)
		*version = res[0];
	return ret;
}
EXPORT_SYMBOL(qcom_scm_dcvs_init_v2);

int qcom_scm_dcvs_init_ca_v2(phys_addr_t addr, size_t size)
{
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_DCVS,
		.cmd = QCOM_SCM_DCVS_INIT_CA_V2,
		.owner = ARM_SMCCC_OWNER_SIP
	};

	desc.args[0] = addr;
	desc.args[1] = size;
	desc.arginfo = QCOM_SCM_ARGS(2, QCOM_SCM_RW, QCOM_SCM_VAL);

	return scm_vendor_call(&desc, NULL, 0);
}
EXPORT_SYMBOL(qcom_scm_dcvs_init_ca_v2);

int qcom_scm_dcvs_update(int level, s64 total_time, s64 busy_time)
{
	int ret;
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_DCVS,
		.cmd = QCOM_SCM_DCVS_UPDATE,
		.owner = ARM_SMCCC_OWNER_SIP
	};
	u64 res[MAX_QCOM_SCM_RETS] = {};

	desc.args[0] = level;
	desc.args[1] = total_time;
	desc.args[2] = busy_time;
	desc.arginfo = QCOM_SCM_ARGS(3);

	ret = scm_vendor_call(&desc, res, SCM_ATOMIC);

	return ret ? : res[0];
}
EXPORT_SYMBOL(qcom_scm_dcvs_update);

int qcom_scm_dcvs_update_v2(int level, s64 total_time, s64 busy_time)
{
	int ret;
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_DCVS,
		.cmd = QCOM_SCM_DCVS_UPDATE_V2,
		.owner = ARM_SMCCC_OWNER_SIP
	};
	u64 res[MAX_QCOM_SCM_RETS] = {};

	desc.args[0] = level;
	desc.args[1] = total_time;
	desc.args[2] = busy_time;
	desc.arginfo = QCOM_SCM_ARGS(3);

	ret = scm_vendor_call(&desc, res, 0);
	return ret ? : res[0];
}
EXPORT_SYMBOL(qcom_scm_dcvs_update_v2);

int qcom_scm_dcvs_update_ca_v2(int level, s64 total_time, s64 busy_time,
			       int context_count)
{
	int ret;
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_DCVS,
		.cmd = QCOM_SCM_DCVS_UPDATE_CA_V2,
		.owner = ARM_SMCCC_OWNER_SIP
	};
	u64 res[MAX_QCOM_SCM_RETS] = {};

	desc.args[0] = level;
	desc.args[1] = total_time;
	desc.args[2] = busy_time;
	desc.args[3] = context_count;
	desc.arginfo = QCOM_SCM_ARGS(4);

	ret = scm_vendor_call(&desc, res, 0);
	return ret ? : res[0];
}
EXPORT_SYMBOL(qcom_scm_dcvs_update_ca_v2);

int qcom_scm_smmu_notify_secure_lut(u64 dev_id, bool secure)
{
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_SMMU_PROGRAM,
		.cmd = QCOM_SCM_SMMU_SECURE_LUT,
		.owner = ARM_SMCCC_OWNER_SIP
	};

	desc.args[0] = dev_id;
	desc.args[1] = secure;
	desc.arginfo = QCOM_SCM_ARGS(2);

	return scm_vendor_call(&desc, NULL, 0);
}
EXPORT_SYMBOL(qcom_scm_smmu_notify_secure_lut);

int qcom_scm_camera_protect_phy_lanes(bool protect, u64 regmask)
{
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_CAMERA,
		.cmd = QCOM_SCM_CAMERA_PROTECT_PHY_LANES,
		.owner = ARM_SMCCC_OWNER_SIP
	};

	desc.args[0] = protect;
	desc.args[1] = regmask;
	desc.arginfo = QCOM_SCM_ARGS(2);

	return scm_vendor_call(&desc, NULL, 0);
}
EXPORT_SYMBOL(qcom_scm_camera_protect_phy_lanes);

int qcom_scm_tsens_reinit(int *tsens_ret)
{
	unsigned int ret;
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_TSENS,
		.cmd = QCOM_SCM_TSENS_INIT_ID,
	};
	u64 res[MAX_QCOM_SCM_RETS] = {};

	ret = scm_vendor_call(&desc, res, 0);
	if (tsens_ret)
		*tsens_ret = res[0];

	return ret;
}
EXPORT_SYMBOL(qcom_scm_tsens_reinit);

int qcom_scm_invoke_smc(phys_addr_t in_buf, size_t in_buf_size,
		phys_addr_t out_buf, size_t out_buf_size, int32_t *result,
		u64 *response_type, unsigned int *data)
{
	int ret;
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_SMCINVOKE,
		.cmd = QCOM_SCM_SMCINVOKE_INVOKE,
		.owner = ARM_SMCCC_OWNER_TRUSTED_OS
	};
	u64 res[MAX_QCOM_SCM_RETS] = {};

	desc.args[0] = in_buf;
	desc.args[1] = in_buf_size;
	desc.args[2] = out_buf;
	desc.args[3] = out_buf_size;
	desc.arginfo = QCOM_SCM_ARGS(4, QCOM_SCM_RW, QCOM_SCM_VAL, QCOM_SCM_RW,
					QCOM_SCM_VAL);

	ret = scm_vendor_call(&desc, res, SCM_NORETRY);

	if (result)
		*result = res[1];

	if (response_type)
		*response_type = res[0];

	if (data)
		*data = res[2];

	return ret;
}
EXPORT_SYMBOL(qcom_scm_invoke_smc);

int qcom_scm_invoke_smc_legacy(phys_addr_t in_buf, size_t in_buf_size,
		phys_addr_t out_buf, size_t out_buf_size, int32_t *result,
		u64 *response_type, unsigned int *data)
{
	int ret;
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_SMCINVOKE,
		.cmd = QCOM_SCM_SMCINVOKE_INVOKE_LEGACY,
		.owner = ARM_SMCCC_OWNER_TRUSTED_OS
	};
	u64 res[MAX_QCOM_SCM_RETS] = {};

	desc.args[0] = in_buf;
	desc.args[1] = in_buf_size;
	desc.args[2] = out_buf;
	desc.args[3] = out_buf_size;
	desc.arginfo = QCOM_SCM_ARGS(4, QCOM_SCM_RW, QCOM_SCM_VAL, QCOM_SCM_RW,
					QCOM_SCM_VAL);

	ret = scm_vendor_call(&desc, res, SCM_NORETRY);

	if (result)
		*result = res[1];

	if (response_type)
		*response_type = res[0];

	if (data)
		*data = res[2];

	return ret;
}
EXPORT_SYMBOL(qcom_scm_invoke_smc_legacy);

int qcom_scm_invoke_callback_response(phys_addr_t out_buf,
	size_t out_buf_size, int32_t *result, u64 *response_type,
	unsigned int *data)
{
	int ret;
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_SMCINVOKE,
		.cmd = QCOM_SCM_SMCINVOKE_CB_RSP,
		.owner = ARM_SMCCC_OWNER_TRUSTED_OS
	};
	u64 res[MAX_QCOM_SCM_RETS] = {};

	desc.args[0] = out_buf;
	desc.args[1] = out_buf_size;
	desc.arginfo = QCOM_SCM_ARGS(2, QCOM_SCM_RW, QCOM_SCM_VAL);

	ret = scm_vendor_call(&desc, res, SCM_NORETRY);

	if (result)
		*result = res[1];

	if (response_type)
		*response_type = res[0];

	if (data)
		*data = res[2];

	return ret;
}
EXPORT_SYMBOL(qcom_scm_invoke_callback_response);

void qcom_scm_set_download_mode(enum qcom_download_mode mode,
				phys_addr_t tcsr_boot_misc)
{
	phys_addr_t addr = tcsr_boot_misc ? : qcom_scm_vendor_dload_addr();
	int ret;

	if (addr) {
		ret = qcom_scm_io_writel(addr, mode);
	} else {
		struct qcom_scm_desc desc = {
			.svc = QCOM_SCM_SVC_BOOT,
			.cmd = QCOM_SCM_BOOT_SET_DLOAD_MODE,
			.owner = ARM_SMCCC_OWNER_SIP
		};

		desc.args[0] = mode;
		desc.args[1] = 0;
		desc.arginfo = QCOM_SCM_ARGS(2);

		ret = scm_vendor_call(&desc, NULL, SCM_ATOMIC);
	}

	if (ret)
		pr_err("failed to set download mode: %d\n", ret);
}
EXPORT_SYMBOL(qcom_scm_set_download_mode);

int qcom_scm_get_download_mode(unsigned int *mode, phys_addr_t tcsr_boot_misc)
{
	phys_addr_t addr = tcsr_boot_misc ? : qcom_scm_vendor_dload_addr();
	int ret = -EINVAL;

	if (addr)
		ret = qcom_scm_io_readl(addr, mode);
	else
		pr_err("No available mechanism for getting download mode\n");

	if (ret)
		pr_err("failed to get download mode: %d\n", ret);

	return ret;
}
EXPORT_SYMBOL(qcom_scm_get_download_mode);

/**
 * qcom_scm_assign_mem_regions() - Make a secure call to reassign memory
 *				   ownership of several memory regions
 * @mem_regions:    A buffer describing the set of memory regions that need to
 *		    be reassigned
 * @mem_regions_sz: The size of the buffer describing the set of memory
 *                  regions that need to be reassigned (in bytes)
 * @srcvms:	    A buffer populated with he vmid(s) for the current set of
 *		    owners
 * @src_sz:	    The size of the src_vms buffer (in bytes)
 * @newvms:	    A buffer populated with the new owners and corresponding
 *		    permission flags.
 * @newvms_sz:	    The size of the new_vms buffer (in bytes)
 *
 * NOTE: It is up to the caller to ensure that the buffers that will be accessed
 * by the secure world are cache aligned, and have been flushed prior to
 * invoking this call.
 *
 * Return negative errno on failure, 0 on success.
 */
int qcom_scm_assign_mem_regions(struct qcom_scm_mem_map_info *mem_regions,
				size_t mem_regions_sz, u32 *srcvms,
				size_t src_sz,
				struct qcom_scm_current_perm_info *newvms,
				size_t newvms_sz)
{
	int ret;
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_MP,
		.cmd = QCOM_SCM_MP_ASSIGN,
		.owner = ARM_SMCCC_OWNER_SIP,
	};
	u64 res[MAX_QCOM_SCM_RETS] = {};

	desc.args[0] = virt_to_phys(mem_regions);
	desc.args[1] = mem_regions_sz;
	desc.args[2] = virt_to_phys(srcvms);
	desc.args[3] = src_sz;
	desc.args[4] = virt_to_phys(newvms);
	desc.args[5] = newvms_sz;
	desc.args[6] = 0;

	desc.arginfo = QCOM_SCM_ARGS(7, QCOM_SCM_RO, QCOM_SCM_VAL,
				     QCOM_SCM_RO, QCOM_SCM_VAL, QCOM_SCM_RO,
				     QCOM_SCM_VAL, QCOM_SCM_VAL);

	ret = scm_vendor_call(&desc, res, 0);

	return ret ? : res[0];
}
EXPORT_SYMBOL(qcom_scm_assign_mem_regions);

static int qcom_scm_qseecom_do(u32 cmd_id, struct scm_desc *desc, u32 options)
{
	struct qcom_scm_desc _desc = {};

	BUILD_BUG_ON(sizeof(_desc.args) != sizeof(desc->args));

	memcpy(&_desc.args, desc->args, sizeof(_desc.args));
	_desc.owner = (cmd_id & 0x3f000000) >> 24;
	_desc.svc = (cmd_id & 0xff00) >> 8;
	_desc.cmd = (cmd_id & 0xff);
	_desc.arginfo = desc->arginfo;

	return scm_vendor_call(&_desc, desc->ret, options);
}

int qcom_scm_qseecom_call(u32 cmd_id, struct scm_desc *desc)
{
	return qcom_scm_qseecom_do(cmd_id, desc, 0);
}
EXPORT_SYMBOL(qcom_scm_qseecom_call);

int qcom_scm_qseecom_call_noretry(u32 cmd_id, struct scm_desc *desc)
{
	return qcom_scm_qseecom_do(cmd_id, desc, SCM_NORETRY);
}
EXPORT_SYMBOL(qcom_scm_qseecom_call_noretry);

static int qcom_scm_do_restart(struct sys_off_data *data)
{
	struct qcom_scm_desc desc = {
		.svc = QCOM_SCM_SVC_OEM_POWER,
		.cmd = QCOM_SCM_OEM_POWER_REBOOT,
		.owner = ARM_SMCCC_OWNER_OEM,
	};

	if (reboot_mode == REBOOT_WARM) {
		desc.arginfo = QCOM_SCM_ARGS(0);
		scm_vendor_call(&desc, NULL, SCM_ATOMIC);
	}

	return NOTIFY_DONE;
}

static int __init qcom_scm_vendor_init(void)
{
	return PTR_ERR_OR_ZERO(register_sys_off_handler(SYS_OFF_MODE_RESTART, 130,
							qcom_scm_do_restart, NULL));
}
subsys_initcall(qcom_scm_vendor_init);
