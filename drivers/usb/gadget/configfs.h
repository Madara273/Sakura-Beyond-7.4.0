/* SPDX-License-Identifier: GPL-2.0 */
#ifndef USB__GADGET__CONFIGFS__H
#define USB__GADGET__CONFIGFS__H

#include <linux/configfs.h>

void unregister_gadget_item(struct config_item *item);

struct config_group *usb_os_desc_prepare_interf_dir(
		struct config_group *parent,
		int n_interf,
		struct usb_os_desc **desc,
		char **names,
		struct module *owner);

static inline struct usb_os_desc *to_usb_os_desc(struct config_item *item)
{
	return container_of(to_config_group(item), struct usb_os_desc, group);
}

struct usb_composite_dev;
struct usb_ctrlrequest;

#ifdef CONFIG_USB_CONFIGFS_F_ACC
int acc_ctrlrequest(struct usb_composite_dev *cdev,
		    const struct usb_ctrlrequest *ctrl);
int acc_ctrlrequest_composite(struct usb_composite_dev *cdev,
			      const struct usb_ctrlrequest *ctrl);
void acc_disconnect(void);
#else
static inline int acc_ctrlrequest_composite(struct usb_composite_dev *cdev,
					    const struct usb_ctrlrequest *ctrl)
{
	return -EOPNOTSUPP;
}

static inline void acc_disconnect(void)
{
}
#endif

#endif /*  USB__GADGET__CONFIGFS__H */
