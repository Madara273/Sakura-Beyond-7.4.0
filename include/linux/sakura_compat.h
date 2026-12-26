/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Helpers that Linux 7.3 no longer has and the Lahaina vendor drivers still
 * use. Include it only in the drivers that need one of them.
 */
#ifndef _LINUX_SAKURA_COMPAT_H
#define _LINUX_SAKURA_COMPAT_H

#include <linux/device.h>
#include <linux/gpio.h>
#include <linux/gpio/machine.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/string.h>

/*
 * Copy up to n bytes and pad with zeroes. There is no terminator when src
 * fills dst, the callers count on that.
 */
static inline char *sakura_strncpy(char *dst, const char *src, size_t n)
{
	size_t len = strnlen(src, n);

	memcpy(dst, src, len);
	memset(dst + len, 0, n - len);
	return dst;
}

#undef strncpy
#define strncpy(dst, src, n)	sakura_strncpy(dst, src, n)

static inline void sakura_gpio_free(void *gpio)
{
	gpio_free((unsigned long)gpio);
}

/* Request a GPIO and leave its direction alone */
static inline int devm_gpio_request(struct device *dev, unsigned int gpio,
				    const char *label)
{
	int ret = gpio_request(gpio, label);

	if (ret)
		return ret;

	return devm_add_action_or_reset(dev, sakura_gpio_free,
					(void *)(unsigned long)gpio);
}

static inline void devm_gpio_free(struct device *dev, unsigned int gpio)
{
	devm_release_action(dev, sakura_gpio_free, (void *)(unsigned long)gpio);
}

/* The second cell of a two-cell GPIO specifier, as the device tree has it */
static inline int of_get_named_gpio_flags(const struct device_node *np,
					  const char *name, int index,
					  u32 *flags)
{
	struct of_phandle_args args;
	int gpio = of_get_named_gpio(np, name, index);

	if (flags) {
		*flags = 0;
		if (!of_parse_phandle_with_args(np, name, "#gpio-cells", index,
						&args)) {
			if (args.args_count > 1)
				*flags = args.args[1];
			of_node_put(args.np);
		}
	}

	return gpio;
}

#endif /* _LINUX_SAKURA_COMPAT_H */
