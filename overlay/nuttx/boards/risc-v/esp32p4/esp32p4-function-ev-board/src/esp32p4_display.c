/****************************************************************************
 * boards/risc-v/esp32p4/esp32p4-function-ev-board/src/esp32p4_display.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * ESP32-P4 Function EV Board MIPI-DSI display / framebuffer glue.
 * Panel: EK79007 1024x600 RGB565 (BSP timings from Espressif
 * EK79007_1024_600_PANEL_60HZ_CONFIG).
 *
 * Sequence:
 *   1. Power VDD_MIPI_DPHY (on-chip LDO channel 3 @ 2500 mV)
 *   2. Register MIPI-DSI host (esp_mipi_dsi_initialize)
 *   3. Allocate RGB565 framebuffer (PSRAM via user heap)
 *   4. configure_dpi -> panel DCS init -> sleep-out
 *   5. bind FB -> video_start -> display_on -> backlight
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <errno.h>
#include <debug.h>
#include <string.h>
#include <syslog.h>

#include <nuttx/arch.h>
#include <nuttx/compiler.h>
#include <nuttx/kmalloc.h>
#include <nuttx/mutex.h>
#include <nuttx/wdog.h>
#include <nuttx/wqueue.h>
#include <nuttx/video/fb.h>
#include <nuttx/video/mipi_display.h>
#include <nuttx/video/mipi_dsi.h>

#include <arch/board/board.h>

#include "espressif/esp_mipi_dsi.h"
#include "espressif/esp_ldo.h"
#include "espressif/esp_gpio.h"
#include <arch/board/esp32p4_lcd_ek79007.h>

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* LCD control pins on the ESP32-P4 Function EV Board */

#define FUNCDEV_LCD_RST_GPIO      27
#define FUNCDEV_LCD_BL_GPIO       26

/* MIPI-DSI / panel geometry (EK79007 1024x600 @ 60 Hz) */

#define FUNCDEV_DSI_LANES         2
#define FUNCDEV_DSI_LANE_MBPS     1000
#define FUNCDEV_DPI_H_RES         1024
#define FUNCDEV_DPI_V_RES         600
#define FUNCDEV_DPI_HSW           10
#define FUNCDEV_DPI_HBP           160
#define FUNCDEV_DPI_HFP           160
#define FUNCDEV_DPI_VSW           1
#define FUNCDEV_DPI_VBP           23
#define FUNCDEV_DPI_VFP           12
#define FUNCDEV_DPI_CLOCK_MHZ     52

#define FUNCDEV_FB_BPP            16
#define FUNCDEV_FB_STRIDE         (FUNCDEV_DPI_H_RES * (FUNCDEV_FB_BPP / 8))
#define FUNCDEV_FB_SIZE           (FUNCDEV_FB_STRIDE * FUNCDEV_DPI_V_RES)

#define FUNCDEV_FB_TEST_COLOR     0xf800

#define FUNCDEV_LDO_DPHY_CHAN     3
#define FUNCDEV_LDO_DPHY_MV       2500

/****************************************************************************
 * Private Function Prototypes
 ****************************************************************************/

static int funcdev_getvideoinfo(FAR struct fb_vtable_s *vtable,
                                FAR struct fb_videoinfo_s *vinfo);
static int funcdev_getplaneinfo(FAR struct fb_vtable_s *vtable, int planeno,
                                FAR struct fb_planeinfo_s *pinfo);
#ifdef CONFIG_FB_UPDATE
static int funcdev_updatearea(FAR struct fb_vtable_s *vtable,
                              FAR const struct fb_area_s *area);
#endif

/****************************************************************************
 * Private Data
 ****************************************************************************/

static struct fb_vtable_s g_funcdev_vtable =
{
  .getvideoinfo = funcdev_getvideoinfo,
  .getplaneinfo = funcdev_getplaneinfo,
#ifdef CONFIG_FB_UPDATE
  .updatearea   = funcdev_updatearea,
#endif
};

static struct fb_videoinfo_s g_funcdev_video =
{
  .fmt     = FB_FMT_RGB16_565,
  .xres    = FUNCDEV_DPI_H_RES,
  .yres    = FUNCDEV_DPI_V_RES,
  .nplanes = 1,
};

static struct fb_planeinfo_s g_funcdev_plane =
{
  .fbmem   = NULL,
  .fblen   = FUNCDEV_FB_SIZE,
  .stride  = FUNCDEV_FB_STRIDE,
  .display = 0,
  .bpp     = FUNCDEV_FB_BPP,
  .xres_virtual = FUNCDEV_DPI_H_RES,
  .yoffset = 0,
};

static FAR uint16_t *g_funcdev_fb;
static bool g_funcdev_fb_ready;
static struct mipi_dsi_device *g_funcdev_panel;

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static int funcdev_getvideoinfo(FAR struct fb_vtable_s *vtable,
                                FAR struct fb_videoinfo_s *vinfo)
{
  DEBUGASSERT(vtable != NULL && vtable == &g_funcdev_vtable && vinfo != NULL);
  memcpy(vinfo, &g_funcdev_video, sizeof(*vinfo));
  return OK;
}

static int funcdev_getplaneinfo(FAR struct fb_vtable_s *vtable, int planeno,
                                FAR struct fb_planeinfo_s *pinfo)
{
  DEBUGASSERT(vtable != NULL && vtable == &g_funcdev_vtable && pinfo != NULL);

  if (planeno != 0 || g_funcdev_plane.fbmem == NULL)
    {
      return -EINVAL;
    }

  memcpy(pinfo, &g_funcdev_plane, sizeof(*pinfo));
  return OK;
}

#ifdef CONFIG_FB_UPDATE
static int funcdev_updatearea(FAR struct fb_vtable_s *vtable,
                              FAR const struct fb_area_s *area)
{
  size_t offset;
  size_t len;
  int ret;

  DEBUGASSERT(vtable != NULL && vtable == &g_funcdev_vtable);

  if (g_funcdev_fb == NULL)
    {
      return -EAGAIN;
    }

  if (area == NULL)
    {
      int r;

      return esp_mipi_dsi_flush_framebuffer(g_funcdev_fb, FUNCDEV_FB_SIZE);
    }

  if (area->y >= FUNCDEV_DPI_V_RES || area->x >= FUNCDEV_DPI_H_RES)
    {
      return OK;
    }

  offset = (size_t)area->y * FUNCDEV_FB_STRIDE +
           (size_t)area->x * (FUNCDEV_FB_BPP / 8);
  len = (size_t)area->h * FUNCDEV_FB_STRIDE;
  if (offset + len > FUNCDEV_FB_SIZE)
    {
      len = FUNCDEV_FB_SIZE - offset;
    }

  return esp_mipi_dsi_flush_framebuffer((FAR uint8_t *)g_funcdev_fb + offset,
                                        len);
}
#endif /* CONFIG_FB_UPDATE */

static int funcdev_fb_fill(uint16_t color)
{
  size_t i;
  size_t npix = (size_t)FUNCDEV_DPI_H_RES * FUNCDEV_DPI_V_RES;
  int ret;

  if (g_funcdev_fb == NULL)
    {
      return -EAGAIN;
    }

  for (i = 0; i < npix; i++)
    {
      g_funcdev_fb[i] = color;
    }

  ret = esp_mipi_dsi_flush_framebuffer(g_funcdev_fb, FUNCDEV_FB_SIZE);
  if (ret < 0)
    {
      syslog(LOG_ERR, "ERROR: framebuffer cache flush failed: %d\n", ret);
    }

  return ret;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: up_fbinitialize
 *
 * Description:
 *   Initialize the MIPI-DSI host, the EK79007 panel and the framebuffer.
 *
 * Input Parameters:
 *   display - The display number.
 *
 * Returned Value:
 *   Zero on success, -ENODEV/-ENOMEM/-EIO/-EAGAIN on failure.
 *
 ****************************************************************************/

int up_fbinitialize(int display)
{
  FAR struct mipi_dsi_host *host;
  struct esp_mipi_dsi_bus_config_s bus_cfg;
  struct esp_mipi_dsi_dpi_config_s dpi;
  struct esp_ldo_config_t ldo_cfg;
  bool video_started = false;
  int ret;

  if (display != 0)
    {
      return -ENODEV;
    }

  if (g_funcdev_fb_ready)
    {
      return OK;
    }

  /* 1. Power VDD_MIPI_DPHY: on-chip LDO channel 3 @ 2500 mV */

  memset(&ldo_cfg, 0, sizeof(ldo_cfg));
  ldo_cfg.chan_id    = FUNCDEV_LDO_DPHY_CHAN;
  ldo_cfg.voltage_mv = FUNCDEV_LDO_DPHY_MV;

  ret = esp_ldo_channel_acquire(&ldo_cfg);
  if (ret < 0)
    {
      syslog(LOG_ERR, "ERROR: MIPI DPHY LDO acquire failed: %d\n", ret);
      return ret;
    }

  /* Pulse the panel reset line (LCD_RST = GPIO27) */

  esp_configgpio(FUNCDEV_LCD_RST_GPIO, OUTPUT);
  esp_gpiowrite(FUNCDEV_LCD_RST_GPIO, false);
  up_mdelay(20);
  esp_gpiowrite(FUNCDEV_LCD_RST_GPIO, true);
  up_mdelay(150);

  syslog(LOG_INFO, "funcdev: MIPI-DSI host init...\n");
  memset(&bus_cfg, 0, sizeof(bus_cfg));
  bus_cfg.num_data_lanes     = FUNCDEV_DSI_LANES;
  bus_cfg.lane_bit_rate_mbps = FUNCDEV_DSI_LANE_MBPS;

  ret = esp_mipi_dsi_initialize(&bus_cfg);
  if (ret < 0)
    {
      syslog(LOG_ERR, "ERROR: MIPI-DSI host init failed: %d\n", ret);
      return ret;
    }

  /* 2. Allocate the RGB565 framebuffer (PSRAM via user heap) */

  g_funcdev_fb = kumm_memalign(64, FUNCDEV_FB_SIZE);
  if (g_funcdev_fb == NULL)
    {
      syslog(LOG_ERR,
             "ERROR: FB alloc failed (%u bytes; enable SPIRAM)\n",
             (unsigned int)FUNCDEV_FB_SIZE);
      return -ENOMEM;
    }

  memset(g_funcdev_fb, 0, FUNCDEV_FB_SIZE);
  g_funcdev_plane.fbmem = g_funcdev_fb;

  host = esp_mipi_dsi_host_get();
  if (host == NULL)
    {
      syslog(LOG_ERR, "ERROR: MIPI-DSI host not ready\n");
      ret = -EAGAIN;
      goto errout_fb;
    }

  /* 3. DPI timings before panel DCS; display_on after video_start (IDF
   *    order). */

  syslog(LOG_INFO, "funcdev: configuring DPI...\n");
  memset(&dpi, 0, sizeof(dpi));
  dpi.h_res               = FUNCDEV_DPI_H_RES;
  dpi.v_res               = FUNCDEV_DPI_V_RES;
  dpi.hsync_pulse_width   = FUNCDEV_DPI_HSW;
  dpi.hsync_back_porch    = FUNCDEV_DPI_HBP;
  dpi.hsync_front_porch   = FUNCDEV_DPI_HFP;
  dpi.vsync_pulse_width   = FUNCDEV_DPI_VSW;
  dpi.vsync_back_porch    = FUNCDEV_DPI_VBP;
  dpi.vsync_front_porch   = FUNCDEV_DPI_VFP;
  dpi.dpi_clock_freq_mhz  = FUNCDEV_DPI_CLOCK_MHZ;
  dpi.virtual_channel     = 0;
  dpi.format              = MIPI_DSI_FMT_RGB565;

  ret = esp_mipi_dsi_configure_dpi(&dpi);
  if (ret < 0)
    {
      syslog(LOG_ERR, "ERROR: configure_dpi failed: %d\n", ret);
      goto errout_fb;
    }

  syslog(LOG_INFO, "funcdev: EK79007 panel init...\n");

  /* Cold power-on: the panel VCC ramps together with the SoC, so the
   * first wake-up sequence may hit a panel that is not ready yet (the
   * screen then stays black until the next warm reset).  Wake it with
   * its reset line and retry instead of giving up. */

  {
    int tries;

    for (tries = 0; tries < 3; tries++)
      {
        esp_gpiowrite(FUNCDEV_LCD_RST_GPIO, false);
        up_mdelay(20);
        esp_gpiowrite(FUNCDEV_LCD_RST_GPIO, true);
        up_mdelay(150);

        g_funcdev_panel = ek79007_initialize(host);
        if (g_funcdev_panel == NULL)
          {
            syslog(LOG_ERR,
                   "ERROR: EK79007 panel init failed (try %d/3)\n",
                   tries + 1);
            up_mdelay(250);
            continue;
          }

        ret = mipi_dsi_dcs_exit_sleep_mode(g_funcdev_panel);
        if (ret < 0)
          {
            syslog(LOG_ERR, "ERROR: sleep_out failed (try %d/3): %d\n",
                   tries + 1, ret);
            up_mdelay(250);
            continue;
          }

        /* The panel requires the full post-sleep-out settling time
         * before accepting pixels. */

        up_mdelay(120);
        break;
      }
  }

  if (g_funcdev_panel == NULL || ret < 0)
    {
      syslog(LOG_ERR, "ERROR: EK79007 did not wake up\n");
      goto errout_fb;
    }

  ret = esp_mipi_dsi_bind_framebuffer(g_funcdev_fb, FUNCDEV_FB_SIZE,
                                      FUNCDEV_DPI_H_RES,
                                      FUNCDEV_DPI_V_RES,
                                      FUNCDEV_FB_BPP);
  if (ret < 0)
    {
      syslog(LOG_ERR, "ERROR: bind_framebuffer failed: %d\n", ret);
      goto errout_fb;
    }

  ret = funcdev_fb_fill(FUNCDEV_FB_TEST_COLOR);
  if (ret < 0)
    {
      goto errout_fb;
    }

  syslog(LOG_INFO, "funcdev: starting video...\n");
  ret = esp_mipi_dsi_video_start();
  if (ret < 0)
    {
      syslog(LOG_ERR, "ERROR: video_start failed: %d\n", ret);
      goto errout_fb;
    }

  video_started = true;
  ret = funcdev_fb_fill(FUNCDEV_FB_TEST_COLOR);
  if (ret < 0)
    {
      goto errout_fb;
    }

  /* Display-on is sent after video starts so the first visible frame is
   * already available at the panel.
   */

  ret = mipi_dsi_dcs_set_display_on(g_funcdev_panel);
  if (ret < 0)
    {
      syslog(LOG_ERR, "ERROR: display_on failed: %d\n", ret);
      goto errout_fb;
    }

  ret = funcdev_fb_fill(FUNCDEV_FB_TEST_COLOR);
  if (ret < 0)
    {
      goto errout_fb;
    }

  /* Backlight on (LCD_BL = GPIO26) */

  esp_configgpio(FUNCDEV_LCD_BL_GPIO, OUTPUT);
  esp_gpiowrite(FUNCDEV_LCD_BL_GPIO, true);

  g_funcdev_fb_ready = true;
  syslog(LOG_INFO, "funcdev: /dev/fb0 ready %ux%u RGB565 @ %p\n",
         FUNCDEV_DPI_H_RES, FUNCDEV_DPI_V_RES, g_funcdev_fb);

  return OK;

errout_fb:
  if (video_started)
    {
      int stop_ret = esp_mipi_dsi_video_stop();

      if (stop_ret < 0)
        {
          syslog(LOG_ERR, "ERROR: video_stop failed: %d\n", stop_ret);
        }
    }

  kumm_free(g_funcdev_fb);
  g_funcdev_fb = NULL;
  g_funcdev_plane.fbmem = NULL;
  return ret;
}

/****************************************************************************
 * Name: up_fbgetvplane
 ****************************************************************************/

FAR struct fb_vtable_s *up_fbgetvplane(int display, int vplane)
{
  if (display != 0 || vplane != 0 || !g_funcdev_fb_ready)
    {
      return NULL;
    }

  return &g_funcdev_vtable;
}

/****************************************************************************
 * Name: up_fbuninitialize
 ****************************************************************************/

void up_fbuninitialize(int display)
{
  UNUSED(display);
}

/****************************************************************************
 * Name: funcdev_fb_reload_test_pattern
 *
 * Description:
 *   Restore the framebuffer test pattern after fb_register() has cleared
 *   the plane.  This keeps a known frame in the DMA source until LVGL draws.
 *
 * Returned Value:
 *   Zero on success; -EAGAIN when the framebuffer is not ready.
 *
 ****************************************************************************/

int funcdev_fb_reload_test_pattern(void)
{
  if (!g_funcdev_fb_ready || g_funcdev_fb == NULL)
    {
      return -EAGAIN;
    }

  return funcdev_fb_fill(FUNCDEV_FB_TEST_COLOR);
}
