/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * The 32-bit ioctl handlers of the Lahaina vendor drivers rebuild their
 * arguments on the stack of the calling process. Linux 7.3 no longer has the
 * two helpers for that.
 */
#ifndef _LINUX_SAKURA_COMPAT_IOCTL_H
#define _LINUX_SAKURA_COMPAT_IOCTL_H

#include <linux/compat.h>
#include <linux/minmax.h>
#include <linux/sizes.h>
#include <linux/uaccess.h>

static inline void __user *compat_alloc_user_space(unsigned long len)
{
	void __user *ptr;

	/* Too large for the address space of a 32-bit process */
	if (len > (((compat_uptr_t)~0) >> 1))
		return NULL;

	ptr = (void __user *)round_down(compat_user_stack_pointer() - len, 16);
	if (!access_ok(ptr, len))
		return NULL;

	return ptr;
}

/* Returns the number of bytes that were not copied */
static inline unsigned long copy_in_user(void __user *to,
					 const void __user *from,
					 unsigned long n)
{
	u8 buf[SZ_128];

	while (n) {
		unsigned long len = min_t(unsigned long, n, sizeof(buf));

		if (copy_from_user(buf, from, len) ||
		    copy_to_user(to, buf, len))
			break;

		to += len;
		from += len;
		n -= len;
	}

	return n;
}

#endif /* _LINUX_SAKURA_COMPAT_IOCTL_H */
