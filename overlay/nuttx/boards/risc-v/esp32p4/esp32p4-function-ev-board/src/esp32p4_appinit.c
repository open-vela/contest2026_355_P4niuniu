/****************************************************************************
 * boards/risc-v/esp32p4/esp32p4-function-ev-board/src/esp32p4_appinit.c
 *
 * Boardctl application initialization for the ESP32-P4 Function EV Board.
 * OpenVela's boards/boardctl.c references board_app_initialize() directly
 * when CONFIG_BOARDCTL is enabled, while the upstream board port does not
 * provide it.
 *
 ****************************************************************************/

#include <nuttx/config.h>

#include <sys/types.h>

#include <nuttx/board.h>

#include "esp32p4-function-ev-board.h"

#ifdef CONFIG_BOARDCTL
int board_app_initialize(uintptr_t arg)
{
#ifdef CONFIG_BOARD_LATE_INITIALIZE
  /* Board initialization already performed by board_late_initialize() */

  return OK;
#else
  /* Perform board-specific initialization */

  return esp_bringup();
#endif
}
#endif /* CONFIG_BOARDCTL */
