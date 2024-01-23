/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_OEM_QMI_CLIENT_H
#define _LINUX_OEM_QMI_CLIENT_H

#include <linux/types.h>

#ifdef CONFIG_OEM_QMI
int uim_qmi_power_up_req(u8 slot_id);
int uim_qmi_power_down_req(u8 slot_id);
int oem_qmi_common_req(u32 cmd_type, const char *req_data, u32 req_len,
		       char *resp_data, u32 resp_len);
#else
static inline int uim_qmi_power_up_req(u8 slot_id)
{
	return -1;
}

static inline int uim_qmi_power_down_req(u8 slot_id)
{
	return -1;
}

static inline int oem_qmi_common_req(u32 cmd_type, const char *req_data,
				     u32 req_len, char *resp_data, u32 resp_len)
{
	return -1;
}
#endif

#endif /* _LINUX_OEM_QMI_CLIENT_H */
