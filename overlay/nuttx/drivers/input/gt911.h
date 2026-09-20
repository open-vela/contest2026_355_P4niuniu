/****************************************************************************
 * drivers/input/gt911.h
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Goodix GT911 capacitive touch panel controller register definitions.
 * All registers are addressed with a 16-bit big-endian offset.
 *
 ****************************************************************************/

#ifndef __DRIVERS_INPUT_GT911_H
#define __DRIVERS_INPUT_GT911_H

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define GT911_MAX_TOUCHES                 (5)
#define GT911_TOUCH_DATA_LEN              (1 + 8 * GT911_MAX_TOUCHES)

/* Configuration area.  All multi-byte config values are little-endian. */

#define GT911_CFG_START                   0x8047  /* Config version */
#define GT911_CFG_XOUT_MAX_L              0x8048  /* X output max, LSB */
#define GT911_CFG_XOUT_MAX_H              0x8049  /* X output max, MSB */
#define GT911_CFG_YOUT_MAX_L              0x804A  /* Y output max, LSB */
#define GT911_CFG_YOUT_MAX_H              0x804B  /* Y output max, MSB */

/* Product ID: 4 ASCII bytes "911\0" at 0x8140 */

#define GT911_PRODUCT_ID_REG              0x8140

/* Coordinate / status block */

#define GT911_COORD_STATUS_REG            0x814e  /* Buffer status + points */
#define GT911_COORD_DATA_REG              0x814f  /* First touch point */

#define GT911_STATUS_BUF_VALID            (1 << 7)
#define GT911_STATUS_POINTS_MASK          (0x0f)

/* Per-point layout at 0x814f + 8*n */

#define GT911_POINT_TRACK_ID_OFF          0
#define GT911_POINT_X_L_OFF               1
#define GT911_POINT_X_H_OFF               2
#define GT911_POINT_Y_L_OFF               3
#define GT911_POINT_Y_H_OFF               4
#define GT911_POINT_SIZE_L_OFF            5
#define GT911_POINT_SIZE_H_OFF            6

/* Config flags read back from 0x8056 (module switch 2): bit meanings used
 * when normalising coordinates to the panel orientation.  We keep the
 * panel's own configuration and only report what the controller reports.
 */

#define GT911_MODSW_REG                   0x8056
#define GT911_MODSW_INT_MODE              (1 << 0)

#define GT911_ADDR1                       0x5d    /* INT floating / low */
#define GT911_ADDR2                       0x14    /* INT tied high */

#endif /* __DRIVERS_INPUT_GT911_H */
