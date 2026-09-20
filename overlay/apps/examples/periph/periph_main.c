/****************************************************************************
 * apps/examples/periph/periph_main.c
 *
 * Licensed to the Apache Software Foundation (ASF) under one or more
 * contributor license agreements.  See the NOTICE file distributed with
 * this work for additional information regarding copyright ownership.  The
 * ASF licenses this file to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance with the
 * License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
 * WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.  See the
 * License for the specific language governing permissions and limitations
 * under the License.
 *
 ****************************************************************************/

/****************************************************************************
 * ESP32-P4 Function EV Board peripheral self-test.
 *
 * Sub-tests (run all when invoked without arguments):
 *   i2c    - scan I2C bus 0 and map addresses to known on-board devices
 *   gt911  - read the touch controller product id / output range
 *   es8311 - read the audio codec chip id over I2C
 *   audio  - check the /dev/pcm0 audio device
 *   eth    - report eth0 interface flags (link state)
 *   rtc    - read /dev/rtc0
 *   temp   - read the internal temperature sensor
 *   key    - poll the BOOT button (GPIO35 via /dev/gpio2) for 5 s
 *   gpio   - usage: gpio <0|1> <0|1>  (write /dev/gpio0 or gpio1)
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <sys/ioctl.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <net/if.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>

#include <nuttx/i2c/i2c_master.h>

#if defined(CONFIG_RTC_DRIVER)
#  include <nuttx/timers/rtc.h>
#endif

#if defined(CONFIG_DEV_GPIO)
#  include <nuttx/ioexpander/gpio.h>
#endif

#if defined(CONFIG_AUDIO)
#  include <nuttx/audio/audio.h>
#endif

#if defined(CONFIG_SYSTEM_NXPLAYER)
#  include <system/nxplayer.h>
#endif

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

#define I2C_BUS_PATH    "/dev/i2c0"
#define GT911_ADDR1     0x5d
#define GT911_ADDR2     0x14
#define ES8311_ADDR     0x18
#define KEY_DEV_PATH    "/dev/gpio2"  /* BOOT button, GPIO35 */
#define KEY_POLL_MS     100
#define KEY_POLL_LOOPS  50            /* 5 s */

/****************************************************************************
 * Private Types
 ****************************************************************************/

struct i2c_names_s
{
  uint8_t  addr;
  const char *name;
};

/****************************************************************************
 * Private Data
 ****************************************************************************/

/* Devices expected on the shared I2C bus of the ESP32-P4 Function EV Board
 * LCD kit (touch, audio codec; camera SCCB also shares the bus).
 */

static const struct i2c_names_s g_i2c_names[] =
{
  { 0x14, "GT911 touch (INT high)" },
  { 0x18, "ES8311 audio codec"     },
  { 0x5d, "GT911 touch (INT low)"  },
  { 0x00, NULL                     }
};

/****************************************************************************
 * Private Functions
 ****************************************************************************/

static const char *i2c_devname(uint8_t addr)
{
  const struct i2c_names_s *p;

  for (p = g_i2c_names; p->name != NULL; p++)
    {
      if (p->addr == addr)
        {
          return p->name;
        }
    }

  return "unknown";
}

/* Read `len` bytes from a 16-bit big-endian GT911 register offset. */

static int gt911_readregs(int fd, uint8_t addr, uint16_t reg,
                          uint8_t *buffer, size_t len)
{
  struct i2c_msg_s msg[2];
  struct i2c_transfer_s xfer;
  uint8_t regbuf[2];

  regbuf[0] = reg >> 8;
  regbuf[1] = reg & 0xff;

  msg[0].frequency = 100000;
  msg[0].addr      = addr;
  msg[0].flags     = 0;
  msg[0].buffer    = regbuf;
  msg[0].length    = 2;

  msg[1].frequency = 100000;
  msg[1].addr      = addr;
  msg[1].flags     = I2C_M_READ;
  msg[1].buffer    = buffer;
  msg[1].length    = len;

  xfer.msgv = msg;
  xfer.msgc = 2;

  return ioctl(fd, I2CIOC_TRANSFER, (unsigned long)&xfer);
}

static int periph_i2c_scan(int fd)
{
  struct i2c_msg_s msg;
  struct i2c_transfer_s xfer;
  uint8_t byte;
  int addr;
  int found = 0;

  printf("periph: scanning %s (1-byte read probe):\n", I2C_BUS_PATH);

  for (addr = 0x08; addr < 0x78; addr++)
    {
      msg.frequency = 100000;
      msg.addr      = addr;
      msg.flags     = I2C_M_READ;
      msg.buffer    = &byte;
      msg.length    = 1;

      xfer.msgv = &msg;
      xfer.msgc = 1;

      if (ioctl(fd, I2CIOC_TRANSFER, (unsigned long)&xfer) >= 0)
        {
          printf("  0x%02x  %s\n", addr, i2c_devname(addr));
          found++;
        }
    }

  if (found == 0)
    {
      printf("  (no devices responded)\n");
      return -ENODEV;
    }

  printf("periph: %d device(s) found\n", found);
  return OK;
}

/* Read one 8-bit-register device byte (ES8311 style: 1-byte offset). */

static int es8311_readreg(int fd, uint8_t addr, uint8_t reg,
                          uint8_t *value)
{
  struct i2c_msg_s msg[2];
  struct i2c_transfer_s xfer;

  msg[0].frequency = 100000;
  msg[0].addr      = addr;
  msg[0].flags     = 0;
  msg[0].buffer    = &reg;
  msg[0].length    = 1;

  msg[1].frequency = 100000;
  msg[1].addr      = addr;
  msg[1].flags     = I2C_M_READ;
  msg[1].buffer    = value;
  msg[1].length    = 1;

  xfer.msgv = msg;
  xfer.msgc = 2;

  return ioctl(fd, I2CIOC_TRANSFER, (unsigned long)&xfer);
}

static int periph_es8311(int fd)
{
  uint8_t id1 = 0;
  uint8_t id2 = 0;
  uint8_t reset = 0;
  int ret1;
  int ret2;

  ret1 = es8311_readreg(fd, ES8311_ADDR, 0xfd, &id1);
  ret2 = es8311_readreg(fd, ES8311_ADDR, 0xfe, &id2);
  es8311_readreg(fd, ES8311_ADDR, 0x00, &reset);

  if (ret1 < 0 || ret2 < 0)
    {
      printf("periph: ES8311 not responding at 0x%02x\n", ES8311_ADDR);
      return -ENODEV;
    }

  printf("periph: ES8311 at 0x%02x: chip id 0x%02x/0x%02x "
         "(expect 0x83/0x11), reset reg 0x%02x\n",
         ES8311_ADDR, id1, id2, reset);
  return OK;
}

#if defined(CONFIG_AUDIO)
static int periph_audio(void)
{
  struct audio_caps_s caps;
  int fd;
  int ret;

  fd = open("/dev/audio/pcm0", O_RDWR);
  if (fd < 0)
    {
      printf("periph: /dev/audio/pcm0 open failed: %d\n", errno);
      return -ENOENT;
    }

  memset(&caps, 0, sizeof(caps));
  caps.ac_type = AUDIO_TYPE_QUERY;
  caps.ac_format.hw = 0;
  caps.ac_controls.hw[0] = 0;

  ret = ioctl(fd, AUDIOIOC_GETCAPS, (unsigned long)&caps);
  close(fd);

  if (ret < 0)
    {
      printf("periph: AUDIOIOC_GETCAPS failed: %d\n", errno);
      return -EIO;
    }

  printf("periph: /dev/pcm0 caps: type=0x%x format=0x%08x channels=%d\n",
         caps.ac_type, caps.ac_format.hw, caps.ac_channels);
  return OK;
}
#endif

static int periph_eth(void)
{
  struct ifreq ifr;
  int sockfd;
  int ret;

  sockfd = socket(AF_INET, SOCK_DGRAM, 0);
  if (sockfd < 0)
    {
      printf("periph: socket() failed: %d\n", errno);
      return -EIO;
    }

  memset(&ifr, 0, sizeof(ifr));
  strlcpy(ifr.ifr_name, "eth0", IFNAMSIZ);

  ret = ioctl(sockfd, SIOCGIFFLAGS, (unsigned long)&ifr);
  if (ret < 0)
    {
      printf("periph: eth0 SIOCGIFFLAGS failed: %d\n", errno);
      close(sockfd);
      return -EIO;
    }

  printf("periph: eth0 flags 0x%04x [%s%s]\n",
         ifr.ifr_flags,
         (ifr.ifr_flags & IFF_UP) ? " up" : " down",
         (ifr.ifr_flags & IFF_RUNNING) ? " link" : " nolink");

  close(sockfd);
  return (ifr.ifr_flags & IFF_RUNNING) ? OK : -ENOTCONN;
}

static int periph_gt911(int fd)
{
  uint8_t id[4];
  uint8_t range[4];
  uint8_t addr;
  int ret;

  for (addr = GT911_ADDR1; addr != 0; addr = (addr == GT911_ADDR1 ?
                                              GT911_ADDR2 : 0))
    {
      ret = gt911_readregs(fd, addr, 0x8140, id, 4);
      if (ret >= 0 && id[0] == '9' && id[1] == '1')
        {
          break;
        }
    }

  if (addr == 0)
    {
      printf("periph: GT911 not responding on 0x%02x/0x%02x\n",
             GT911_ADDR1, GT911_ADDR2);
      return -ENODEV;
    }

  printf("periph: GT911 at 0x%02x, product id %c%c%c%c\n",
         addr, id[0], id[1], id[2], id[3]);

  ret = gt911_readregs(fd, addr, 0x8048, range, 4);
  if (ret >= 0)
    {
      int xmax = range[0] | (range[1] << 8);
      int ymax = range[2] | (range[3] << 8);
      printf("periph: GT911 output range %dx%d\n", xmax, ymax);
    }

  return OK;
}

#if defined(CONFIG_RTC_DRIVER)
static int periph_rtc(void)
{
  struct rtc_time rtctime;
  int fd;
  int ret;

  fd = open("/dev/rtc0", O_RDONLY);
  if (fd < 0)
    {
      printf("periph: /dev/rtc0 open failed: %d\n", errno);
      return -ENOENT;
    }

  ret = ioctl(fd, RTC_RD_TIME, (unsigned long)&rtctime);
  close(fd);

  if (ret < 0)
    {
      printf("periph: RTC_RD_TIME failed: %d\n", errno);
      return ret;
    }

  printf("periph: RTC %04d-%02d-%02d %02d:%02d:%02d\n",
         rtctime.tm_year + 1900, rtctime.tm_mon + 1, rtctime.tm_mday,
         rtctime.tm_hour, rtctime.tm_min, rtctime.tm_sec);
  return OK;
}
#endif

#if defined(CONFIG_SYSTEM_NXPLAYER)
static int periph_play(const char *path)
{
  FAR struct nxplayer_s *pplayer;
  int ret;

  pplayer = nxplayer_create();
  if (pplayer == NULL)
    {
      printf("periph: nxplayer_create failed\n");
      return -ENOMEM;
    }

  ret = nxplayer_playfile(pplayer, path, AUDIO_FMT_UNDEF, AUDIO_FMT_UNDEF);
  if (ret < 0)
    {
      printf("periph: play %s failed: %d\n", path, ret);
      nxplayer_release(pplayer);
      return ret;
    }

  /* nxplayer_playfile() only starts an async playthread */

  printf("periph: playing %s\n", path);
  sleep(10);
  nxplayer_release(pplayer);
  printf("periph: playback window elapsed\n");
  return OK;
}
#endif

#ifdef CONFIG_ESPRESSIF_TEMP
static int periph_temp(void)
{
  const char *path = CONFIG_ESPRESSIF_TEMP_PATH;
  float celsius = 0.0f;
  int fd;

  fd = open(path, O_RDONLY);
  if (fd < 0)
    {
      printf("periph: %s open failed: %d\n", path, errno);
      return -ENOENT;
    }

  /* The driver writes a float and read() returns 0 on success */

  read(fd, &celsius, sizeof(celsius));
  close(fd);

  /* printf %f is not linked in (CONFIG_LIBC_FLOATINGPOINT off) */

  printf("periph: chip temperature %d.%01d C\n", (int)celsius,
         (int)(celsius * 10) % 10);
  return OK;
}
#endif

#if defined(CONFIG_DEV_GPIO)
static int periph_key(void)
{
  bool value = true;
  int fd;
  int i;

  fd = open(KEY_DEV_PATH, O_RDONLY);
  if (fd < 0)
    {
      printf("periph: %s open failed: %d\n", KEY_DEV_PATH, errno);
      return -ENOENT;
    }

  printf("periph: poll BOOT button (GPIO35) for 5 s...\n");

  for (i = 0; i < KEY_POLL_LOOPS; i++)
    {
      if (ioctl(fd, GPIOC_READ, (unsigned long)&value) < 0)
        {
          printf("periph: GPIOC_READ failed: %d\n", errno);
          close(fd);
          return -EIO;
        }

      if (!value)
        {
          printf("periph: BOOT button PRESSED (level 0)\n");
          close(fd);
          return OK;
        }

      usleep(KEY_POLL_MS * 1000);
    }

  printf("periph: BOOT button not pressed (kept high)\n");
  close(fd);
  return OK;
}

static int periph_gpio_write(int argc, char **argv)
{
  bool value;
  long pin;
  char path[16];
  int fd;

  if (argc < 2)
    {
      printf("usage: periph gpio <0|1> <0|1>\n");
      return -EINVAL;
    }

  pin = strtol(argv[0], NULL, 0);
  value = strtol(argv[1], NULL, 0) != 0;

  if (pin < 0 || pin > 1)
    {
      printf("periph: only /dev/gpio0 (GPIO1) and /dev/gpio1 (GPIO2) "
             "are outputs\n");
      return -EINVAL;
    }

  snprintf(path, sizeof(path), "/dev/gpio%d", (int)pin);

  fd = open(path, O_WRONLY);
  if (fd < 0)
    {
      printf("periph: %s open failed: %d\n", path, errno);
      return -ENOENT;
    }

  if (ioctl(fd, GPIOC_WRITE, (unsigned long)value) < 0)
    {
      printf("periph: GPIOC_WRITE failed: %d\n", errno);
      close(fd);
      return -EIO;
    }

  printf("periph: %s written %d\n", path, value);
  close(fd);
  return OK;
}
#endif /* CONFIG_DEV_GPIO */

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int main(int argc, FAR char *argv[])
{
  int i2cfd;
  bool run_all = argc < 2;

#if defined(CONFIG_SYSTEM_NXPLAYER)
  if (argc > 1 && strcmp(argv[1], "play") == 0)
    {
      const char *path = argc > 2 ? argv[2] : "/etc/beep.wav";
      return periph_play(path);
    }
#endif

  if (argc > 1 && strcmp(argv[1], "gpio") == 0)
    {
#if defined(CONFIG_DEV_GPIO)
      return periph_gpio_write(argc - 2, argv + 2);
#else
      printf("periph: gpio test not built (CONFIG_DEV_GPIO off)\n");
      return -ENOSYS;
#endif
    }

  i2cfd = open(I2C_BUS_PATH, O_RDONLY);
  if (i2cfd < 0)
    {
      printf("periph: %s open failed: %d\n", I2C_BUS_PATH, errno);
      return -ENOENT;
    }

  if (run_all || strcmp(argv[1], "i2c") == 0)
    {
      periph_i2c_scan(i2cfd);
    }

  if (run_all || strcmp(argv[1], "gt911") == 0)
    {
      periph_gt911(i2cfd);
    }

  if (run_all || strcmp(argv[1], "es8311") == 0)
    {
      periph_es8311(i2cfd);
    }

  close(i2cfd);

#if defined(CONFIG_AUDIO)
  if (run_all || strcmp(argv[1], "audio") == 0)
    {
      periph_audio();
    }
#endif

#if defined(CONFIG_NET) && defined(CONFIG_NET_ETHERNET)
  if (run_all || strcmp(argv[1], "eth") == 0)
    {
      periph_eth();
    }
#endif

#if defined(CONFIG_RTC_DRIVER)
  if (run_all || strcmp(argv[1], "rtc") == 0)
    {
      periph_rtc();
    }
#endif

#ifdef CONFIG_ESPRESSIF_TEMP
  if (run_all || strcmp(argv[1], "temp") == 0)
    {
      periph_temp();
    }
#endif

#if defined(CONFIG_DEV_GPIO)
  if (run_all || strcmp(argv[1], "key") == 0)
    {
      periph_key();
    }
#endif

  return OK;
}
