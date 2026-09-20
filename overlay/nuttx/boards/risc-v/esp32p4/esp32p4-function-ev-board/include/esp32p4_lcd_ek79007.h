/****************************************************************************
 * boards/risc-v/esp32p4/esp32p4-function-ev-board/include/esp32p4_lcd_ek79007.h
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * EK79007 1024x600 MIPI-DSI panel for the ESP32-P4 Function EV Board.
 ****************************************************************************/

#ifndef __BOARDS_RISCV_ESP32P4_ESP32P4_FUNCTION_EV_BOARD_INCLUDE_EK79007_H
#define __BOARDS_RISCV_ESP32P4_ESP32P4_FUNCTION_EV_BOARD_INCLUDE_EK79007_H

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <nuttx/video/mipi_dsi.h>

/****************************************************************************
 * Public Function Prototypes
 ****************************************************************************/

#if defined(__cplusplus)
EXTERN "C"
{
#define EXTERN extern
#endif

/****************************************************************************
 * Name: ek79007_initialize
 *
 * Description:
 *   Register the EK79007 panel as a mipi_dsi_device on the given host and
 *   send the vendor DCS initialization table.  Does not start video.
 *
 * Input Parameters:
 *   host - Registered MIPI-DSI host (esp_mipi_dsi_host_get())
 *
 * Returned Value:
 *   Pointer to the registered device on success; NULL on failure.
 *
 ****************************************************************************/

FAR struct mipi_dsi_device *ek79007_initialize(
      FAR struct mipi_dsi_host *host);

/****************************************************************************
 * Name: ek79007_rewake
 *
 * Description:
 *   Re-send the vendor DCS initialization table on an ALREADY REGISTERED
 *   panel device (after pulsing its reset line externally).  Used by the
 *   deferred cold-boot self-heal; does not create a second device.
 *
 * Input Parameters:
 *   device - Panel device returned by ek79007_initialize()
 *
 * Returned Value: Zero (OK) on success; a negated errno value on failure.
 *
 ****************************************************************************/

int ek79007_rewake(FAR struct mipi_dsi_device *device);

#undef EXTERN
#if defined(__cplusplus)
}
#endif

#endif /* __BOARDS_RISCV_ESP32P4_ESP32P4_FUNCTION_EV_BOARD_INCLUDE_EK79007_H */
