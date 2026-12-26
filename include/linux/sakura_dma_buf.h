/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Address based vmap of a dma-buf, as the Linux 5.4 vendor drivers use it.
 */
#ifndef _LINUX_SAKURA_DMA_BUF_H
#define _LINUX_SAKURA_DMA_BUF_H

#include <linux/dma-buf.h>
#include <linux/iosys-map.h>

static inline void *dma_buf_vmap_addr(struct dma_buf *dmabuf)
{
	struct iosys_map map;

	if (dma_buf_vmap_unlocked(dmabuf, &map))
		return NULL;

	if (WARN_ON_ONCE(map.is_iomem)) {
		dma_buf_vunmap_unlocked(dmabuf, &map);
		return NULL;
	}

	return map.vaddr;
}

static inline void dma_buf_vunmap_addr(struct dma_buf *dmabuf, void *vaddr)
{
	struct iosys_map map = IOSYS_MAP_INIT_VADDR(vaddr);

	dma_buf_vunmap_unlocked(dmabuf, &map);
}

#endif
