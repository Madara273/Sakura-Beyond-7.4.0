/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2014-2015 ARM Ltd.
 */
#ifndef __LINUX_DMA_IOMMU_H
#define __LINUX_DMA_IOMMU_H

#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/iommu.h>

#ifdef CONFIG_IOMMU_DMA
int iommu_dma_reserve_iova(struct device *dev, dma_addr_t base, u64 size);
int iommu_dma_enable_best_fit_algo(struct device *dev);
#else
static inline int iommu_dma_reserve_iova(struct device *dev, dma_addr_t base,
					 u64 size)
{
	return -ENODEV;
}

static inline int iommu_dma_enable_best_fit_algo(struct device *dev)
{
	return -ENODEV;
}
#endif

#endif /* __LINUX_DMA_IOMMU_H */
