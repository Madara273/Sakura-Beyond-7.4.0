/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef _CAM_GPIO_H_
#define _CAM_GPIO_H_

#include <linux/gpio.h>

/* The GPIO table entry that Linux had until 6.14 */
struct gpio {
	unsigned int	gpio;
	unsigned long	flags;
	const char	*label;
};

static inline void gpio_free_array(const struct gpio *array, size_t num)
{
	while (num--)
		gpio_free(array[num].gpio);
}

#endif /* _CAM_GPIO_H_ */
