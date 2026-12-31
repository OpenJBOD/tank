/*
 * Follow USB: switch ATX power with the USB supply of the host.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef USB_FOLLOW_H
#define USB_FOLLOW_H

/**
 * @brief Set up the USB sense pin, and its interrupt if follow_usb is enabled
 *
 * @return 0 on success, negative error code on failure
 */
int usb_follow_init(void);

#endif /* USB_FOLLOW_H */
