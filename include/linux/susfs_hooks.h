/* SPDX-License-Identifier: GPL-2.0-only */
/* SUSFS functions that the hooks in the core kernel code call. */
#ifndef _LINUX_SUSFS_HOOKS_H
#define _LINUX_SUSFS_HOOKS_H

#include <linux/types.h>
#include <linux/uidgid.h>

struct dentry;
struct filename;
struct inode;
struct kstat;
struct kstatfs;
struct mount;
struct new_utsname;
struct seq_file;
struct vfsmount;

/* fs/susfs.c */
bool susfs_is_current_ksu_domain(void);
bool susfs_is_inode_sus_path(struct inode *inode);
bool susfs_is_inode_sus_kstat(struct inode *inode, bool *out_is_fuse);
void susfs_sus_kstat_spoof_generic_fillattr(struct inode *inode,
					    struct kstat *stat, u32 result_mask);
void susfs_sus_kstat_spoof_show_map_vma(struct inode *inode, dev_t *out_dev,
					unsigned long *out_ino);
int susfs_sus_kstat_spoof_vfs_statfs(struct inode *inode, struct kstatfs *buf,
				     bool *is_fuse);
void susfs_sus_kstat_spoof_inotify_fdinfo(unsigned long *out_target_ino,
					  dev_t *out_target_dev);
void susfs_sus_kstat_spoof_proc_fd_seq_show(int *out_target_mnt_id,
					    unsigned long *out_target_ino,
					    dev_t target_dev);
void susfs_spoof_uname(struct new_utsname *tmp);
void susfs_spoof_cmdline_or_bootconfig(struct seq_file *m);
struct filename *susfs_open_redirect_spoof_do_sys_openat(struct inode *inode);
int susfs_open_redirect_spoof_vfs_readlink(struct inode *inode,
					   char __user *buffer, int buflen);
int susfs_open_redirect_spoof_do_proc_readlink(struct inode *inode,
					       char *tmp_buf, int buflen);
int susfs_open_redirect_spoof_show_map_vma_srcu(struct inode *inode,
						unsigned long *out_ino,
						dev_t *out_dev,
						char **out_spoofed_name);
bool susfs_is_priority_uid_filtered(uid_t uid);

/* fs/namespace.c */
int susfs_get_non_sus_mnt_id_from_mnt(struct mount *mnt);
struct vfsmount *susfs_get_non_sus_vfsmnt_from_vfsmnt(struct vfsmount *vfsmnt);

/* fs/statfs.c */
int statfs_by_dentry_wrapper(struct dentry *dentry, struct kstatfs *buf);
int calculate_f_flags_wrapper(struct vfsmount *mnt);

#endif /* _LINUX_SUSFS_HOOKS_H */
