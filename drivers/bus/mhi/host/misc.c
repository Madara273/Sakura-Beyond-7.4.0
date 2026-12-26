// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2018-2021, The Linux Foundation. All rights reserved.
 *
 * MHI host features that the platform driver of the Qualcomm WLAN chips needs
 * in addition to the upstream host: a suspend that leaves the link to another
 * subsystem, a wake request for atomic context, link bandwidth scaling and
 * helpers for the firmware crash handling.
 */

#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/mhi.h>
#include <linux/mhi_misc.h>
#include <linux/slab.h>
#include "internal.h"

#define MHI_FORCE_WAKE_DELAY_US		100

/* Capability list of the MMIO space */
#define MISC_OFFSET			0x24
#define CAP_CAPID_MASK			GENMASK(31, 24)
#define CAP_NEXT_CAP_MASK		GENMASK(23, 12)

/* Bandwidth scaling capability */
#define BW_SCALE_CAP_ID			3
#define BW_SCALE_CFG_OFFSET		0x04
#define BW_SCALE_CFG_CHAN_DB_ID_MASK	GENMASK(31, 25)
#define BW_SCALE_CFG_ENABLED_MASK	BIT(24)
#define BW_SCALE_CFG_ER_ID_MASK		GENMASK(23, 19)
#define MHI_BW_SCALE_CHAN_DB		126

/* Response to a bandwidth request */
#define BW_SCALE_RESULT_VALID		BIT(31)
#define BW_SCALE_RESULT_STATUS_MASK	GENMASK(11, 8)
#define BW_SCALE_RESULT_SEQ_MASK	GENMASK(7, 0)

enum mhi_bw_scale_status {
	MHI_BW_SCALE_SUCCESS	= 0x0,
	MHI_BW_SCALE_INVALID	= 0x1,
	MHI_BW_SCALE_NACK	= 0xF,
};

/**
 * struct mhi_misc - State of the additional features of a controller
 * @mhi_cntrl: controller that owns the state
 * @saved_pm_state: host state before the fast suspend
 * @saved_dev_state: device state before the fast suspend
 * @m2_timeout_ms: time the device gets to enter M2 before the fast suspend
 * @bw_scale: callback that changes the bandwidth of the link
 * @bw_scale_db: doorbell for the response to a bandwidth request
 * @bw_scale_work: runs @bw_scale, which may sleep
 * @bw_lock: protects the request, it nests inside the lock of the event ring
 * @bw_request: last request of the device
 * @bw_request_seq: sequence number of the last request
 * @bw_response: response that waits for the access to the doorbells
 */
struct mhi_misc {
	struct mhi_controller *mhi_cntrl;
	enum mhi_pm_state saved_pm_state;
	enum mhi_state saved_dev_state;
	u32 m2_timeout_ms;

	int (*bw_scale)(struct mhi_controller *mhi_cntrl,
			struct mhi_link_info *link_info);
	void __iomem *bw_scale_db;
	struct work_struct bw_scale_work;
	spinlock_t bw_lock;
	struct mhi_link_info bw_request;
	u8 bw_request_seq;
	u32 bw_response;
};

void mhi_set_m2_timeout_ms(struct mhi_controller *mhi_cntrl, u32 timeout)
{
	if (mhi_cntrl && mhi_cntrl->misc)
		mhi_cntrl->misc->m2_timeout_ms = timeout;
}
EXPORT_SYMBOL_GPL(mhi_set_m2_timeout_ms);

static int mhi_notify_fatal_cb(struct device *dev, void *data)
{
	mhi_notify(to_mhi_device(dev), MHI_CB_FATAL_ERROR);

	return 0;
}

int mhi_report_error(struct mhi_controller *mhi_cntrl)
{
	struct device *dev;
	enum mhi_pm_state cur_state;
	unsigned long flags;

	if (!mhi_cntrl || !mhi_cntrl->mhi_dev)
		return -EINVAL;

	dev = &mhi_cntrl->mhi_dev->dev;

	write_lock_irqsave(&mhi_cntrl->pm_lock, flags);
	cur_state = mhi_tryset_pm_state(mhi_cntrl, MHI_PM_SYS_ERR_DETECT);
	if (cur_state != MHI_PM_SYS_ERR_DETECT) {
		write_unlock_irqrestore(&mhi_cntrl->pm_lock, flags);
		dev_err(dev, "Failed to move to state: %s from: %s\n",
			to_mhi_pm_state_str(MHI_PM_SYS_ERR_DETECT),
			to_mhi_pm_state_str(cur_state));
		return -EPERM;
	}

	/* force inactive/error state */
	mhi_cntrl->dev_state = MHI_STATE_SYS_ERR;
	wake_up_all(&mhi_cntrl->state_event);
	write_unlock_irqrestore(&mhi_cntrl->pm_lock, flags);

	/* Tell all client drivers to stop */
	device_for_each_child(dev, NULL, mhi_notify_fatal_cb);

	return 0;
}
EXPORT_SYMBOL_GPL(mhi_report_error);

/*
 * The firmware may crash while the host is suspended. Without this check the
 * resume would fail and nobody would collect the dump and restart the device.
 */
bool mhi_resume_in_rddm(struct mhi_controller *mhi_cntrl)
{
	struct device *dev = &mhi_cntrl->mhi_dev->dev;

	if (!mhi_cntrl->rddm_image || !mhi_is_active(mhi_cntrl) ||
	    mhi_get_exec_env(mhi_cntrl) != MHI_EE_RDDM)
		return false;

	dev_err(dev, "Device is in RDDM after the suspend\n");
	mhi_cntrl->ee = MHI_EE_RDDM;

	mhi_report_error(mhi_cntrl);
	mhi_cntrl->status_cb(mhi_cntrl, MHI_CB_EE_RDDM);
	wake_up_all(&mhi_cntrl->state_event);

	return true;
}

int mhi_pm_fast_suspend(struct mhi_controller *mhi_cntrl, bool notify_clients)
{
	struct device *dev = &mhi_cntrl->mhi_dev->dev;
	struct mhi_misc *misc = mhi_cntrl->misc;
	struct mhi_chan *itr, *tmp;
	enum mhi_pm_state new_state;
	int ret;

	if (mhi_cntrl->pm_state == MHI_PM_DISABLE)
		return -EINVAL;

	if (MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state))
		return -EIO;

	/* Check if there are packets to be sent */
	if (atomic_read(&mhi_cntrl->pending_pkts))
		return -EBUSY;

	/* Wait for the device to attempt a low power mode (M2 entry) */
	wait_event_timeout(mhi_cntrl->state_event,
			   mhi_cntrl->dev_state == MHI_STATE_M2,
			   msecs_to_jiffies(misc->m2_timeout_ms));

	/* Do not process control events during the transition */
	tasklet_disable(&mhi_cntrl->mhi_event->task);

	write_lock_irq(&mhi_cntrl->pm_lock);

	if (atomic_read(&mhi_cntrl->pending_pkts)) {
		ret = -EBUSY;
		goto error_suspend;
	}

	if (MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		ret = -EIO;
		goto error_suspend;
	}

	misc->saved_pm_state = mhi_cntrl->pm_state;
	misc->saved_dev_state = mhi_cntrl->dev_state;

	/* The host can not go from M2 to M3 directly */
	if (mhi_cntrl->pm_state == MHI_PM_M2) {
		new_state = mhi_tryset_pm_state(mhi_cntrl, MHI_PM_M0);
		if (new_state != MHI_PM_M0) {
			ret = -EIO;
			goto error_state;
		}
	}

	new_state = mhi_tryset_pm_state(mhi_cntrl, MHI_PM_M3_ENTER);
	if (new_state != MHI_PM_M3_ENTER) {
		ret = -EIO;
		goto error_state;
	}

	/* The device does not know about the suspend of the host */
	new_state = mhi_tryset_pm_state(mhi_cntrl, MHI_PM_M3);
	if (new_state != MHI_PM_M3) {
		ret = -EIO;
		goto error_state;
	}

	mhi_cntrl->dev_state = MHI_STATE_M3_FAST;
	write_unlock_irq(&mhi_cntrl->pm_lock);

	/* Look for control events that arrived in the meantime */
	tasklet_enable(&mhi_cntrl->mhi_event->task);
	mhi_irq_handler(0, mhi_cntrl->mhi_event);

	/* Notify clients about entering LPM */
	if (notify_clients) {
		list_for_each_entry_safe(itr, tmp, &mhi_cntrl->lpm_chans, node) {
			mutex_lock(&itr->mutex);
			if (itr->mhi_dev)
				mhi_notify(itr->mhi_dev, MHI_CB_LPM_ENTER);
			mutex_unlock(&itr->mutex);
		}
	}

	return 0;

error_state:
	dev_err(dev, "Fast suspend failed in state: %s\n",
		to_mhi_pm_state_str(new_state));
error_suspend:
	write_unlock_irq(&mhi_cntrl->pm_lock);

	tasklet_enable(&mhi_cntrl->mhi_event->task);
	mhi_irq_handler(0, mhi_cntrl->mhi_event);

	return ret;
}
EXPORT_SYMBOL_GPL(mhi_pm_fast_suspend);

int mhi_pm_fast_resume(struct mhi_controller *mhi_cntrl, bool notify_clients)
{
	struct device *dev = &mhi_cntrl->mhi_dev->dev;
	struct mhi_misc *misc = mhi_cntrl->misc;
	struct mhi_event *mhi_event;
	struct mhi_chan *itr, *tmp;
	int i;

	if (mhi_cntrl->pm_state == MHI_PM_DISABLE)
		return 0;

	if (MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state))
		return -EIO;

	if (WARN_ON(mhi_cntrl->pm_state != MHI_PM_M3))
		return -EINVAL;

	if (mhi_resume_in_rddm(mhi_cntrl))
		return 0;

	/* Notify clients about exiting LPM */
	if (notify_clients) {
		list_for_each_entry_safe(itr, tmp, &mhi_cntrl->lpm_chans, node) {
			mutex_lock(&itr->mutex);
			if (itr->mhi_dev)
				mhi_notify(itr->mhi_dev, MHI_CB_LPM_EXIT);
			mutex_unlock(&itr->mutex);
		}
	}

	/* Do not process control events during the transition */
	tasklet_disable(&mhi_cntrl->mhi_event->task);

	write_lock_irq(&mhi_cntrl->pm_lock);

	if (MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		write_unlock_irq(&mhi_cntrl->pm_lock);
		tasklet_enable(&mhi_cntrl->mhi_event->task);
		return -EIO;
	}

	mhi_cntrl->pm_state = misc->saved_pm_state;
	mhi_cntrl->dev_state = misc->saved_dev_state;
	write_unlock_irq(&mhi_cntrl->pm_lock);

	switch (mhi_cntrl->pm_state) {
	case MHI_PM_M0:
		mhi_pm_m0_transition(mhi_cntrl);
		break;
	case MHI_PM_M2:
		read_lock_bh(&mhi_cntrl->pm_lock);
		mhi_cntrl->wake_get(mhi_cntrl, true);
		mhi_cntrl->wake_put(mhi_cntrl, true);
		read_unlock_bh(&mhi_cntrl->pm_lock);
		break;
	default:
		dev_err(dev, "Unexpected PM state: %s after restore\n",
			to_mhi_pm_state_str(mhi_cntrl->pm_state));
		tasklet_enable(&mhi_cntrl->mhi_event->task);
		return -EIO;
	}

	tasklet_enable(&mhi_cntrl->mhi_event->task);

	/*
	 * The device could send interrupts while the host did not accept them,
	 * so look at every event ring.
	 */
	mhi_event = mhi_cntrl->mhi_event;
	for (i = 0; i < mhi_cntrl->total_ev_rings; i++, mhi_event++) {
		if (!mhi_event->offload_ev)
			mhi_irq_handler(0, mhi_event);
	}

	return 0;
}
EXPORT_SYMBOL_GPL(mhi_pm_fast_resume);

void mhi_device_get(struct mhi_device *mhi_dev)
{
	struct mhi_controller *mhi_cntrl = mhi_dev->mhi_cntrl;

	mhi_dev->dev_wake++;
	read_lock_bh(&mhi_cntrl->pm_lock);
	if (MHI_PM_IN_SUSPEND_STATE(mhi_cntrl->pm_state))
		mhi_trigger_resume(mhi_cntrl);

	mhi_cntrl->wake_get(mhi_cntrl, true);
	read_unlock_bh(&mhi_cntrl->pm_lock);
}
EXPORT_SYMBOL_GPL(mhi_device_get);

int mhi_device_get_sync_atomic(struct mhi_device *mhi_dev, int timeout_us,
			       bool in_panic)
{
	struct mhi_controller *mhi_cntrl = mhi_dev->mhi_cntrl;
	struct device *dev = &mhi_dev->dev;
	unsigned long flags;

	read_lock_irqsave(&mhi_cntrl->pm_lock, flags);
	if (MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state)) {
		read_unlock_irqrestore(&mhi_cntrl->pm_lock, flags);
		return -EIO;
	}

	mhi_cntrl->wake_get(mhi_cntrl, true);
	read_unlock_irqrestore(&mhi_cntrl->pm_lock, flags);

	mhi_dev->dev_wake++;
	pm_wakeup_event(&mhi_cntrl->mhi_dev->dev, 0);
	mhi_cntrl->runtime_get(mhi_cntrl);

	/* The client does not want to wait */
	if (!timeout_us) {
		mhi_cntrl->runtime_put(mhi_cntrl);
		return 0;
	}

	/* Nobody updates the state of the host during a panic */
	while ((in_panic ? mhi_get_mhi_state(mhi_cntrl) != MHI_STATE_M0 :
			   READ_ONCE(mhi_cntrl->pm_state) != MHI_PM_M0) &&
	       !MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state) &&
	       timeout_us > 0) {
		udelay(MHI_FORCE_WAKE_DELAY_US);
		timeout_us -= MHI_FORCE_WAKE_DELAY_US;
	}

	if (MHI_PM_IN_ERROR_STATE(mhi_cntrl->pm_state) || timeout_us <= 0) {
		dev_err(dev, "Did not enter M0, MHI state: %s, PM state: %s\n",
			mhi_state_str(mhi_cntrl->dev_state),
			to_mhi_pm_state_str(mhi_cntrl->pm_state));
		read_lock_irqsave(&mhi_cntrl->pm_lock, flags);
		mhi_cntrl->wake_put(mhi_cntrl, false);
		read_unlock_irqrestore(&mhi_cntrl->pm_lock, flags);
		mhi_dev->dev_wake--;
		mhi_cntrl->runtime_put(mhi_cntrl);
		return -ETIMEDOUT;
	}

	mhi_cntrl->runtime_put(mhi_cntrl);

	return 0;
}
EXPORT_SYMBOL_GPL(mhi_device_get_sync_atomic);

bool mhi_scan_rddm_cookie(struct mhi_controller *mhi_cntrl, u32 cookie)
{
	u32 val;

	if (!mhi_cntrl->rddm_image || !mhi_cntrl->bhi || !cookie)
		return false;

	if (!MHI_REG_ACCESS_VALID(mhi_cntrl->pm_state))
		return false;

	if (mhi_read_reg(mhi_cntrl, mhi_cntrl->bhi, BHI_ERRDBG2, &val))
		return false;

	return val == cookie;
}
EXPORT_SYMBOL_GPL(mhi_scan_rddm_cookie);

void mhi_debug_reg_dump(struct mhi_controller *mhi_cntrl)
{
	struct device *dev = &mhi_cntrl->mhi_dev->dev;
	const struct {
		const char *name;
		u32 offset;
		void __iomem *base;
	} regs[] = {
		{ "BHI_ERRDBG2", BHI_ERRDBG2, mhi_cntrl->bhi },
		{ "BHI_ERRDBG3", BHI_ERRDBG3, mhi_cntrl->bhi },
		{ "BHI_ERRDBG1", BHI_ERRDBG1, mhi_cntrl->bhi },
		{ "BHI_ERRCODE", BHI_ERRCODE, mhi_cntrl->bhi },
		{ "BHI_EXECENV", BHI_EXECENV, mhi_cntrl->bhi },
		{ "BHI_STATUS", BHI_STATUS, mhi_cntrl->bhi },
		{ "MHICTRL", MHICTRL, mhi_cntrl->regs },
		{ "MHISTATUS", MHISTATUS, mhi_cntrl->regs },
		{ "WAKE_DB", 0, mhi_cntrl->wake_db },
		{ "BHIE_TXVECDB", BHIE_TXVECDB_OFFS, mhi_cntrl->bhie },
		{ "BHIE_TXVECSTATUS", BHIE_TXVECSTATUS_OFFS, mhi_cntrl->bhie },
		{ "BHIE_RXVECDB", BHIE_RXVECDB_OFFS, mhi_cntrl->bhie },
		{ "BHIE_RXVECSTATUS", BHIE_RXVECSTATUS_OFFS, mhi_cntrl->bhie },
	};
	int i;

	dev_err(dev, "Host PM state: %s, MHI state: %s, EE: %s\n",
		to_mhi_pm_state_str(mhi_cntrl->pm_state),
		mhi_state_str(mhi_cntrl->dev_state),
		TO_MHI_EXEC_STR(mhi_cntrl->ee));

	for (i = 0; i < ARRAY_SIZE(regs); i++) {
		u32 val = 0;
		int ret;

		if (!regs[i].base)
			continue;

		ret = mhi_read_reg(mhi_cntrl, regs[i].base, regs[i].offset, &val);
		dev_err(dev, "%s: 0x%x (%d)\n", regs[i].name, val, ret);
	}
}
EXPORT_SYMBOL_GPL(mhi_debug_reg_dump);

int mhi_force_reset(struct mhi_controller *mhi_cntrl)
{
	/* The device can not report the error itself */
	mhi_report_error(mhi_cntrl);
	mhi_soc_reset(mhi_cntrl);

	return mhi_download_rddm_image(mhi_cntrl, false);
}
EXPORT_SYMBOL_GPL(mhi_force_reset);

static int mhi_find_capability(struct mhi_controller *mhi_cntrl, u32 id, u32 *offset)
{
	int ret, i;
	u32 val;

	ret = mhi_read_reg(mhi_cntrl, mhi_cntrl->regs, MISC_OFFSET, offset);
	if (ret)
		return ret;

	/* The limit guards against a list without an end */
	for (i = 0; i < 32 && *offset && *offset < SZ_4K; i++) {
		ret = mhi_read_reg(mhi_cntrl, mhi_cntrl->regs, *offset, &val);
		if (ret)
			return ret;

		if (FIELD_GET(CAP_CAPID_MASK, val) == id)
			return 0;

		*offset = FIELD_GET(CAP_NEXT_CAP_MASK, val);
	}

	return -ENXIO;
}

/* Called with the pm_lock held */
static void mhi_send_bw_response(struct mhi_controller *mhi_cntrl)
{
	struct mhi_misc *misc = mhi_cntrl->misc;

	if (!misc->bw_response || !MHI_DB_ACCESS_VALID(mhi_cntrl))
		return;

	mhi_write_reg(mhi_cntrl, misc->bw_scale_db, 0,
		      misc->bw_response & ~BW_SCALE_RESULT_VALID);
	misc->bw_response = 0;
}

static void mhi_bw_scale_work(struct work_struct *work)
{
	struct mhi_misc *misc = container_of(work, struct mhi_misc, bw_scale_work);
	struct mhi_controller *mhi_cntrl = misc->mhi_cntrl;
	enum mhi_bw_scale_status status = MHI_BW_SCALE_NACK;
	struct mhi_link_info link_info;
	u8 seq;
	int ret;

	if (mhi_device_get_sync(mhi_cntrl->mhi_dev))
		return;

	mhi_cntrl->runtime_get(mhi_cntrl);
	mutex_lock(&mhi_cntrl->pm_mutex);

	spin_lock_bh(&misc->bw_lock);
	link_info = misc->bw_request;
	seq = misc->bw_request_seq;
	spin_unlock_bh(&misc->bw_lock);

	ret = misc->bw_scale(mhi_cntrl, &link_info);
	if (!ret) {
		mhi_cntrl->mhi_link_info = link_info;
		status = MHI_BW_SCALE_SUCCESS;
	} else if (ret == -EINVAL) {
		status = MHI_BW_SCALE_INVALID;
	}

	write_lock_bh(&mhi_cntrl->pm_lock);
	misc->bw_response = BW_SCALE_RESULT_VALID |
			    FIELD_PREP(BW_SCALE_RESULT_STATUS_MASK, status) |
			    FIELD_PREP(BW_SCALE_RESULT_SEQ_MASK, seq);
	mhi_send_bw_response(mhi_cntrl);
	write_unlock_bh(&mhi_cntrl->pm_lock);

	mutex_unlock(&mhi_cntrl->pm_mutex);
	mhi_cntrl->runtime_put(mhi_cntrl);
	mhi_device_put(mhi_cntrl->mhi_dev);
}

/* Called from the event ring processing with the lock of the ring held */
void mhi_misc_bw_request(struct mhi_controller *mhi_cntrl,
			 struct mhi_ring_element *tre)
{
	struct mhi_misc *misc = mhi_cntrl->misc;

	if (!misc->bw_scale)
		return;

	spin_lock_bh(&misc->bw_lock);
	misc->bw_request.target_link_speed = MHI_TRE_GET_EV_LINKSPEED(tre);
	misc->bw_request.target_link_width = MHI_TRE_GET_EV_LINKWIDTH(tre);
	misc->bw_request_seq = MHI_TRE_GET_EV_BW_REQ_SEQ(tre);
	spin_unlock_bh(&misc->bw_lock);

	queue_work(mhi_cntrl->hiprio_wq, &misc->bw_scale_work);
}

void mhi_controller_set_bw_scale_cb(struct mhi_controller *mhi_cntrl,
				    int (*cb)(struct mhi_controller *mhi_cntrl,
					      struct mhi_link_info *link_info))
{
	mhi_cntrl->misc->bw_scale = cb;
}
EXPORT_SYMBOL_GPL(mhi_controller_set_bw_scale_cb);

/* Tell the device about the event ring for its bandwidth requests */
void mhi_misc_init_mmio(struct mhi_controller *mhi_cntrl)
{
	struct mhi_event *mhi_event = mhi_cntrl->mhi_event;
	struct mhi_misc *misc = mhi_cntrl->misc;
	u32 chdb_off, offset;
	int i;

	misc->bw_response = 0;
	if (!misc->bw_scale)
		return;

	for (i = 0; i < mhi_cntrl->total_ev_rings; i++, mhi_event++) {
		if (mhi_event->data_type == MHI_ER_BW_SCALE)
			break;
	}

	if (i == mhi_cntrl->total_ev_rings ||
	    mhi_get_channel_doorbell_offset(mhi_cntrl, &chdb_off) ||
	    mhi_find_capability(mhi_cntrl, BW_SCALE_CAP_ID, &offset))
		return;

	misc->bw_scale_db = mhi_cntrl->regs + chdb_off + 8 * MHI_BW_SCALE_CHAN_DB;
	mhi_write_reg(mhi_cntrl, mhi_cntrl->regs, offset + BW_SCALE_CFG_OFFSET,
		      FIELD_PREP(BW_SCALE_CFG_CHAN_DB_ID_MASK, MHI_BW_SCALE_CHAN_DB) |
		      BW_SCALE_CFG_ENABLED_MASK |
		      FIELD_PREP(BW_SCALE_CFG_ER_ID_MASK, mhi_event->er_index));
}

/* The device is in M0 again, called with the pm_lock held for reading */
void mhi_misc_m0(struct mhi_controller *mhi_cntrl)
{
	mhi_send_bw_response(mhi_cntrl);
}

/* The device goes away, called without locks */
void mhi_misc_disable(struct mhi_controller *mhi_cntrl)
{
	cancel_work_sync(&mhi_cntrl->misc->bw_scale_work);
}

int mhi_misc_register(struct mhi_controller *mhi_cntrl)
{
	struct mhi_misc *misc = kzalloc(sizeof(*misc), GFP_KERNEL);

	if (!misc)
		return -ENOMEM;

	misc->mhi_cntrl = mhi_cntrl;
	spin_lock_init(&misc->bw_lock);
	INIT_WORK(&misc->bw_scale_work, mhi_bw_scale_work);
	mhi_cntrl->misc = misc;

	return 0;
}

void mhi_misc_unregister(struct mhi_controller *mhi_cntrl)
{
	kfree(mhi_cntrl->misc);
	mhi_cntrl->misc = NULL;
}
