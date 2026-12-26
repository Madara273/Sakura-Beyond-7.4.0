/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2018-2021, The Linux Foundation. All rights reserved.
 */
#ifndef _MHI_MISC_H_
#define _MHI_MISC_H_

#include <linux/mhi.h>

/**
 * mhi_pm_fast_suspend - Suspend the host without telling the device
 * @mhi_cntrl: MHI controller
 * @notify_clients: tell the clients about the low power mode
 *
 * Another subsystem takes over the link while the host sleeps, so the device
 * has to stay in M0 or M2. The caller holds the pm_mutex of the controller.
 */
int mhi_pm_fast_suspend(struct mhi_controller *mhi_cntrl, bool notify_clients);

/**
 * mhi_pm_fast_resume - Undo mhi_pm_fast_suspend()
 * @mhi_cntrl: MHI controller
 * @notify_clients: tell the clients about the end of the low power mode
 */
int mhi_pm_fast_resume(struct mhi_controller *mhi_cntrl, bool notify_clients);

/**
 * mhi_set_m2_timeout_ms - Set how long the fast suspend waits for M2
 * @mhi_cntrl: MHI controller
 * @timeout: time in milliseconds
 */
void mhi_set_m2_timeout_ms(struct mhi_controller *mhi_cntrl, u32 timeout);

/**
 * mhi_device_get - Disable the low power mode of the device, do not wait
 * @mhi_dev: Device associated with the channel
 */
void mhi_device_get(struct mhi_device *mhi_dev);

/**
 * mhi_device_get_sync_atomic - Wake the device up from atomic context
 * @mhi_dev: Device associated with the channel
 * @timeout_us: time to wait for M0, zero to not wait
 * @in_panic: read the state from the device because interrupts are off
 */
int mhi_device_get_sync_atomic(struct mhi_device *mhi_dev, int timeout_us,
			       bool in_panic);

/**
 * mhi_controller_set_bw_scale_cb - Set the callback for bandwidth requests
 * @mhi_cntrl: MHI controller, already registered
 * @cb: changes the speed and width of the link, may sleep
 */
void mhi_controller_set_bw_scale_cb(struct mhi_controller *mhi_cntrl,
				    int (*cb)(struct mhi_controller *mhi_cntrl,
					      struct mhi_link_info *link_info));

/**
 * mhi_report_error - Move the host to the error state and stop the clients
 * @mhi_cntrl: MHI controller
 */
int mhi_report_error(struct mhi_controller *mhi_cntrl);

/**
 * mhi_force_reset - Reset the device to get a crash dump
 * @mhi_cntrl: MHI controller
 */
int mhi_force_reset(struct mhi_controller *mhi_cntrl);

/**
 * mhi_scan_rddm_cookie - Look for a cookie of the crash dump
 * @mhi_cntrl: MHI controller
 * @cookie: value the firmware writes to BHI_ERRDBG2
 */
bool mhi_scan_rddm_cookie(struct mhi_controller *mhi_cntrl, u32 cookie);

/**
 * mhi_debug_reg_dump - Print the registers of the MHI, BHI and BHIe spaces
 * @mhi_cntrl: MHI controller
 */
void mhi_debug_reg_dump(struct mhi_controller *mhi_cntrl);

#endif /* _MHI_MISC_H_ */
