/****************************************************************************
 * apps/examples/tbswitch/tbswitch_main.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Tiny demo-switch helper for tbdemo.  Spawning a second 32 KB-stack tbdemo
 * at runtime reproducibly freezes the ESP32-P4 board (works at boot when the
 * heap is fresh, dies once LVGL has fragmented it); this builtin needs only
 * 2 KB: it writes the shared request variable and exits.
 *
 ****************************************************************************/

#include <nuttx/config.h>

#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <stdio.h>
#include <unistd.h>

/* Keep in sync with tbdemo_main.c */

#define MODE_PAINT 1

/* tbdemo's shared switch request (flat build: single address space) */

extern volatile int g_tbdemo_switch_req;

/* Same gated console write as tbdemo: only when the TX ring is drained. */

static void gated_print(const char *s)
{
  static int gfd = -1;
  int pending;

  if (gfd < 0)
    {
      gfd = open("/dev/console", O_WRONLY);
    }

  if (gfd < 0)
    {
      return;
    }

  if (ioctl(gfd, FIONWRITE, (unsigned long)&pending) < 0 || pending != 0)
    {
      return;
    }

  write(gfd, s, strlen(s));
}

int main(int argc, FAR char *argv[])
{
  int mode = 0; /* grid */

  if (argc > 1 && strcmp(argv[1], "paint") == 0)
    {
      mode = MODE_PAINT;
    }

  /* Let NSH's line-edit echo burst drain so the markers cannot be gated
   * out by a busy ring. */

  usleep(300 * 1000);

  gated_print("TSW");
  g_tbdemo_switch_req = mode;
  gated_print("TSX");
  return 0;
}
