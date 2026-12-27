/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_ANDROID_BPF_COMPAT_H
#define _LINUX_ANDROID_BPF_COMPAT_H

#include <linux/types.h>
#include <linux/version.h>

#define ANDROID_BPF_COMPAT_SERIES "6.12"
/* First release in the 6.12 netd program range used by Android 26Q3. */
#define ANDROID_BPF_COMPAT_RELEASE ANDROID_BPF_COMPAT_SERIES ".75"

static inline bool android_bpf_use_compat_release(void)
{
	return LINUX_VERSION_MAJOR == 7 && LINUX_VERSION_PATCHLEVEL == 3;
}

static inline bool android_bpf_release_needs_override(unsigned int major,
						      unsigned int minor)
{
	return major < 5 || (major == 5 && minor < 15) ||
	       (android_bpf_use_compat_release() &&
		(major > 7 || (major == 7 && minor >= 3)));
}

#endif /* _LINUX_ANDROID_BPF_COMPAT_H */
