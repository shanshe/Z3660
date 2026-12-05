/*
 * rtg_services_fw.h - Firmware services table registration.
 *
 * Declares the function that registers the firmware's rtg_services_t table
 * in the library (rtg_services_fw.c). The firmware init calls it so the
 * portable dispatcher (rtg_reg_dispatch.c) has the real callbacks.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef RTG_SERVICES_FW_H_
#define RTG_SERVICES_FW_H_

void rtg_services_fw_register(void);

#endif /* RTG_SERVICES_FW_H_ */
