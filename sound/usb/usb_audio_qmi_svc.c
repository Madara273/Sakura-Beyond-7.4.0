// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2016-2020, The Linux Foundation. All rights reserved.
 *
 * Platform device of the USB audio offload to the audio DSP. It owns the
 * SMMU domain of the DSP and tells the offload driver in sound/usb/qcom
 * which stream id and which xHCI interrupter the DSP uses.
 *
 * The sound card of the audio techpack has no USB backend component, so the
 * port that the offload driver looks up is registered here.
 */

#include <linux/auxiliary_bus.h>
#include <linux/iommu.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/slab.h>

#include <sound/q6usboffload.h>
#include <sound/soc.h>
#include <sound/soc-usb.h>

struct uaudio_qmi_dev {
	struct q6usb_offload offload;
	struct auxiliary_device auxdev;
	struct snd_soc_component component;
	struct snd_soc_usb *port;
};

static void uaudio_qmi_aux_release(struct device *dev)
{
	/* the memory belongs to the platform device */
}

static int uaudio_qmi_plat_probe(struct platform_device *pdev)
{
	struct device_node *node = pdev->dev.of_node;
	struct uaudio_qmi_dev *uaudio;
	u32 sid, intr_num;
	int ret;

	uaudio = devm_kzalloc(&pdev->dev, sizeof(*uaudio), GFP_KERNEL);
	if (!uaudio)
		return -ENOMEM;

	ret = of_property_read_u32(node, "qcom,usb-audio-stream-id", &sid);
	if (ret)
		return dev_err_probe(&pdev->dev, ret, "failed to read sid\n");

	ret = of_property_read_u32(node, "qcom,usb-audio-intr-num", &intr_num);
	if (ret)
		return dev_err_probe(&pdev->dev, ret,
				     "failed to read intr num\n");

	uaudio->offload.dev = &pdev->dev;
	uaudio->offload.sid = sid;
	uaudio->offload.intr_num = intr_num;

	uaudio->offload.domain = iommu_paging_domain_alloc(&pdev->dev);
	if (IS_ERR(uaudio->offload.domain))
		return dev_err_probe(&pdev->dev,
				     PTR_ERR(uaudio->offload.domain),
				     "failed to allocate iommu domain\n");

	/* attach to external processor iommu */
	ret = iommu_attach_device(uaudio->offload.domain, &pdev->dev);
	if (ret) {
		dev_err(&pdev->dev, "failed to attach device ret = %d\n", ret);
		goto free_domain;
	}

	/* The port must exist before the offload driver looks for it */
	uaudio->component.dev = &pdev->dev;
	uaudio->port = snd_soc_usb_allocate_port(&uaudio->component,
						 &uaudio->offload);
	if (IS_ERR(uaudio->port)) {
		ret = PTR_ERR(uaudio->port);
		goto detach;
	}
	snd_soc_usb_add_port(uaudio->port);

	uaudio->auxdev.name = "qc-usb-audio-offload";
	uaudio->auxdev.dev.parent = &pdev->dev;
	uaudio->auxdev.dev.release = uaudio_qmi_aux_release;
	ret = auxiliary_device_init(&uaudio->auxdev);
	if (ret)
		goto free_port;

	/* "q6usb" is the prefix that the offload driver matches */
	ret = __auxiliary_device_add(&uaudio->auxdev, "q6usb");
	if (ret) {
		auxiliary_device_uninit(&uaudio->auxdev);
		goto free_port;
	}

	platform_set_drvdata(pdev, uaudio);
	return 0;

free_port:
	snd_soc_usb_free_port(uaudio->port);
detach:
	iommu_detach_device(uaudio->offload.domain, &pdev->dev);
free_domain:
	iommu_domain_free(uaudio->offload.domain);
	return ret;
}

static void uaudio_qmi_plat_remove(struct platform_device *pdev)
{
	struct uaudio_qmi_dev *uaudio = platform_get_drvdata(pdev);

	auxiliary_device_delete(&uaudio->auxdev);
	auxiliary_device_uninit(&uaudio->auxdev);
	snd_soc_usb_free_port(uaudio->port);
	iommu_detach_device(uaudio->offload.domain, &pdev->dev);
	iommu_domain_free(uaudio->offload.domain);
}

static const struct of_device_id of_uaudio_match[] = {
	{ .compatible = "qcom,usb-audio-qmi-dev" },
	{ },
};
MODULE_DEVICE_TABLE(of, of_uaudio_match);

static struct platform_driver uaudio_qmi_driver = {
	.probe		= uaudio_qmi_plat_probe,
	.remove		= uaudio_qmi_plat_remove,
	.driver		= {
		.name	= "uaudio-qmi",
		.of_match_table	= of_uaudio_match,
	},
};
module_platform_driver(uaudio_qmi_driver);

MODULE_DESCRIPTION("USB AUDIO QMI Service Driver");
MODULE_LICENSE("GPL v2");
