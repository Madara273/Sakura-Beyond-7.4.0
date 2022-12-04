/* SPDX-License-Identifier: GPL-2.0-only */
/* Bus access and entry points shared by the LC898124 and LC898128 code */
#ifndef _ONSEMI_OIS_IO_H_
#define _ONSEMI_OIS_IO_H_

#include <linux/types.h>

int RamWrite32A(uint32_t addr, uint32_t data);
int RamRead32A(uint32_t addr, uint32_t *data);
void CntRd(uint32_t addr, void *data, uint16_t size);
void CntWrt(void *register_data, uint16_t size);
void WitTim(uint16_t time);

uint8_t FlashDownload128(uint8_t ModuleVendor, uint8_t ActVer,
			 uint8_t MasterSlave, uint8_t FWType);

#endif /* _ONSEMI_OIS_IO_H_ */
