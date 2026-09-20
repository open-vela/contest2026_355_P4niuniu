/****************************************************************************
 * boards/risc-v/esp32p4/esp32p4-function-ev-board/src/esp32p4_lcd_ek79007.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * EK79007 1024x600 MIPI-DSI panel for the ESP32-P4 Function EV Board.
 * Vendor init sequence taken from Espressif's esp-iot-solution
 * esp_lcd_ek79007 driver (vendor_specific_init_default).
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdint.h>
#include <syslog.h>

#include <nuttx/arch.h>
#include <nuttx/video/mipi_display.h>
#include <nuttx/video/mipi_dsi.h>

#include <arch/board/board.h>

#include <arch/board/esp32p4_lcd_ek79007.h>

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define EK79007_NAME            "ek79007"

/* EK79007 has no ID read-back; keep the sleep-out delay only */

#define EK79007_SLEEP_OUT_MS    120

/****************************************************************************
 * Private Data
 ****************************************************************************/

/* Vendor initialization table as a flat byte stream: DCS command, payload
 * length, payload.  From esp-iot-solution esp_lcd_ek79007
 * (vendor_specific_init_default).  Sleep-out (0x11) is issued by the
 * display glue so the 120 ms delay overlaps with the framebuffer fill.
 */

static const uint8_t g_ek79007_init[] =
{
  0xb2, 1, 0x10,
  0x80, 1, 0x8b,
  0x81, 1, 0x78,
  0x82, 1, 0x84,
  0x83, 1, 0x88,
  0x84, 1, 0xa8,
  0x85, 1, 0xe3,
  0x86, 1, 0x88,
};

/****************************************************************************
 * Private Functions
 ****************************************************************************/

/****************************************************************************
 * Name: ek79007_send_init
 ****************************************************************************/

static int ek79007_send_init(FAR struct mipi_dsi_device *device)
{
  size_t i = 0;
  uint8_t cmd;
  uint8_t len;
  ssize_t n;

  while (i + 1 < sizeof(g_ek79007_init))
    {
      cmd = g_ek79007_init[i];
      len = g_ek79007_init[i + 1];
      i += 2;

      n = mipi_dsi_dcs_write(device, cmd,
                             len > 0 ? (FAR uint8_t *)&g_ek79007_init[i]
                                     : NULL, len);
      syslog(LOG_INFO, "ek7: cmd=%02x n=%d\n", cmd, (int)n);
      if (n < 0)
        {
          syslog(LOG_ERR, "ek7: cmd %02x FAILED %d\n", cmd, (int)n);
          return (int)n;
        }

      i += len;
    }

  return OK;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: ek79007_initialize
 *
 * Description:
 *   Register the EK79007 as a mipi_dsi_device, attach it to the Espressif
 *   host and send the vendor DCS initialization table.  Does not start
   * video.
 *
 * Input Parameters:
 *   host - Registered MIPI-DSI host (esp_mipi_dsi_host_get())
 *
 * Returned Value:
 *   Pointer to the registered device on success; NULL on failure.
 *
 ****************************************************************************/

FAR struct mipi_dsi_device *ek79007_initialize(
      FAR struct mipi_dsi_host *host)
{
  FAR struct mipi_dsi_device *device;
  int ret;

  if (host == NULL)
    {
      return NULL;
    }

  device = mipi_dsi_device_register(host, EK79007_NAME, 0);
  if (device == NULL)
    {
      syslog(LOG_ERR, "ERROR: mipi_dsi_device_register failed\n");
      return NULL;
    }

  device->lanes      = 2;
  device->format     = MIPI_DSI_FMT_RGB565;
  device->mode_flags = MIPI_DSI_MODE_VIDEO | MIPI_DSI_MODE_VIDEO_BURST |
                       MIPI_DSI_MODE_LPM;
  device->hs_rate    = 1000 * 1000000UL;
  device->lp_rate    = 0;

  ret = mipi_dsi_attach(device);
  if (ret < 0)
    {
      syslog(LOG_ERR, "ERROR: mipi_dsi_attach failed: %d\n", ret);
      return NULL;
    }

  ret = ek79007_send_init(device);
  if (ret < 0)
    {
      syslog(LOG_ERR, "ERROR: EK79007 DCS init failed\n");
      return NULL;
    }

  return device;
}

/****************************************************************************
 * Name: ek79007_rewake
 *
 * Description:
 *   Re-send the vendor DCS initialization table on an already registered
 *   device (deferred cold-boot self-heal; see esp32p4_display.c).
 *
 ****************************************************************************/

int ek79007_rewake(FAR struct mipi_dsi_device *device)
{
  if (device == NULL)
    {
      return -EINVAL;
    }

  return ek79007_send_init(device);
}
