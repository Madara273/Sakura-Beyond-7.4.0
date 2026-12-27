// SPDX-License-Identifier: GPL-2.0
/*
 * The post boot script of the kernel, as /sys/kernel/post_boot.sh
 *
 * It writes the settings that belong to this kernel in place of those the
 * script of the ROM has for its own one. KernelSU adds the line that starts it
 * to init.rc: init runs it like any other service, so it needs no usermode
 * helper (these stop working once init has a mount namespace of its own) and
 * no change to SELinux.
 */
#include <linux/init.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>

asm (
"	.pushsection .rodata, \"a\"			\n"
"	.global post_boot_script			\n"
"post_boot_script:				\n"
"	.incbin \"init/post_boot.sh\"		\n"
"	.global post_boot_script_end		\n"
"post_boot_script_end:				\n"
"	.popsection				\n"
);

extern const char post_boot_script[], post_boot_script_end[];

static ssize_t post_boot_read(struct file *file, struct kobject *kobj,
			      const struct bin_attribute *attr, char *buf,
			      loff_t off, size_t count)
{
	return memory_read_from_buffer(buf, count, &off, post_boot_script,
				       post_boot_script_end - post_boot_script);
}

static struct bin_attribute post_boot_attr = {
	.attr	= { .name = "post_boot.sh", .mode = 0400 },
	.read	= post_boot_read,
};

static int __init post_boot_init(void)
{
	post_boot_attr.size = post_boot_script_end - post_boot_script;
	return sysfs_create_bin_file(kernel_kobj, &post_boot_attr);
}
late_initcall(post_boot_init);
