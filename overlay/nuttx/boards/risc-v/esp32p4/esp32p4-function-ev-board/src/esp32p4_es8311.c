/****************************************************************************
 * boards/risc-v/esp32p4/esp32p4-function-ev-board/src/esp32p4_es8311.c
 *
 * SPDX-License-Identifier: Apache-2.0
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
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
 * implied.  See the License for the specific language governing
 * permissions and limitations under the License.
 *
 ****************************************************************************/

/****************************************************************************
 * Included Files
 ****************************************************************************/

#include <nuttx/config.h>

#include <debug.h>
#include <errno.h>

#include <nuttx/audio/audio.h>
#include <nuttx/audio/i2s.h>
#include <nuttx/audio/pcm.h>
#include <nuttx/audio/es8311.h>
#include <nuttx/i2c/i2c_master.h>

#include "espressif/esp_i2c.h"
#include "espressif/esp_gpio.h"

#include "esp32p4-function-ev-board.h"

#if defined(CONFIG_ESPRESSIF_I2S0) && defined(CONFIG_AUDIO_ES8311)

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* The ES8311 sits on I2C0 next to the GT911 touch controller; its address
 * strap (AD0) is tied low on the LCD kit.
 */

#define BOARD_ES8311_I2C_PORT   0
#define BOARD_ES8311_I2C_ADDR   0x18
#define BOARD_ES8311_I2C_FREQ   400000

#define BOARD_ES8311_I2S_PORT   0

/* NS4150 class-D amplifier shutdown pin: high = playback enabled */

#define BOARD_NS4150_PA_PIN     53

/****************************************************************************
 * Private Data
 ****************************************************************************/

static struct es8311_lower_s g_es8311_lower[2];

/****************************************************************************
 * Public Functions
 ****************************************************************************/

/****************************************************************************
 * Name: board_es8311_initialize
 *
 * Description:
 *   Bind the ES8311 codec to I2S0 and register the audio devices:
 *     /dev/pcm0     - playback (PCM decoder -> ES8311 -> NS4150 amp)
 *     /dev/pcm_in0  - capture (onboard microphone)
 *   The I2C port is shared with the touch controller; it must be
 *   initialised before the codec configuration is written.
 *
 * Returned Value:
 *   Zero (OK) on success; a negated errno value on failure.
 *
 ****************************************************************************/

int board_es8311_initialize(void)
{
  FAR struct audio_lowerhalf_s *es8311;
  FAR struct i2s_dev_s *i2s;
  FAR struct i2c_master_s *i2c;
  static bool initialized = false;
  int ret;

  if (initialized)
    {
      return OK;
    }

  /* Power up the speaker amplifier before any playback reaches it */

  esp_configgpio(BOARD_NS4150_PA_PIN, OUTPUT);
  esp_gpiowrite(BOARD_NS4150_PA_PIN, true);

  i2s = esp_i2sbus_initialize(BOARD_ES8311_I2S_PORT);
  if (i2s == NULL)
    {
      auderr("ERROR: Failed to initialize I2S%d\n", BOARD_ES8311_I2S_PORT);
      return -ENODEV;
    }

  i2c = esp_i2cbus_initialize(BOARD_ES8311_I2C_PORT);
  if (i2c == NULL)
    {
      auderr("ERROR: Failed to initialize I2C%d\n", BOARD_ES8311_I2C_PORT);
      return -ENODEV;
    }

  /* Playback: PCM decoder in front of the codec so nxplayer can feed
   * WAV data directly.
   */

  g_es8311_lower[0].address   = BOARD_ES8311_I2C_ADDR;
  g_es8311_lower[0].frequency = BOARD_ES8311_I2C_FREQ;

  es8311 = es8311_initialize(i2c, i2s, &g_es8311_lower[0]);
  if (es8311 == NULL)
    {
      auderr("ERROR: Failed to initialize the ES8311\n");
      return -ENODEV;
    }

#ifdef CONFIG_AUDIO_FORMAT_PCM
  {
    FAR struct audio_lowerhalf_s *pcm = pcm_decode_initialize(es8311);
    if (pcm == NULL)
      {
        auderr("ERROR: Failed create the PCM decoder\n");
        return -ENODEV;
      }

    es8311 = pcm;
  }
#endif

  ret = audio_register("pcm0", es8311);
  if (ret < 0)
    {
      auderr("ERROR: Failed to register /dev/pcm0 device: %d\n", ret);
      return ret;
    }

  /* Capture path for the onboard microphone */

  g_es8311_lower[1].address   = BOARD_ES8311_I2C_ADDR;
  g_es8311_lower[1].frequency = BOARD_ES8311_I2C_FREQ;

  es8311 = es8311_initialize(i2c, i2s, &g_es8311_lower[1]);
  if (es8311 == NULL)
    {
      auderr("ERROR: Failed to initialize the ES8311 input\n");
      return -ENODEV;
    }

  ret = audio_register("pcm_in0", es8311);
  if (ret < 0)
    {
      auderr("ERROR: Failed to register /dev/pcm_in0 device: %d\n", ret);
      return ret;
    }

  syslog(LOG_INFO, "ES8311 audio ready at /dev/audio/pcm0 and "
         "/dev/audio/pcm_in0\n");
  initialized = true;
  return OK;
}

#endif /* CONFIG_ESPRESSIF_I2S0 && CONFIG_AUDIO_ES8311 */
