/****************************************************************************
 * drivers/input/gt911.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Goodix GT911 capacitive multi-touch controller driver.
 *
 * The ESP32-P4-Function-EV-Board LCD kit does not route the GT911 INT pin
 * to the host, so this driver runs in pure polling mode: a watchdog re-arms
 * a work-queue job that reads the coordinate status register and reports
 * single-point events through the NuttX touchscreen upper half.
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <sys/types.h>
#include <stdbool.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <fcntl.h>
#include <poll.h>
#include <errno.h>
#include <debug.h>

#include <nuttx/irq.h>
#include <nuttx/kmalloc.h>
#include <nuttx/arch.h>
#include <nuttx/fs/fs.h>
#include <nuttx/i2c/i2c_master.h>
#include <nuttx/mutex.h>
#include <nuttx/semaphore.h>
#include <nuttx/wqueue.h>
#include <nuttx/wdog.h>
#include <nuttx/input/touchscreen.h>

#include "gt911.h"

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define DEV_FORMAT       "/dev/input%d"
#define DEV_NAMELEN      16

#define GT911_FREQ       400000  /* 400 kHz is safe for GT911 */

#define WORK_LPRIORITY   1       /* LP work queue priority */

/****************************************************************************
 * Private Types
 ****************************************************************************/

struct gt911_dev_s
{
  volatile bool valid;                /* New, unreported sample available */
  bool down;                          /* Current pen-down state */
  uint8_t crefs;                      /* Open reference count */
  uint8_t nwaiters;                   /* Threads blocked in read() */
  mutex_t devlock;                    /* Exclusive access to sample buffer */
  sem_t waitsem;                      /* Wake read() waiters */
  uint8_t addr;                       /* Resolved 7-bit I2C address */
  uint8_t ndbg;                       /* Touch events logged so far */
  uint16_t xout_max;                  /* Configured X output range */
  uint16_t yout_max;                  /* Configured Y output range */
  FAR struct i2c_master_s *i2c;       /* I2C bus */
  struct work_s work;                 /* Poll work */
  struct wdog_s wdog;                 /* Poll timer */
  struct touch_sample_s sample;       /* Last sampled point */
  FAR struct pollfd *fds[CONFIG_GT911_NPOLLWAITERS];
};

/****************************************************************************
 * Private Function Prototypes
 ****************************************************************************/

static void gt911_poll_timeout(wdparm_t arg);
static void gt911_poll_worker(FAR void *arg);
static void gt911_notify(FAR struct gt911_dev_s *priv);
static ssize_t gt911_sample(FAR struct gt911_dev_s *priv,
                            FAR char *buffer, size_t len);
static ssize_t gt911_waitsample(FAR struct gt911_dev_s *priv,
                                FAR char *buffer, size_t len);
static int  gt911_open(FAR struct file *filep);
static int  gt911_close(FAR struct file *filep);
static ssize_t gt911_read(FAR struct file *filep, FAR char *buffer,
                          size_t len);
static int  gt911_ioctl(FAR struct file *filep, int cmd, unsigned long arg);
static int  gt911_poll(FAR struct file *filep, FAR struct pollfd *fds,
                       bool setup);

/****************************************************************************
 * Private Data
 ****************************************************************************/

static const struct file_operations g_gt911_fops =
{
  gt911_open,      /* open */
  gt911_close,     /* close */
  gt911_read,      /* read */
  NULL,            /* write */
  NULL,            /* seek */
  gt911_ioctl,     /* ioctl */
  NULL,            /* mmap */
  NULL,            /* truncate */
  gt911_poll       /* poll */
};

/****************************************************************************
 * Private Functions
 ****************************************************************************/

/****************************************************************************
 * Name: gt911_writereg / gt911_readregs
 *
 * GT911 registers are addressed with a 16-bit big-endian offset.
 *
 ****************************************************************************/

static int gt911_writereg(FAR struct gt911_dev_s *priv,
                          uint16_t regaddr, uint8_t value)
{
  struct i2c_msg_s msg[2];
  uint8_t buf[3];

  buf[0] = regaddr >> 8;
  buf[1] = regaddr & 0xff;
  buf[2] = value;

  msg[0].frequency = GT911_FREQ;
  msg[0].addr      = priv->addr;
  msg[0].flags     = 0;
  msg[0].buffer    = buf;
  msg[0].length    = 3;

  msg[1].frequency = 0;
  msg[1].addr      = 0;
  msg[1].flags     = 0;
  msg[1].buffer    = NULL;
  msg[1].length    = 0;

  return I2C_TRANSFER(priv->i2c, msg, 1);
}

static int gt911_readregs(FAR struct gt911_dev_s *priv,
                          uint16_t regaddr, FAR uint8_t *buffer,
                          size_t len)
{
  struct i2c_msg_s msg[2];
  uint8_t addrbuf[2];

  addrbuf[0] = regaddr >> 8;
  addrbuf[1] = regaddr & 0xff;

  msg[0].frequency = GT911_FREQ;
  msg[0].addr      = priv->addr;
  msg[0].flags     = 0;
  msg[0].buffer    = addrbuf;
  msg[0].length    = 2;

  msg[1].frequency = GT911_FREQ;
  msg[1].addr      = priv->addr;
  msg[1].flags     = I2C_M_READ;
  msg[1].buffer    = buffer;
  msg[1].length    = len;

  return I2C_TRANSFER(priv->i2c, msg, 2);
}

/****************************************************************************
 * Name: gt911_probe
 *
 * Description:
 *   Detect the controller on one of the two possible addresses by reading
 *   the product ID register, which must read "911".
 *
 ****************************************************************************/

static int gt911_probe(FAR struct gt911_dev_s *priv, uint8_t addr)
{
  uint8_t id[4];
  int ret;
  int retry;

  priv->addr = addr;

  /* The controller may NAK the first access after power-up or while the
   * previous host driver left the bus mid-transaction; retry a few times.
   */

  for (retry = 0; retry < 3; retry++)
    {
      ret = gt911_readregs(priv, GT911_PRODUCT_ID_REG, id, 4);
      if (ret >= 0)
        {
          break;
        }

      up_mdelay(10);
    }

  if (ret < 0)
    {
      return ret;
    }

  /* Accept the GT9xx family used on the LCD kits: GT911 reports "911",
   * compatible parts (GT9147/GT9157) report "9147"/"9157".
   */

  if (id[0] != '9' || id[1] != '1')
    {
      sninfo("unexpected product id: %c%c%c%c\n",
             id[0], id[1], id[2], id[3]);
      return -ENODEV;
    }

  return OK;
}

/****************************************************************************
 * Name: gt911_notify
 ****************************************************************************/

static void gt911_notify(FAR struct gt911_dev_s *priv)
{
  poll_notify(priv->fds, CONFIG_GT911_NPOLLWAITERS, POLLIN);

  if (priv->nwaiters)
    {
      nxsem_post(&priv->waitsem);
    }
}

/****************************************************************************
 * Name: gt911_poll_worker
 *
 * Description:
 *   Read the coordinate status block, convert the first touch point into a
 *   touch_sample_s and flag it as new data.  A single "pen up" sample is
 *   synthesised on the 1 -> 0 point-count transition so LVGL sees the
 *   release.
 *
 ****************************************************************************/

static void gt911_poll_worker(FAR void *arg)
{
  FAR struct gt911_dev_s *priv = (FAR struct gt911_dev_s *)arg;
  uint8_t status;
  uint8_t point[8];
  uint16_t x;
  uint16_t y;
  int ret;

  nxmutex_lock(&priv->devlock);

  ret = gt911_readregs(priv, GT911_COORD_STATUS_REG, &status, 1);
  if (ret < 0)
    {
      goto out;
    }

  if ((status & GT911_STATUS_BUF_VALID) == 0)
    {
      goto out;
    }

  if ((status & GT911_STATUS_POINTS_MASK) > 0)
    {
      ret = gt911_readregs(priv, GT911_COORD_DATA_REG, point, 8);
      if (ret < 0)
        {
          goto out_clear;
        }

      x = ((uint16_t)point[GT911_POINT_X_H_OFF] << 8) |
                    point[GT911_POINT_X_L_OFF];
      y = ((uint16_t)point[GT911_POINT_Y_H_OFF] << 8) |
                    point[GT911_POINT_Y_L_OFF];

      /* Normalise to the display resolution in case the controller's
       * output range does not match the panel (depends on its config). */

      if (priv->xout_max > 0 && x < priv->xout_max)
        {
          x = (uint16_t)((uint32_t)x * CONFIG_GT911_XMAX /
                         priv->xout_max);
        }

      if (priv->yout_max > 0 && y < priv->yout_max)
        {
          y = (uint16_t)((uint32_t)y * CONFIG_GT911_YMAX /
                         priv->yout_max);
        }

      /* The panel is mounted mirrored on both axes relative to the
       * controller's native orientation (esp-bsp mirror_x/mirror_y). */

#ifdef CONFIG_GT911_MIRROR_X
      if (x < CONFIG_GT911_XMAX)
        {
          x = CONFIG_GT911_XMAX - 1 - x;
        }
#endif

#ifdef CONFIG_GT911_MIRROR_Y
      if (y < CONFIG_GT911_YMAX)
        {
          y = CONFIG_GT911_YMAX - 1 - y;
        }
#endif

      priv->sample.npoints = 1;
      priv->sample.point[0].id = point[GT911_POINT_TRACK_ID_OFF];
      priv->sample.point[0].x = (int16_t)x;
      priv->sample.point[0].y = (int16_t)y;
      priv->sample.point[0].h = 1;
      priv->sample.point[0].w = 1;
      priv->sample.point[0].pressure = 1;

      if (!priv->down)
        {
          priv->sample.point[0].flags = (TOUCH_DOWN | TOUCH_ID_VALID |
                                         TOUCH_POS_VALID);
          priv->down = true;

          /* Log the first few presses so a single touch on the panel is
           * visible in the console log without debug output enabled.
           */

          if (priv->ndbg < 3)
            {
              syslog(LOG_INFO, "GT911: touch down at (%d, %d)\n",
                     (int)x, (int)y);
              priv->ndbg++;
            }
        }
      else
        {
          priv->sample.point[0].flags = (TOUCH_MOVE | TOUCH_ID_VALID |
                                         TOUCH_POS_VALID);
        }

      priv->valid = true;
      gt911_notify(priv);
    }
  else if (priv->down)
    {
      priv->down = false;
      priv->sample.npoints = 1;
      priv->sample.point[0].flags = TOUCH_UP | TOUCH_ID_VALID;
      priv->valid = true;
      gt911_notify(priv);
    }

out_clear:
  /* Clear the buffer status so the controller keeps reporting */

  gt911_writereg(priv, GT911_COORD_STATUS_REG, 0);

out:
  nxmutex_unlock(&priv->devlock);
  wd_start(&priv->wdog, MSEC2TICK(CONFIG_GT911_POLL_INTERVAL),
           gt911_poll_timeout, (wdparm_t)priv);
}

/****************************************************************************
 * Name: gt911_poll_timeout
 ****************************************************************************/

static void gt911_poll_timeout(wdparm_t arg)
{
  FAR struct gt911_dev_s *priv = (FAR struct gt911_dev_s *)arg;

  work_queue(LPWORK, &priv->work, gt911_poll_worker, priv, 0);
}

/****************************************************************************
 * Name: gt911_open / gt911_close
 ****************************************************************************/

static int gt911_open(FAR struct file *filep)
{
  FAR struct inode *inode = filep->f_inode;
  FAR struct gt911_dev_s *priv = inode->i_private;
  int ret;

  ret = nxmutex_lock(&priv->devlock);
  if (ret < 0)
    {
      return ret;
    }

  if (priv->crefs == 0)
    {
      wd_start(&priv->wdog, MSEC2TICK(CONFIG_GT911_POLL_INTERVAL),
               gt911_poll_timeout, (wdparm_t)priv);
    }

  priv->crefs++;
  nxmutex_unlock(&priv->devlock);
  return OK;
}

static int gt911_close(FAR struct file *filep)
{
  FAR struct inode *inode = filep->f_inode;
  FAR struct gt911_dev_s *priv = inode->i_private;

  nxmutex_lock(&priv->devlock);

  if (priv->crefs > 0)
    {
      priv->crefs--;
      if (priv->crefs == 0)
        {
          wd_cancel(&priv->wdog);
          work_cancel(LPWORK, &priv->work);
        }
    }

  nxmutex_unlock(&priv->devlock);
  return OK;
}

/****************************************************************************
 * Name: gt911_sample / gt911_waitsample
 ****************************************************************************/

static ssize_t gt911_sample(FAR struct gt911_dev_s *priv,
                            FAR char *buffer, size_t len)
{
  if (priv->valid)
    {
      memcpy(buffer, &priv->sample, sizeof(struct touch_sample_s));
      priv->valid = false;
      return sizeof(struct touch_sample_s);
    }

  return 0;
}

static ssize_t gt911_waitsample(FAR struct gt911_dev_s *priv,
                                FAR char *buffer, size_t len)
{
  ssize_t ret;

  while (!priv->valid)
    {
      priv->nwaiters++;
      ret = nxsem_wait_uninterruptible(&priv->waitsem);
      priv->nwaiters--;
      if (ret < 0)
        {
          return ret;
        }
    }

  ret = gt911_sample(priv, buffer, len);
  return ret;
}

/****************************************************************************
 * Name: gt911_read
 ****************************************************************************/

static ssize_t gt911_read(FAR struct file *filep, FAR char *buffer,
                          size_t len)
{
  FAR struct inode *inode = filep->f_inode;
  FAR struct gt911_dev_s *priv = inode->i_private;
  ssize_t ret;

  if (len < sizeof(struct touch_sample_s))
    {
      return -EINVAL;
    }

  ret = nxmutex_lock(&priv->devlock);
  if (ret < 0)
    {
      return ret;
    }

  if ((filep->f_oflags & O_NONBLOCK) != 0)
    {
      ret = gt911_sample(priv, buffer, len);
    }
  else
    {
      nxmutex_unlock(&priv->devlock);
      ret = gt911_waitsample(priv, buffer, len);
      return ret;
    }

  nxmutex_unlock(&priv->devlock);
  return ret;
}

/****************************************************************************
 * Name: gt911_ioctl
 ****************************************************************************/

static int gt911_ioctl(FAR struct file *filep, int cmd, unsigned long arg)
{
  switch (cmd)
    {
    case TSIOC_SETFREQUENCY:
    case TSIOC_GETFREQUENCY:
      return -ENOTTY;

    default:
      return -ENOTTY;
    }
}

/****************************************************************************
 * Name: gt911_poll
 ****************************************************************************/

static int gt911_poll(FAR struct file *filep, FAR struct pollfd *fds,
                      bool setup)
{
  FAR struct inode *inode = filep->f_inode;
  FAR struct gt911_dev_s *priv = inode->i_private;
  int i;
  int ret;

  ret = nxmutex_lock(&priv->devlock);
  if (ret < 0)
    {
      return ret;
    }

  if (setup)
    {
      for (i = 0; i < CONFIG_GT911_NPOLLWAITERS; i++)
        {
          if (priv->fds[i] == NULL)
            {
              /* Store the caller's pollfd pointer; poll_notify() updates
               * each entry's revents in place. */

              priv->fds[i] = fds;
              break;
            }
        }

      if (i >= CONFIG_GT911_NPOLLWAITERS)
        {
          nxmutex_unlock(&priv->devlock);
          return -EBUSY;
        }

      if (priv->valid)
        {
          poll_notify(priv->fds, CONFIG_GT911_NPOLLWAITERS, POLLIN);
        }
    }
  else
    {
      for (i = 0; i < CONFIG_GT911_NPOLLWAITERS; i++)
        {
          if (priv->fds[i] != NULL && priv->fds[i]->fd == fds->fd)
            {
              priv->fds[i] = NULL;
              break;
            }
        }
    }

  nxmutex_unlock(&priv->devlock);
  return OK;
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: gt911_register
 *
 * Description:
 *   Probe both GT911 I2C addresses on the given bus and register the
 *   touchscreen character device.
 *
 * Input Parameters:
 *   i2c  - An I2C driver instance
 *   devno- The device /dev/inputN number
 *
 * Returned Value:
 *   Zero (OK) on success; a negated errno value on failure.
 *
 ****************************************************************************/

int gt911_register(FAR struct i2c_master_s *i2c, int devno)
{
  FAR struct gt911_dev_s *priv;
  uint8_t cfg[4];
  uint8_t id[4];
  char devname[DEV_NAMELEN];
  int ret;

  DEBUGASSERT(i2c != NULL);

  priv = kmm_zalloc(sizeof(struct gt911_dev_s));
  if (priv == NULL)
    {
      return -ENOMEM;
    }

  priv->i2c = i2c;
  nxmutex_init(&priv->devlock);
  nxsem_init(&priv->waitsem, 0, 0);

  /* Detect on which address the controller answers.  The two addresses
   * depend on the INT line level latched at the controller's reset; the
   * board does not route INT, so either one may apply.
   */

  if (gt911_probe(priv, GT911_ADDR1) == OK)
    {
      _info("GT911 found at address 0x%02x\n", GT911_ADDR1);
    }
  else if (gt911_probe(priv, GT911_ADDR2) == OK)
    {
      _info("GT911 found at address 0x%02x\n", GT911_ADDR2);
    }
  else
    {
      syslog(LOG_ERR, "GT911: no controller found on 0x%02x/0x%02x\n",
             GT911_ADDR1, GT911_ADDR2);
      nxmutex_destroy(&priv->devlock);
      nxsem_destroy(&priv->waitsem);
      kmm_free(priv);
      return -ENODEV;
    }

  gt911_readregs(priv, GT911_PRODUCT_ID_REG, id, 4);
  syslog(LOG_INFO, "GT911: product id %c%c%c%c at /dev/input%d\n",
         id[0], id[1], id[2], id[3], devno);

  /* Latch the controller's configured output range so samples can be
   * normalised to the display resolution.  A implausible readback (0 or
   * beyond any panel size) disables normalisation instead of corrupting
   * the coordinates.
   */

  if (gt911_readregs(priv, GT911_CFG_XOUT_MAX_L, cfg, 4) == OK)
    {
      uint16_t xmax = (uint16_t)cfg[0] | ((uint16_t)cfg[1] << 8);
      uint16_t ymax = (uint16_t)cfg[2] | ((uint16_t)cfg[3] << 8);

      if (xmax > 0 && xmax <= 4096)
        {
          priv->xout_max = xmax;
        }

      if (ymax > 0 && ymax <= 4096)
        {
          priv->yout_max = ymax;
        }

      syslog(LOG_INFO, "GT911: output range %ux%u (panel %dx%d)\n",
             priv->xout_max, priv->yout_max,
             CONFIG_GT911_XMAX, CONFIG_GT911_YMAX);
    }
  else
    {
      syslog(LOG_WARNING, "GT911: output range readback failed, "
             "raw coordinates reported\n");
    }

  /* Force polling mode if the controller is in interrupt mode.
   * On boards where the INT pin is held LOW for address selection,
   * interrupt mode will never fire — the driver polls via watchdog
   * instead, so bit0 of the module-switch register must be 0.
   */

  {
    uint8_t modsw;

    if (gt911_readregs(priv, GT911_MODSW_REG, &modsw, 1) == OK &&
        (modsw & GT911_MODSW_INT_MODE))
      {
        modsw &= ~GT911_MODSW_INT_MODE;
        gt911_writereg(priv, GT911_MODSW_REG, modsw);
        syslog(LOG_INFO, "GT911: switched to polling mode (modsw=0x%02x)\n",
               modsw);
      }
  }

  /* Clear any pending coordinate data so the first poll starts clean */

  gt911_writereg(priv, GT911_COORD_STATUS_REG, 0);

  snprintf(devname, DEV_NAMELEN, DEV_FORMAT, devno);
  ret = register_driver(devname, &g_gt911_fops, 0666, priv);
  if (ret < 0)
    {
      nxmutex_destroy(&priv->devlock);
      nxsem_destroy(&priv->waitsem);
      kmm_free(priv);
      return ret;
    }

  sninfo("GT911 registered at %s\n", devname);
  return OK;
}
