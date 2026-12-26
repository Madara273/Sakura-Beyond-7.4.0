// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2019-2021, The Linux Foundation. All rights reserved.
 *
 * QSMMU v500 support of the Linux 5.4 vendor kernel on top of the common
 * ARM SMMU driver: power control, handover of the streams the firmware has set
 * up, ACTLR settings, page tables for secure devices and the domain attributes
 * that the vendor drivers use.
 */

#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/idr.h>
#include <linux/interconnect.h>
#include <linux/interrupt.h>
#include <linux/io-pgtable.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/pci.h>
#include <linux/platform_device.h>
#include <linux/ratelimit.h>
#include <linux/regulator/consumer.h>
#include <soc/qcom/secure_buffer.h>

#include "arm/arm-smmu/arm-smmu.h"

#define ARM_SMMU_ICC_AVG_BW		0
#define ARM_SMMU_ICC_PEAK_BW_HIGH	1000
#define ARM_SMMU_ICC_PEAK_BW_LOW	0
#define ARM_SMMU_ICC_ACTIVE_ONLY_TAG	0x3

/* First page of the implementation defined space */
#define ARM_SMMU_IMPL_DEF0		2

#define ARM_MMU500_ACR_CACHE_LOCK	BIT(26)

#define ARM_SMMU_CB_FSYNR1_BID		GENMASK(15, 13)
#define ARM_SMMU_CB_FSYNR1_PID		GENMASK(12, 8)
#define ARM_SMMU_CB_FSYNR1_MID		GENMASK(7, 0)

#define S2CR_SHCFG_NSH			0x3

#define MAX_ASID			0xff

struct arm_smmu_power_resources {
	struct device			*dev;
	struct mutex			lock; /* Protects count */
	unsigned int			count;

	int				num_clocks;
	struct clk_bulk_data		*clocks;

	int				num_gdscs;
	struct regulator_bulk_data	*gdscs;
	u32				regulator_defer;

	struct icc_path			*icc_path;
};

struct actlr_setting {
	u16	id;
	u16	mask;
	u32	actlr;
};

struct qsmmuv500 {
	struct arm_smmu_device		smmu;
	struct actlr_setting		*actlrs;
	int				actlr_tbl_size;
	struct ida			asid_ida;
	bool				bypass_quirk;
	u8				bypass_cbndx;
};

static struct qsmmuv500 *to_qsmmuv500(struct arm_smmu_device *smmu)
{
	return container_of(smmu, struct qsmmuv500, smmu);
}

static struct arm_smmu_domain *to_smmu_domain(struct iommu_domain *dom)
{
	return container_of(dom, struct arm_smmu_domain, domain);
}

/* Devices of one group can share their settings through a node of its own */
static struct device_node *qsmmuv500_get_of_node(struct device *dev)
{
	struct device_node *np;

	if (!dev->of_node)
		return NULL;

	np = of_parse_phandle(dev->of_node, "qcom,iommu-group", 0);
	return np ? np : of_node_get(dev->of_node);
}

/* ---------------------------------- Power --------------------------------- */

static int arm_smmu_enable_regulators(struct arm_smmu_power_resources *pwr)
{
	int i, ret;

	for (i = 0; i < pwr->num_gdscs; i++) {
		ret = regulator_enable(pwr->gdscs[i].consumer);
		if (ret)
			goto err;
	}

	return 0;

err:
	while (i--)
		regulator_disable(pwr->gdscs[i].consumer);
	return ret;
}

static void arm_smmu_disable_regulators(struct arm_smmu_power_resources *pwr)
{
	int i, ret;

	for (i = pwr->num_gdscs - 1; i >= 0; i--) {
		ret = regulator_disable_deferred(pwr->gdscs[i].consumer,
						 pwr->regulator_defer);
		if (ret)
			dev_err(pwr->dev, "Failed to disable %s: %d\n",
				pwr->gdscs[i].supply, ret);
	}
}

/* Sleeps. SMMUs that are used from atomic context have no power resources. */
int arm_smmu_power_on(struct arm_smmu_device *smmu)
{
	struct arm_smmu_power_resources *pwr = smmu->pwr;
	int ret = 0;

	if (!pwr)
		return 0;

	mutex_lock(&pwr->lock);
	if (pwr->count) {
		pwr->count++;
		goto out_unlock;
	}

	ret = icc_set_bw(pwr->icc_path, ARM_SMMU_ICC_AVG_BW,
			 ARM_SMMU_ICC_PEAK_BW_HIGH);
	if (ret)
		goto out_unlock;

	ret = arm_smmu_enable_regulators(pwr);
	if (ret)
		goto out_disable_bus;

	ret = clk_bulk_prepare_enable(pwr->num_clocks, pwr->clocks);
	if (ret)
		goto out_disable_regulators;

	pwr->count = 1;
	mutex_unlock(&pwr->lock);
	return 0;

out_disable_regulators:
	arm_smmu_disable_regulators(pwr);
out_disable_bus:
	icc_set_bw(pwr->icc_path, ARM_SMMU_ICC_AVG_BW, ARM_SMMU_ICC_PEAK_BW_LOW);
out_unlock:
	mutex_unlock(&pwr->lock);
	return ret;
}

void arm_smmu_power_off(struct arm_smmu_device *smmu)
{
	struct arm_smmu_power_resources *pwr = smmu->pwr;

	if (!pwr)
		return;

	mutex_lock(&pwr->lock);
	if (WARN_ON(!pwr->count) || --pwr->count)
		goto out_unlock;

	/* Read to complete prior write transactions */
	if (smmu->pgshift) {
		arm_smmu_readl(smmu, ARM_SMMU_IMPL_DEF0, 0);
		/* Wait for read to complete before off */
		rmb();
	}

	clk_bulk_disable_unprepare(pwr->num_clocks, pwr->clocks);
	arm_smmu_disable_regulators(pwr);
	icc_set_bw(pwr->icc_path, ARM_SMMU_ICC_AVG_BW, ARM_SMMU_ICC_PEAK_BW_LOW);
out_unlock:
	mutex_unlock(&pwr->lock);
}

static void qsmmuv500_probe_power_off(void *data)
{
	arm_smmu_power_off(data);
}

void arm_smmu_probe_power_off(struct arm_smmu_device *smmu)
{
	devm_release_action(smmu->dev, qsmmuv500_probe_power_off, smmu);
}

static int arm_smmu_init_clocks(struct arm_smmu_power_resources *pwr)
{
	int i, ret;

	ret = devm_clk_bulk_get_all(pwr->dev, &pwr->clocks);
	if (ret < 0)
		return dev_err_probe(pwr->dev, ret, "Couldn't get the clocks\n");

	pwr->num_clocks = ret;
	for (i = 0; i < pwr->num_clocks; i++) {
		struct clk *c = pwr->clocks[i].clk;

		if (!clk_get_rate(c))
			clk_set_rate(c, clk_round_rate(c, 1000));
	}

	return 0;
}

static int arm_smmu_init_regulators(struct arm_smmu_power_resources *pwr)
{
	struct device_node *np = pwr->dev->of_node;
	struct property *prop;
	const char *cname;
	int i = 0;

	pwr->num_gdscs = of_property_count_strings(np, "qcom,regulator-names");
	if (pwr->num_gdscs < 1) {
		pwr->num_gdscs = 0;
		return 0;
	}

	pwr->gdscs = devm_kcalloc(pwr->dev, pwr->num_gdscs, sizeof(*pwr->gdscs),
				  GFP_KERNEL);
	if (!pwr->gdscs)
		return -ENOMEM;

	of_property_read_u32(np, "qcom,deferred-regulator-disable-delay",
			     &pwr->regulator_defer);

	of_property_for_each_string(np, "qcom,regulator-names", prop, cname)
		pwr->gdscs[i++].supply = cname;

	return devm_regulator_bulk_get(pwr->dev, pwr->num_gdscs, pwr->gdscs);
}

static int arm_smmu_init_interconnect(struct arm_smmu_power_resources *pwr)
{
	struct device *dev = pwr->dev;

	/* We don't want the interconnect APIs to print an error message */
	if (!of_property_present(dev->of_node, "interconnects"))
		return 0;

	pwr->icc_path = devm_of_icc_get(dev, NULL);
	if (IS_ERR_OR_NULL(pwr->icc_path))
		return dev_err_probe(dev, pwr->icc_path ?
				     PTR_ERR(pwr->icc_path) : -EINVAL,
				     "Unable to read interconnect path\n");

	if (of_property_read_bool(dev->of_node, "qcom,active-only"))
		icc_set_tag(pwr->icc_path, ARM_SMMU_ICC_ACTIVE_ONLY_TAG);

	return 0;
}

static int arm_smmu_init_power_resources(struct arm_smmu_device *smmu)
{
	struct arm_smmu_power_resources *pwr;
	int ret;

	pwr = devm_kzalloc(smmu->dev, sizeof(*pwr), GFP_KERNEL);
	if (!pwr)
		return -ENOMEM;

	pwr->dev = smmu->dev;
	mutex_init(&pwr->lock);

	ret = arm_smmu_init_clocks(pwr);
	if (ret)
		return ret;

	ret = arm_smmu_init_regulators(pwr);
	if (ret)
		return ret;

	ret = arm_smmu_init_interconnect(pwr);
	if (ret)
		return ret;

	/*
	 * Nothing but a bus vote: keep it. It is active only, so it doesn't
	 * stop the system from sleeping, and mappings from atomic context don't
	 * have to care about power.
	 */
	if (!pwr->num_clocks && !pwr->num_gdscs)
		return icc_set_bw(pwr->icc_path, ARM_SMMU_ICC_AVG_BW,
				  ARM_SMMU_ICC_PEAK_BW_HIGH);

	smmu->pwr = pwr;
	ret = arm_smmu_power_on(smmu);
	if (ret)
		return ret;

	/* Undone by arm_smmu_probe_power_off() */
	return devm_add_action_or_reset(smmu->dev, qsmmuv500_probe_power_off,
					smmu);
}

/* ------------------------------ Page tables ------------------------------- */

static void qsmmuv500_tlb_flush_all(void *cookie)
{
	struct arm_smmu_domain *smmu_domain = cookie;

	if (arm_smmu_power_on(smmu_domain->smmu))
		return;

	smmu_domain->qti.flush_ops->tlb_flush_all(cookie);
	arm_smmu_power_off(smmu_domain->smmu);
}

static void qsmmuv500_tlb_flush_walk(unsigned long iova, size_t size,
				     size_t granule, void *cookie)
{
	struct arm_smmu_domain *smmu_domain = cookie;

	if (arm_smmu_power_on(smmu_domain->smmu))
		return;

	smmu_domain->qti.flush_ops->tlb_flush_walk(iova, size, granule, cookie);
	arm_smmu_power_off(smmu_domain->smmu);
}

/* Only called for an unmap, the core driver has turned the power on */
static void qsmmuv500_tlb_add_page(struct iommu_iotlb_gather *gather,
				   unsigned long iova, size_t granule,
				   void *cookie)
{
	struct arm_smmu_domain *smmu_domain = cookie;

	smmu_domain->qti.flush_ops->tlb_add_page(gather, iova, granule, cookie);
}

static const struct iommu_flush_ops qsmmuv500_pwr_tlb_ops = {
	.tlb_flush_all	= qsmmuv500_tlb_flush_all,
	.tlb_flush_walk	= qsmmuv500_tlb_flush_walk,
	.tlb_add_page	= qsmmuv500_tlb_add_page,
};

/* The page tables of a secure device must be readable for its VM */
static void *qsmmuv500_alloc_secure_table(void *cookie, size_t size, gfp_t gfp)
{
	struct arm_smmu_domain *smmu_domain = cookie;
	int dest_vmids[2] = { VMID_HLOS, smmu_domain->qti.secure_vmid };
	int dest_perms[2] = { PERM_READ | PERM_WRITE, PERM_READ };
	u32 source_vmid = VMID_HLOS;
	int order = get_order(size);
	void *table;
	int ret;

	/* The hypervisor call sleeps, whatever the caller has asked for */
	table = (void *)__get_free_pages(GFP_KERNEL | __GFP_ZERO, order);
	if (!table)
		return NULL;

	ret = hyp_assign_phys(virt_to_phys(table), PAGE_SIZE << order,
			      &source_vmid, 1, dest_vmids, dest_perms, 2);
	if (WARN_ON(ret)) {
		free_pages((unsigned long)table, order);
		return NULL;
	}

	return table;
}

static void qsmmuv500_free_secure_table(void *cookie, void *table, size_t size)
{
	struct arm_smmu_domain *smmu_domain = cookie;
	u32 source_vmids[2] = { VMID_HLOS, smmu_domain->qti.secure_vmid };
	int dest_perms = PERM_READ | PERM_WRITE | PERM_EXEC;
	int dest_vmid = VMID_HLOS;
	int order = get_order(size);

	/* Better leak the page than let it crash the kernel later on */
	if (WARN_ON(hyp_assign_phys(virt_to_phys(table), PAGE_SIZE << order,
				    source_vmids, 2, &dest_vmid, &dest_perms, 1)))
		return;

	free_pages((unsigned long)table, order);
}

static void qsmmuv500_setup_pgtable_cfg(struct arm_smmu_domain *smmu_domain,
					struct io_pgtable_cfg *cfg)
{
	struct arm_smmu_qti_domain *qti = &smmu_domain->qti;

	if (test_bit(DOMAIN_ATTR_PAGE_TABLE_FORCE_COHERENT, qti->attributes))
		cfg->coherent_walk = true;

	if (qti->secure_vmid) {
		cfg->alloc = qsmmuv500_alloc_secure_table;
		cfg->free = qsmmuv500_free_secure_table;
	}

	qti->flush_ops = smmu_domain->flush_ops;
	if (smmu_domain->smmu->pwr) {
		smmu_domain->flush_ops = &qsmmuv500_pwr_tlb_ops;
		cfg->tlb = smmu_domain->flush_ops;
	}

	smmu_domain->cfg.flush_walk_prefer_tlbiasid = true;
}

static void qsmmuv500_save_pgtable_cfg(struct arm_smmu_domain *smmu_domain,
				       struct io_pgtable_cfg *cfg)
{
	smmu_domain->qti.coherent_walk = cfg->coherent_walk;
	smmu_domain->qti.ttbr0 = cfg->arm_lpae_s1_cfg.ttbr |
		FIELD_PREP(ARM_SMMU_TTBRn_ASID, (u64)smmu_domain->cfg.asid);
}

/* ------------------------------ Context banks ----------------------------- */

/* Settings of a default domain, drivers set up their own domains themselves */
static void qsmmuv500_setup_default_domain(struct arm_smmu_domain *smmu_domain,
					   struct device *dev)
{
	struct arm_smmu_qti_domain *qti = &smmu_domain->qti;
	struct device_node *np = qsmmuv500_get_of_node(dev);
	const char *str;
	u32 val;

	if (!np)
		return;

	/*
	 * default value:
	 * Stall-on-fault
	 * return abort
	 */
	if (of_property_match_string(np, "qcom,iommu-faults", "stall-disable") >= 0)
		set_bit(DOMAIN_ATTR_FAULT_MODEL_NO_STALL, qti->attributes);

	if (of_property_match_string(np, "qcom,iommu-faults", "no-CFRE") >= 0)
		set_bit(DOMAIN_ATTR_FAULT_MODEL_NO_CFRE, qti->attributes);

	if (of_property_match_string(np, "qcom,iommu-faults", "HUPCF") >= 0)
		set_bit(DOMAIN_ATTR_FAULT_MODEL_HUPCF, qti->attributes);

	if (of_property_match_string(np, "qcom,iommu-faults", "non-fatal") >= 0)
		set_bit(DOMAIN_ATTR_NON_FATAL_FAULTS, qti->attributes);

	if (!of_property_read_u32(np, "qcom,iommu-vmid", &val))
		qti->secure_vmid = val;

	if (!of_property_read_string(np, "qcom,iommu-pagetable", &str)) {
		if (!strcmp(str, "coherent"))
			set_bit(DOMAIN_ATTR_PAGE_TABLE_FORCE_COHERENT,
				qti->attributes);
		else if (!strcmp(str, "LLC"))
			set_bit(DOMAIN_ATTR_USE_UPSTREAM_HINT, qti->attributes);
		else if (!strcmp(str, "LLC_NWA"))
			set_bit(DOMAIN_ATTR_USE_LLC_NWA, qti->attributes);
	}

	if (of_property_read_bool(np, "qcom,iommu-earlymap"))
		set_bit(DOMAIN_ATTR_EARLY_MAP, qti->attributes);

	of_node_put(np);
}

static int qsmmuv500_init_context(struct arm_smmu_domain *smmu_domain,
				  struct io_pgtable_cfg *cfg, struct device *dev)
{
	struct arm_smmu_qti_domain *qti = &smmu_domain->qti;

	/* The page table of a process never gets here */
	if (test_bit(DOMAIN_ATTR_DYNAMIC, qti->attributes))
		return -EINVAL;

	if (smmu_domain->domain.type & __IOMMU_DOMAIN_DMA_API)
		qsmmuv500_setup_default_domain(smmu_domain, dev);

	smmu_domain->cfg.asid = smmu_domain->cfg.cbndx + 1;
	qti->coherent_dev = of_dma_is_coherent(dev->of_node);
	qsmmuv500_setup_pgtable_cfg(smmu_domain, cfg);

	return 0;
}

/*
 * Checks for "qcom,iommu-dma-addr-pool" property to specify the DMA layer IOVA
 * range for the domain.
 */
static int qsmmuv500_adjust_domain_geometry(struct arm_smmu_domain *smmu_domain,
					    struct device *dev)
{
	struct iommu_domain_geometry *geometry = &smmu_domain->domain.geometry;
	struct device_node *np = qsmmuv500_get_of_node(dev);
	dma_addr_t base, end;
	const __be32 *ranges;
	int naddr, nsize, len;
	const char *str;
	int ret = 0;

	if (!np)
		return 0;

	ranges = of_get_property(np, "qcom,iommu-dma-addr-pool", &len);
	if (ranges) {
		len /= sizeof(u32);
		naddr = of_n_addr_cells(np);
		nsize = of_n_size_cells(np);
		if (!naddr || !nsize || len < naddr + nsize) {
			dev_err(dev, "Invalid qcom,iommu-dma-addr-pool\n");
			ret = -EINVAL;
			goto out;
		}

		base = of_read_number(ranges, naddr);
		end = base + of_read_number(ranges + naddr, nsize) - 1;
	} else if (!of_property_read_string(np, "qcom,iommu-dma", &str) &&
		   !strcmp(str, "fastmap")) {
		/* These devices expect 32 bit addresses */
		base = 0;
		end = SZ_4G - 1;
	} else {
		goto out;
	}

	if (base < geometry->aperture_start || end > geometry->aperture_end ||
	    end < base) {
		ret = -EINVAL;
		goto out;
	}

	geometry->aperture_start = base;
	geometry->aperture_end = end;
out:
	of_node_put(np);
	return ret;
}

static bool qsmmuv500_get_actlr(struct arm_smmu_device *smmu,
				struct device *dev, u32 *actlr)
{
	struct iommu_fwspec *fwspec = dev_iommu_fwspec_get(dev);
	struct qsmmuv500 *qsmmu = to_qsmmuv500(smmu);
	bool found = false;
	int i, j;

	for (i = 0; i < qsmmu->actlr_tbl_size; i++) {
		struct actlr_setting *s = &qsmmu->actlrs[i];

		for (j = 0; j < fwspec->num_ids; j++) {
			u16 id = FIELD_GET(ARM_SMMU_SMR_ID, fwspec->ids[j]);
			u16 mask = FIELD_GET(ARM_SMMU_SMR_MASK, fwspec->ids[j]);

			if ((id ^ s->id) & ~(mask | s->mask))
				continue;

			if (found && *actlr != s->actlr)
				dev_warn(dev, "ACTLR 0x%x and 0x%x both match\n",
					 *actlr, s->actlr);
			else
				*actlr = s->actlr;
			found = true;
			break;
		}
	}

	return found;
}

static int qsmmuv500_init_context_bank(struct arm_smmu_domain *smmu_domain,
				       struct io_pgtable_cfg *cfg,
				       struct device *dev)
{
	struct arm_smmu_device *smmu = smmu_domain->smmu;
	struct arm_smmu_qti_domain *qti = &smmu_domain->qti;
	int idx = smmu_domain->cfg.cbndx;
	struct arm_smmu_cb *cb = &smmu->cbs[idx];
	u32 actlr;
	int ret;

	ret = qsmmuv500_adjust_domain_geometry(smmu_domain, dev);
	if (ret)
		return ret;

	qsmmuv500_save_pgtable_cfg(smmu_domain, cfg);

	if (!(smmu->options & ARM_SMMU_OPT_SPLIT_TABLES))
		clear_bit(DOMAIN_ATTR_SPLIT_TABLES, qti->attributes);

	if (test_bit(DOMAIN_ATTR_SPLIT_TABLES, qti->attributes)) {
		struct io_pgtable_cfg ttbr1_cfg = *cfg;

		ttbr1_cfg.quirks |= IO_PGTABLE_QUIRK_ARM_TTBR1;
		qti->ttbr1_ops = alloc_io_pgtable_ops(ARM_64_LPAE_S1, &ttbr1_cfg,
						      smmu_domain);
		if (!qti->ttbr1_ops)
			return -ENOMEM;

		/* Walk both tables */
		cb->tcr[0] &= ~ARM_SMMU_TCR_EPD1;
		cb->tcr[0] |= arm_smmu_lpae_tcr(&ttbr1_cfg) & ~ARM_SMMU_TCR_EPD0;
		cb->ttbr[1] = FIELD_PREP(ARM_SMMU_TTBRn_ASID,
					 (u64)smmu_domain->cfg.asid) |
			      ttbr1_cfg.arm_lpae_s1_cfg.ttbr;
	}

	if (qsmmuv500_get_actlr(smmu, dev, &actlr))
		arm_smmu_cb_write(smmu, idx, ARM_SMMU_CB_ACTLR, actlr);

	return 0;
}

static void qsmmuv500_write_sctlr(struct arm_smmu_device *smmu, int idx, u32 reg)
{
	struct arm_smmu_domain *smmu_domain =
		container_of(smmu->cbs[idx].cfg, struct arm_smmu_domain, cfg);
	struct arm_smmu_qti_domain *qti = &smmu_domain->qti;

	/*
	 * Override cacheability, shareability, r/w allocation for
	 * clients who are io-coherent. Ensure bypass transactions are
	 * Non-shareable only for clients who are not io-coherent.
	 */
	if (qti->coherent_dev)
		reg |= FIELD_PREP(ARM_SMMU_SCTLR_WACFG, ARM_SMMU_SCTLR_WACFG_WA) |
		       FIELD_PREP(ARM_SMMU_SCTLR_RACFG, ARM_SMMU_SCTLR_RACFG_RA) |
		       FIELD_PREP(ARM_SMMU_SCTLR_SHCFG, ARM_SMMU_SCTLR_SHCFG_OSH) |
		       ARM_SMMU_SCTLR_MTCFG |
		       FIELD_PREP(ARM_SMMU_SCTLR_MEM_ATTR,
				  ARM_SMMU_SCTLR_MEM_ATTR_OISH_WB_CACHE);
	else
		reg |= FIELD_PREP(ARM_SMMU_SCTLR_SHCFG, ARM_SMMU_SCTLR_SHCFG_NSH);

	if (!test_bit(DOMAIN_ATTR_FAULT_MODEL_NO_STALL, qti->attributes))
		reg |= ARM_SMMU_SCTLR_CFCFG;

	if (test_bit(DOMAIN_ATTR_FAULT_MODEL_NO_CFRE, qti->attributes))
		reg &= ~ARM_SMMU_SCTLR_CFRE;

	if (test_bit(DOMAIN_ATTR_FAULT_MODEL_HUPCF, qti->attributes))
		reg |= ARM_SMMU_SCTLR_HUPCF;

	if (test_bit(DOMAIN_ATTR_S1_BYPASS, qti->attributes) ||
	    test_bit(DOMAIN_ATTR_EARLY_MAP, qti->attributes))
		reg &= ~ARM_SMMU_SCTLR_M;

	arm_smmu_cb_write(smmu, idx, ARM_SMMU_CB_SCTLR, reg);

	/*
	 * Flush the context bank after modifying ACTLR to ensure there
	 * are no cache entries with stale state
	 */
	qti->flush_ops->tlb_flush_all(smmu_domain);
}

/* Take over the context bank if the firmware has set one up for the device */
static int qsmmuv500_alloc_context_bank(struct arm_smmu_domain *smmu_domain,
					struct arm_smmu_device *smmu,
					struct device *dev, int start)
{
	struct arm_smmu_master_cfg *cfg = dev_iommu_priv_get(dev);
	struct iommu_fwspec *fwspec = dev_iommu_fwspec_get(dev);
	int i, idx, cb = -EINVAL;

	mutex_lock(&smmu->stream_map_mutex);
	for_each_cfg_sme(cfg, fwspec, i, idx) {
		if (smmu->s2crs[idx].cb_handoff)
			cb = smmu->s2crs[idx].cbndx;
	}

	for (i = 0; cb >= 0 && i < smmu->num_mapping_groups; i++) {
		if (smmu->s2crs[i].cb_handoff && smmu->s2crs[i].cbndx == cb) {
			smmu->s2crs[i].cb_handoff = false;
			smmu->s2crs[i].count -= 1;
		}
	}
	mutex_unlock(&smmu->stream_map_mutex);

	if (cb >= 0)
		return cb;

	return __arm_smmu_alloc_bitmap(smmu->context_map, start,
				       smmu->num_context_banks);
}

/* ------------------------- Page tables of processes ----------------------- */

/*
 * Set up a domain that has no context bank of its own. The GPU loads its page
 * table into the context bank of the device when it switches the process.
 */
int iommu_attach_dynamic_domain(struct iommu_domain *domain, struct device *dev)
{
	struct arm_smmu_master_cfg *master = dev_iommu_priv_get(dev);
	struct arm_smmu_domain *parent, *smmu_domain = to_smmu_domain(domain);
	struct arm_smmu_cfg *cfg = &smmu_domain->cfg;
	struct arm_smmu_device *smmu;
	struct io_pgtable_cfg pgtbl_cfg;
	struct io_pgtable_ops *ops;
	int ret = 0;

	if (!master)
		return -ENODEV;
	smmu = master->smmu;

	mutex_lock(&smmu_domain->init_mutex);
	if (smmu_domain->smmu) {
		ret = smmu_domain->smmu == smmu ? 0 : -EINVAL;
		goto out_unlock;
	}

	if (!test_bit(DOMAIN_ATTR_DYNAMIC, smmu_domain->qti.attributes) ||
	    cfg->cbndx >= smmu->num_context_banks ||
	    !smmu->cbs[cfg->cbndx].cfg) {
		ret = -EINVAL;
		goto out_unlock;
	}

	parent = container_of(smmu->cbs[cfg->cbndx].cfg, struct arm_smmu_domain,
			      cfg);

	ret = ida_alloc_range(&to_qsmmuv500(smmu)->asid_ida,
			      smmu->num_context_banks + 2, MAX_ASID, GFP_KERNEL);
	if (ret < 0) {
		dev_err(smmu->dev, "dynamic ASID allocation failed: %d\n", ret);
		goto out_unlock;
	}

	cfg->asid = ret;
	cfg->fmt = parent->cfg.fmt;
	cfg->cbar = parent->cfg.cbar;
	cfg->irptndx = ARM_SMMU_INVALID_IRPTNDX;
	smmu_domain->stage = parent->stage;
	smmu_domain->flush_ops = parent->qti.flush_ops;
	smmu_domain->smmu = smmu;

	pgtbl_cfg = (struct io_pgtable_cfg) {
		.pgsize_bitmap	= smmu->pgsize_bitmap,
		.ias		= smmu->va_size,
		.oas		= smmu->ipa_size,
		.coherent_walk	= smmu->features & ARM_SMMU_FEAT_COHERENT_WALK,
		.tlb		= smmu_domain->flush_ops,
		.iommu_dev	= smmu->dev,
	};
	qsmmuv500_setup_pgtable_cfg(smmu_domain, &pgtbl_cfg);

	ops = alloc_io_pgtable_ops(ARM_64_LPAE_S1, &pgtbl_cfg, smmu_domain);
	if (!ops) {
		ida_free(&to_qsmmuv500(smmu)->asid_ida, cfg->asid);
		smmu_domain->smmu = NULL;
		ret = -ENOMEM;
		goto out_unlock;
	}

	qsmmuv500_save_pgtable_cfg(smmu_domain, &pgtbl_cfg);
	domain->pgsize_bitmap = pgtbl_cfg.pgsize_bitmap;
	domain->geometry.aperture_end = (1UL << pgtbl_cfg.ias) - 1;
	domain->geometry.force_aperture = true;
	smmu_domain->pgtbl_ops = ops;
	ret = 0;

out_unlock:
	mutex_unlock(&smmu_domain->init_mutex);
	return ret;
}
EXPORT_SYMBOL(iommu_attach_dynamic_domain);

static bool qsmmuv500_free_context(struct arm_smmu_domain *smmu_domain)
{
	struct arm_smmu_device *smmu = smmu_domain->smmu;

	if (!test_bit(DOMAIN_ATTR_DYNAMIC, smmu_domain->qti.attributes))
		return false;

	/* This flushes the TLB, so the ASID is free afterwards */
	free_io_pgtable_ops(smmu_domain->pgtbl_ops);
	ida_free(&to_qsmmuv500(smmu)->asid_ida, smmu_domain->cfg.asid);
	return true;
}

/* ------------------------------ Domain attributes ------------------------- */

static bool is_static_domain(struct iommu_domain *domain)
{
	return domain->type == IOMMU_DOMAIN_IDENTITY ||
	       domain->type == IOMMU_DOMAIN_BLOCKED;
}

int iommu_domain_get_attr(struct iommu_domain *domain, enum iommu_attr attr,
			  void *data)
{
	struct arm_smmu_domain *smmu_domain;
	struct arm_smmu_qti_domain *qti;
	int ret = 0;

	/* Shared by all devices, there is nothing behind it */
	if (is_static_domain(domain)) {
		switch (attr) {
		case DOMAIN_ATTR_S1_BYPASS:
			*(int *)data = domain->type == IOMMU_DOMAIN_IDENTITY;
			return 0;
		case DOMAIN_ATTR_FAST:
		case DOMAIN_ATTR_ATOMIC:
		case DOMAIN_ATTR_EARLY_MAP:
			*(int *)data = 0;
			return 0;
		default:
			return -ENODEV;
		}
	}

	smmu_domain = to_smmu_domain(domain);
	qti = &smmu_domain->qti;

	mutex_lock(&smmu_domain->init_mutex);
	switch (attr) {
	case DOMAIN_ATTR_PT_BASE_ADDR:
	case DOMAIN_ATTR_CONTEXT_BANK:
	case DOMAIN_ATTR_TTBR0:
	case DOMAIN_ATTR_CONTEXTIDR:
	case DOMAIN_ATTR_PAGE_TABLE_IS_COHERENT:
		/* not valid until we are attached */
		if (!smmu_domain->smmu) {
			ret = -ENODEV;
			break;
		}

		if (attr == DOMAIN_ATTR_PT_BASE_ADDR)
			*(phys_addr_t *)data = qti->ttbr0 & ~ARM_SMMU_TTBRn_ASID;
		else if (attr == DOMAIN_ATTR_CONTEXT_BANK)
			*(unsigned int *)data = smmu_domain->cfg.cbndx;
		else if (attr == DOMAIN_ATTR_TTBR0)
			*(u64 *)data = qti->ttbr0;
		else if (attr == DOMAIN_ATTR_CONTEXTIDR)
			*(u32 *)data = qti->procid;
		else
			*(int *)data = qti->coherent_walk;
		break;
	case DOMAIN_ATTR_PROCID:
		*(u32 *)data = qti->procid;
		break;
	case DOMAIN_ATTR_SECURE_VMID:
		*(int *)data = qti->secure_vmid ? : VMID_INVAL;
		break;
	case DOMAIN_ATTR_DYNAMIC:
	case DOMAIN_ATTR_NON_FATAL_FAULTS:
	case DOMAIN_ATTR_S1_BYPASS:
	case DOMAIN_ATTR_ATOMIC:
	case DOMAIN_ATTR_FAST:
	case DOMAIN_ATTR_USE_UPSTREAM_HINT:
	case DOMAIN_ATTR_USE_LLC_NWA:
	case DOMAIN_ATTR_EARLY_MAP:
	case DOMAIN_ATTR_PAGE_TABLE_FORCE_COHERENT:
	case DOMAIN_ATTR_FAULT_MODEL_NO_CFRE:
	case DOMAIN_ATTR_FAULT_MODEL_NO_STALL:
	case DOMAIN_ATTR_FAULT_MODEL_HUPCF:
	case DOMAIN_ATTR_SPLIT_TABLES:
		*(int *)data = test_bit(attr, qti->attributes);
		break;
	default:
		ret = -ENODEV;
		break;
	}
	mutex_unlock(&smmu_domain->init_mutex);

	return ret;
}
EXPORT_SYMBOL(iommu_domain_get_attr);

static int qsmmuv500_enable_s1_translations(struct arm_smmu_domain *smmu_domain)
{
	struct arm_smmu_device *smmu = smmu_domain->smmu;
	int idx = smmu_domain->cfg.cbndx;
	u32 reg;
	int ret;

	ret = arm_smmu_power_on(smmu);
	if (ret)
		return ret;

	reg = arm_smmu_cb_read(smmu, idx, ARM_SMMU_CB_SCTLR);
	reg |= ARM_SMMU_SCTLR_M;
	arm_smmu_cb_write(smmu, idx, ARM_SMMU_CB_SCTLR, reg);
	arm_smmu_power_off(smmu);

	return 0;
}

int iommu_domain_set_attr(struct iommu_domain *domain, enum iommu_attr attr,
			  void *data)
{
	struct arm_smmu_domain *smmu_domain;
	struct arm_smmu_qti_domain *qti;
	int ret = 0;

	if (is_static_domain(domain))
		return -ENODEV;

	smmu_domain = to_smmu_domain(domain);
	qti = &smmu_domain->qti;

	mutex_lock(&smmu_domain->init_mutex);
	switch (attr) {
	case DOMAIN_ATTR_PROCID:
	case DOMAIN_ATTR_CONTEXT_BANK:
	case DOMAIN_ATTR_SECURE_VMID:
	case DOMAIN_ATTR_DYNAMIC:
	case DOMAIN_ATTR_S1_BYPASS:
	case DOMAIN_ATTR_ATOMIC:
	case DOMAIN_ATTR_USE_UPSTREAM_HINT:
	case DOMAIN_ATTR_USE_LLC_NWA:
	case DOMAIN_ATTR_PAGE_TABLE_FORCE_COHERENT:
	case DOMAIN_ATTR_SPLIT_TABLES:
		/* can't be changed while attached */
		if (smmu_domain->smmu)
			ret = -EBUSY;
		else if (attr == DOMAIN_ATTR_PROCID)
			qti->procid = *(u32 *)data;
		else if (attr == DOMAIN_ATTR_SECURE_VMID)
			qti->secure_vmid = *(int *)data;
		else if (attr != DOMAIN_ATTR_CONTEXT_BANK)
			assign_bit(attr, qti->attributes, *(int *)data);
		/* ... and it can only be set for dynamic contexts. */
		else if (test_bit(DOMAIN_ATTR_DYNAMIC, qti->attributes))
			smmu_domain->cfg.cbndx = *(unsigned int *)data;
		else
			ret = -EINVAL;
		break;
	case DOMAIN_ATTR_NON_FATAL_FAULTS:
		assign_bit(attr, qti->attributes, *(int *)data);
		break;
	case DOMAIN_ATTR_FAULT_MODEL_NO_CFRE:
	case DOMAIN_ATTR_FAULT_MODEL_NO_STALL:
	case DOMAIN_ATTR_FAULT_MODEL_HUPCF:
		if (*(int *)data)
			set_bit(attr, qti->attributes);
		break;
	case DOMAIN_ATTR_FAST:
		/* The DMA API of the kernel is used instead */
		if (*(int *)data)
			ret = -ENOTSUPP;
		break;
	case DOMAIN_ATTR_EARLY_MAP:
		if (!*(int *)data && smmu_domain->smmu)
			ret = qsmmuv500_enable_s1_translations(smmu_domain);
		if (!ret)
			assign_bit(attr, qti->attributes, *(int *)data);
		break;
	default:
		ret = -ENODEV;
		break;
	}
	mutex_unlock(&smmu_domain->init_mutex);

	return ret;
}
EXPORT_SYMBOL(iommu_domain_set_attr);

/* ---------------------------------- Faults -------------------------------- */

int iommu_get_fault_ids(struct iommu_domain *domain, struct iommu_fault_ids *f_ids)
{
	struct arm_smmu_domain *smmu_domain;
	struct arm_smmu_device *smmu;
	u32 fsr, fsynr1;
	int idx, ret;

	if (!domain || !f_ids || is_static_domain(domain))
		return -EINVAL;

	smmu_domain = to_smmu_domain(domain);
	smmu = smmu_domain->smmu;
	if (!smmu)
		return -EINVAL;
	idx = smmu_domain->cfg.cbndx;

	ret = arm_smmu_power_on(smmu);
	if (ret)
		return ret;

	fsr = arm_smmu_cb_read(smmu, idx, ARM_SMMU_CB_FSR);
	fsynr1 = arm_smmu_cb_read(smmu, idx, ARM_SMMU_CB_FSYNR1);
	arm_smmu_power_off(smmu);

	if (!(fsr & ARM_SMMU_CB_FSR_FAULT))
		return -EINVAL;

	f_ids->bid = FIELD_GET(ARM_SMMU_CB_FSYNR1_BID, fsynr1);
	f_ids->pid = FIELD_GET(ARM_SMMU_CB_FSYNR1_PID, fsynr1);
	f_ids->mid = FIELD_GET(ARM_SMMU_CB_FSYNR1_MID, fsynr1);

	return 0;
}
EXPORT_SYMBOL(iommu_get_fault_ids);

static irqreturn_t qsmmuv500_context_fault(int irq, void *dev)
{
	static DEFINE_RATELIMIT_STATE(rs, DEFAULT_RATELIMIT_INTERVAL,
				      DEFAULT_RATELIMIT_BURST);
	struct arm_smmu_domain *smmu_domain = dev;
	struct arm_smmu_device *smmu = smmu_domain->smmu;
	struct arm_smmu_context_fault_info cfi;
	int idx = smmu_domain->cfg.cbndx;
	phys_addr_t phys_soft;
	int flags, ret;
	u32 fsynr1;

	if (arm_smmu_power_on(smmu))
		return IRQ_NONE;

	arm_smmu_read_context_fault_info(smmu, idx, &cfi);
	if (!(cfi.fsr & ARM_SMMU_CB_FSR_FAULT)) {
		arm_smmu_power_off(smmu);
		return IRQ_NONE;
	}

	fsynr1 = arm_smmu_cb_read(smmu, idx, ARM_SMMU_CB_FSYNR1);
	flags = cfi.fsynr & ARM_SMMU_CB_FSYNR0_WNR ? IOMMU_FAULT_WRITE :
						     IOMMU_FAULT_READ;
	if (cfi.fsr & ARM_SMMU_CB_FSR_TF)
		flags |= IOMMU_FAULT_TRANSLATION;
	if (cfi.fsr & ARM_SMMU_CB_FSR_PF)
		flags |= IOMMU_FAULT_PERMISSION;
	if (cfi.fsr & ARM_SMMU_CB_FSR_EF)
		flags |= IOMMU_FAULT_EXTERNAL;
	if (cfi.fsr & ARM_SMMU_CB_FSR_SS)
		flags |= IOMMU_FAULT_TRANSACTION_STALLED;

	/*
	 * The address in the CB's FAR is not sign-extended, so lets perform the
	 * sign extension here, as iommu_iova_to_phys() expects the
	 * IOVA to be sign extended.
	 */
	if (smmu_domain->qti.ttbr1_ops && (cfi.iova & BIT_ULL(smmu->va_size)))
		cfi.iova |= GENMASK_ULL(63, smmu->va_size + 1);

	phys_soft = iommu_iova_to_phys(&smmu_domain->domain, cfi.iova);
	ret = report_iommu_fault(&smmu_domain->domain, smmu->dev, cfi.iova, flags);
	if (ret && ret != -EBUSY && __ratelimit(&rs)) {
		arm_smmu_print_context_fault_info(smmu, idx, &cfi);
		dev_err(smmu->dev,
			"Client info: BID=0x%lx, PID=0x%lx, MID=0x%lx\n",
			FIELD_GET(ARM_SMMU_CB_FSYNR1_BID, fsynr1),
			FIELD_GET(ARM_SMMU_CB_FSYNR1_PID, fsynr1),
			FIELD_GET(ARM_SMMU_CB_FSYNR1_MID, fsynr1));
		dev_err(smmu->dev, "soft iova-to-phys=%pa\n", &phys_soft);
	}

	/*
	 * If the client returns -EBUSY, do not clear FSR and do not RESUME
	 * if stalled. This is required to keep the IOMMU client stalled on
	 * the outstanding fault. This gives the client a chance to take any
	 * debug action and then terminate the stalled transaction.
	 * So, the sequence in case of stall on fault should be:
	 * 1) Do not clear FSR or write to RESUME here
	 * 2) Client takes any debug action
	 * 3) Client terminates the stalled transaction and resumes the IOMMU
	 * 4) Client clears FSR. The FSR should only be cleared after 3) and
	 *    not before so that the fault remains outstanding. This ensures
	 *    SCTLR.HUPCF has the desired effect if subsequent transactions also
	 *    need to be terminated.
	 */
	if (ret != -EBUSY) {
		/* Clear the faulting FSR */
		arm_smmu_cb_write(smmu, idx, ARM_SMMU_CB_FSR, cfi.fsr);

		/*
		 * Barrier required to ensure that the FSR is cleared
		 * before resuming SMMU operation
		 */
		wmb();

		/* Terminate any stalled transactions */
		if (cfi.fsr & ARM_SMMU_CB_FSR_SS)
			arm_smmu_cb_write(smmu, idx, ARM_SMMU_CB_RESUME,
					  ARM_SMMU_RESUME_TERMINATE);
	}

	arm_smmu_power_off(smmu);

	return IRQ_HANDLED;
}

static irqreturn_t qsmmuv500_global_fault(int irq, void *dev)
{
	struct arm_smmu_device *smmu = dev;
	irqreturn_t ret;

	if (arm_smmu_power_on(smmu))
		return IRQ_NONE;

	ret = arm_smmu_global_fault(irq, dev);
	arm_smmu_power_off(smmu);

	return ret;
}

/* ---------------------------------- Probe --------------------------------- */

static int qsmmuv500_def_domain_type(struct device *dev)
{
	struct device_node *np = qsmmuv500_get_of_node(dev);
	int type = IOMMU_DOMAIN_DMA;
	const char *str;

	/*
	 * "disabled" means that the driver attaches a domain of its own. No
	 * context bank must be wasted for the time until then.
	 */
	if (!of_property_read_string(np, "qcom,iommu-dma", &str) &&
	    (!strcmp(str, "bypass") || !strcmp(str, "disabled")))
		type = IOMMU_DOMAIN_IDENTITY;

	of_node_put(np);
	return type;
}

struct lookup_iommu_group_data {
	struct device_node *np;
	struct iommu_group *group;
};

/* This isn't a "fast lookup" since its N^2, but probably good enough */
static int __bus_lookup_iommu_group(struct device *dev, void *priv)
{
	struct lookup_iommu_group_data *data = priv;
	struct iommu_group *group;
	struct device_node *np;

	group = iommu_group_get(dev);
	if (!group)
		return 0;

	np = of_parse_phandle(dev->of_node, "qcom,iommu-group", 0);
	of_node_put(np);
	if (np != data->np) {
		iommu_group_put(group);
		return 0;
	}

	data->group = group;
	return 1;
}

static struct iommu_group *qsmmuv500_device_group(struct device *dev)
{
	struct lookup_iommu_group_data data = {};

	data.np = of_parse_phandle(dev->of_node, "qcom,iommu-group", 0);
	if (!data.np)
		return NULL;

	if (!bus_for_each_dev(&platform_bus_type, NULL, &data,
			      __bus_lookup_iommu_group) && IS_ENABLED(CONFIG_PCI))
		bus_for_each_dev(&pci_bus_type, NULL, &data,
				 __bus_lookup_iommu_group);
	of_node_put(data.np);

	return data.group ? : generic_device_group(dev);
}

static void qsmmuv500_write_s2cr(struct arm_smmu_device *smmu, int idx)
{
	struct arm_smmu_s2cr *s2cr = smmu->s2crs + idx;
	struct qsmmuv500 *qsmmu = to_qsmmuv500(smmu);
	u32 cbndx = s2cr->cbndx;
	u32 type = s2cr->type;

	if (qsmmu->bypass_quirk) {
		if (type == S2CR_TYPE_BYPASS) {
			/*
			 * Firmware with quirky S2CR handling will substitute
			 * BYPASS writes with FAULT, so point the stream to the
			 * reserved context bank and ask for translation on the
			 * stream
			 */
			type = S2CR_TYPE_TRANS;
			cbndx = qsmmu->bypass_cbndx;
		} else if (type == S2CR_TYPE_FAULT) {
			/*
			 * Firmware with quirky S2CR handling will ignore FAULT
			 * writes, so trick it to write FAULT by asking for a
			 * BYPASS.
			 */
			type = S2CR_TYPE_BYPASS;
			cbndx = 0xff;
		}
	}

	arm_smmu_gr0_write(smmu, ARM_SMMU_GR0_S2CR(idx),
			   FIELD_PREP(ARM_SMMU_S2CR_TYPE, type) |
			   FIELD_PREP(ARM_SMMU_S2CR_CBNDX, cbndx) |
			   FIELD_PREP(ARM_SMMU_S2CR_PRIVCFG, s2cr->privcfg) |
			   FIELD_PREP(ARM_SMMU_S2CR_SHCFG, S2CR_SHCFG_NSH));
}

/* Keep the streams that the firmware has set up, e.g. for the boot logo */
static void qsmmuv500_handoff_cbs(struct arm_smmu_device *smmu)
{
	u32 i, smr, s2cr;

	for (i = 0; i < smmu->num_mapping_groups; i++) {
		smr = arm_smmu_gr0_read(smmu, ARM_SMMU_GR0_SMR(i));
		if (!(smr & ARM_SMMU_SMR_VALID))
			continue;

		s2cr = arm_smmu_gr0_read(smmu, ARM_SMMU_GR0_S2CR(i));
		if (FIELD_GET(ARM_SMMU_S2CR_TYPE, s2cr) != S2CR_TYPE_TRANS)
			continue;

		smmu->smrs[i].mask = FIELD_GET(ARM_SMMU_SMR_MASK,
					       smr & ~ARM_SMMU_SMR_VALID);
		smmu->smrs[i].id = FIELD_GET(ARM_SMMU_SMR_ID, smr);
		smmu->smrs[i].valid = true;

		smmu->s2crs[i].count = 1;
		smmu->s2crs[i].type = S2CR_TYPE_TRANS;
		smmu->s2crs[i].privcfg = FIELD_GET(ARM_SMMU_S2CR_PRIVCFG, s2cr);
		smmu->s2crs[i].cbndx = FIELD_GET(ARM_SMMU_S2CR_CBNDX, s2cr);
		smmu->s2crs[i].cb_handoff = true;
		if (smmu->s2crs[i].cbndx < smmu->num_context_banks)
			set_bit(smmu->s2crs[i].cbndx, smmu->context_map);

		dev_info(smmu->dev, "\thandoff smr: 0x%x s2cr: 0x%x cb: %u\n",
			 smr, s2cr, smmu->s2crs[i].cbndx);
	}
}

/*
 * With some firmware versions writes to S2CR of type FAULT are
 * ignored, and writing BYPASS will end up written as FAULT in the
 * register. Perform a write to S2CR to detect if this is the case and
 * if so reserve a context bank to emulate bypass streams.
 */
static int qsmmuv500_detect_bypass_quirk(struct arm_smmu_device *smmu)
{
	struct qsmmuv500 *qsmmu = to_qsmmuv500(smmu);
	u32 reg;
	int i, cb;

	/* The registers above 128 are not reliable with such a firmware */
	i = min(smmu->num_mapping_groups, 128U);
	while (--i >= 0) {
		if (!(arm_smmu_gr0_read(smmu, ARM_SMMU_GR0_SMR(i)) &
		      ARM_SMMU_SMR_VALID))
			break;
	}
	if (i < 0)
		return 0;

	reg = FIELD_PREP(ARM_SMMU_S2CR_TYPE, S2CR_TYPE_BYPASS) |
	      FIELD_PREP(ARM_SMMU_S2CR_CBNDX, 0xff) |
	      FIELD_PREP(ARM_SMMU_S2CR_PRIVCFG, S2CR_PRIVCFG_DEFAULT);
	arm_smmu_gr0_write(smmu, ARM_SMMU_GR0_S2CR(i), reg);
	reg = arm_smmu_gr0_read(smmu, ARM_SMMU_GR0_S2CR(i));
	if (FIELD_GET(ARM_SMMU_S2CR_TYPE, reg) == S2CR_TYPE_BYPASS)
		return 0;

	for (cb = smmu->num_context_banks - 1; cb >= 0; cb--)
		if (!test_and_set_bit(cb, smmu->context_map))
			break;
	if (cb < (int)smmu->num_s2_context_banks)
		return -ENOSPC;

	qsmmu->bypass_quirk = true;
	qsmmu->bypass_cbndx = cb;
	dev_notice(smmu->dev, "\tcontext bank %d for bypass\n", cb);

	arm_smmu_gr1_write(smmu, ARM_SMMU_GR1_CBA2R(cb), ARM_SMMU_CBA2R_VA64);
	arm_smmu_gr1_write(smmu, ARM_SMMU_GR1_CBAR(cb),
			   FIELD_PREP(ARM_SMMU_CBAR_TYPE,
				      CBAR_TYPE_S1_TRANS_S2_BYPASS) |
			   FIELD_PREP(ARM_SMMU_CBAR_S1_BPSHCFG,
				      ARM_SMMU_CBAR_S1_BPSHCFG_NSH) |
			   FIELD_PREP(ARM_SMMU_CBAR_S1_MEMATTR,
				      ARM_SMMU_CBAR_S1_MEMATTR_WB));
	arm_smmu_cb_write(smmu, cb, ARM_SMMU_CB_SCTLR,
			  FIELD_PREP(ARM_SMMU_SCTLR_SHCFG,
				     ARM_SMMU_SCTLR_SHCFG_NSH) |
			  ARM_SMMU_SCTLR_CFRE | ARM_SMMU_SCTLR_AFE |
			  ARM_SMMU_SCTLR_TRE);

	if (smmu->num_mapping_groups > 128) {
		dev_notice(smmu->dev, "\tLimiting the stream matching groups to 128\n");
		smmu->num_mapping_groups = 128;
	}

	return 0;
}

static int qsmmuv500_cfg_probe(struct arm_smmu_device *smmu)
{
	u32 val;

	val = arm_smmu_gr0_read(smmu, ARM_SMMU_GR0_sACR);
	val &= ~ARM_MMU500_ACR_CACHE_LOCK;
	arm_smmu_gr0_write(smmu, ARM_SMMU_GR0_sACR, val);
	val = arm_smmu_gr0_read(smmu, ARM_SMMU_GR0_sACR);
	/*
	 * Modifiying the nonsecure copy of the sACR register is only
	 * allowed if permission is given in the secure sACR register.
	 * Attempt to detect if we were able to update the value.
	 */
	WARN_ON(val & ARM_MMU500_ACR_CACHE_LOCK);

	/* The address translation registers need a TBU halt, walk in software */
	smmu->features &= ~ARM_SMMU_FEAT_TRANS_OPS;

	if (smmu->options & ARM_SMMU_OPT_3LVL_TABLES)
		smmu->va_size = min(smmu->va_size, 39UL);

	qsmmuv500_handoff_cbs(smmu);
	return qsmmuv500_detect_bypass_quirk(smmu);
}

static const struct arm_smmu_impl qsmmuv500_impl = {
	.cfg_probe			= qsmmuv500_cfg_probe,
	.init_context			= qsmmuv500_init_context,
	.init_context_bank		= qsmmuv500_init_context_bank,
	.free_context			= qsmmuv500_free_context,
	.alloc_context_bank		= qsmmuv500_alloc_context_bank,
	.def_domain_type		= qsmmuv500_def_domain_type,
	.device_group			= qsmmuv500_device_group,
	.global_fault			= qsmmuv500_global_fault,
	.context_fault			= qsmmuv500_context_fault,
	.context_fault_needs_threaded_irq = true,
	.write_s2cr			= qsmmuv500_write_s2cr,
	.write_sctlr			= qsmmuv500_write_sctlr,
};

static int qsmmuv500_read_actlr_tbl(struct qsmmuv500 *qsmmu)
{
	struct device *dev = qsmmu->smmu.dev;
	int i, len;

	/* <stream id, mask, actlr> */
	len = of_property_count_elems_of_size(dev->of_node, "qcom,actlr",
					      sizeof(u32) * 3);
	if (len <= 0)
		return 0;

	qsmmu->actlrs = devm_kcalloc(dev, len, sizeof(*qsmmu->actlrs), GFP_KERNEL);
	if (!qsmmu->actlrs)
		return -ENOMEM;

	for (i = 0; i < len; i++) {
		u32 val[3];

		of_property_read_u32_index(dev->of_node, "qcom,actlr", i * 3,
					   &val[0]);
		of_property_read_u32_index(dev->of_node, "qcom,actlr", i * 3 + 1,
					   &val[1]);
		of_property_read_u32_index(dev->of_node, "qcom,actlr", i * 3 + 2,
					   &val[2]);
		qsmmu->actlrs[i].id = val[0];
		qsmmu->actlrs[i].mask = val[1];
		qsmmu->actlrs[i].actlr = val[2];
	}

	qsmmu->actlr_tbl_size = len;
	return 0;
}

struct arm_smmu_device *qsmmuv500_impl_init(struct arm_smmu_device *smmu)
{
	struct device_node *np = smmu->dev->of_node;
	struct qsmmuv500 *qsmmu;
	int ret;

	qsmmu = devm_krealloc(smmu->dev, smmu, sizeof(*qsmmu), GFP_KERNEL);
	if (!qsmmu)
		return ERR_PTR(-ENOMEM);

	memset_after(qsmmu, 0, smmu);
	smmu = &qsmmu->smmu;
	smmu->impl = &qsmmuv500_impl;
	ida_init(&qsmmu->asid_ida);

	if (of_property_read_bool(np, "qcom,skip-init"))
		smmu->options |= ARM_SMMU_OPT_SKIP_INIT;
	if (of_property_read_bool(np, "qcom,use-3-lvl-tables"))
		smmu->options |= ARM_SMMU_OPT_3LVL_TABLES;
	if (of_property_read_bool(np, "qcom,split-tables"))
		smmu->options |= ARM_SMMU_OPT_SPLIT_TABLES;

	ret = qsmmuv500_read_actlr_tbl(qsmmu);
	if (ret)
		return ERR_PTR(ret);

	ret = arm_smmu_init_power_resources(smmu);
	if (ret)
		return ERR_PTR(ret);

	return smmu;
}
