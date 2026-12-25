/**********************************************************************************
* Copyright (c), 2008-2019 , Guangdong OPLUS Mobile Comm Corp., Ltd.
* VENDOR_EDIT
* File: ufs-oplus.c
* Description: UFS GKI
* Version: 1.0
* Date: 2020-08-12
* ------------------------------ Revision History: --------------------------------
* <version>           <date>                <author>                            <desc>
***********************************************************************************/

#include <linux/module.h>
#include <trace/hooks/oplus_ufs.h>
#include <soc/oplus/device_info.h>
#include <linux/proc_fs.h>
#include <scsi/scsi_device.h>
#include <ufs/ufshcd.h>

int ufsplus_tw_status = 0;
EXPORT_SYMBOL(ufsplus_tw_status);
int ufsplus_hpb_status = 0;
EXPORT_SYMBOL(ufsplus_hpb_status);

static void ufs_gen_proc_devinfo_handle(void *data, struct ufs_hba *hba)
{
	int ret = 0;
	static char temp_version[5] = {0};
	static char vendor[9] = {0};
	static char model[17] = {0};

	/* The fields of the INQUIRY data have no NUL at the end */
	strscpy(temp_version, hba->ufs_device_wlun->rev, sizeof(temp_version));
	strscpy(vendor, hba->ufs_device_wlun->vendor, sizeof(vendor));
	strscpy(model, hba->ufs_device_wlun->model, sizeof(model));
	ret = register_device_proc("ufs_version", temp_version, vendor);
	if (ret) {
		printk("Fail register_device_proc ufs_version\n");
	}
	ret = register_device_proc("ufs", model, vendor);
	if (ret) {
		printk("Fail register_device_proc ufs \n");
	}
	ret = register_device_proc_for_ufsplus("ufsplus_status", &ufsplus_hpb_status,&ufsplus_tw_status);
	if (ret) {
		printk("Fail register_device_proc_for_ufsplus\n");
	}
	return;
}

static int __init
oplus_ufs_common_init(void)
{
	int rc;

	rc = register_trace_android_vh_ufs_gen_proc_devinfo(ufs_gen_proc_devinfo_handle, NULL);
	if (rc != 0)
		pr_err("register_trace_android_vh_ufs_gen_proc_devinfo failed! rc=%d\n", rc);

	return rc;
}

device_initcall(oplus_ufs_common_init);

MODULE_DESCRIPTION("OPLUS ufs driver common");
MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("Tianwen");
