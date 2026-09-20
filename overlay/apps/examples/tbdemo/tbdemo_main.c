/****************************************************************************
 * apps/examples/tbdemo/tbdemo_main.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * DeskMesh gateway main screen (single static page -- the demo-switch
 * feature was removed: spawning/switching at runtime reproducibly froze
 * this board; see P4X_OPENVELA_PORTING_RECORD.md section 9).
 *
 * Design rules that keep this board alive (do not regress):
 *   - Native LVGL widgets only, NO full-screen canvas.  All runtime
 *     redraws are widget-sized partial updates; the only full-screen
 *     render is the initial one at boot, which is proven safe.
 *   - NO printf after LVGL init (64-byte console TX ring wedges and
 *     blocks the caller forever).  The heartbeat task owns the console.
 *   - Touch comes from the kernel GT911 driver via /dev/input0 with an
 *     own LVGL indev (single reader, O_NONBLOCK).
 *
 ****************************************************************************/

#include <nuttx/config.h>

#include <sys/types.h>
#include <sys/ioctl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <nuttx/ioexpander/gpio.h>
#include <nuttx/input/touchscreen.h>

#include <sched.h>

#include <lvgl/lvgl.h>

/****************************************************************************
 * Pre-processor Definitions
 ****************************************************************************/

/* BOOT button (GPIO35 via /dev/gpio2, active low) toggles the iron */

#define KEY_DEV_PATH  "/dev/gpio2"
#define KEY_DEBOUNCE  30          /* main-loop iterations */

#define HEART_DEV     "/dev/temperature"

/* Device simulation */

#define IRON_SETPOINT     350
#define PLATE_SETPOINT    150
#define AMBIENT_TEMP_X10  280     /* 28.0 C */

/* Console probe states */

#define CON_UNKNOWN   0
#define CON_OK        1
#define CON_WEDGED    2
#define CON_RECOVERED 3

#define HB_PRIORITY   80
#define HB_STACKSIZE  2048
#define HB_INTERVAL_S 2
#define HB_CHUNK      32
#define HB_LINE_MAX   56

/* UI geometry (1024x600) */

#define UI_W          1024
#define UI_H          600
#define HDR_H         56
#define CARD_Y        68
#define CARD_H        470
#define CARD_W        320
#define CARD1_X       16
#define CARD2_X       352
#define CARD3_X       688
#define BAR_Y         552

/* Palette */

#define COL_BG        0x0e1116
#define COL_CARD      0x1a2028
#define COL_CARD_BD   0x2a3440
#define COL_BAR_BG    0x0a0d10
#define COL_TEXT      0xe8edf2
#define COL_DIM       0x8a97a5
#define COL_ACCENT    0x38bdf8
#define COL_HOT       0xf97316
#define COL_OK        0x22c55e
#define COL_OFF       0x6b7684

/****************************************************************************
 * Device model (temperatures stored in 0.1 C units)
 ****************************************************************************/

struct dev_model_s
{
  bool on;
  int  temp_x10;
  int  setpoint;
  int  watts;
  bool ui_on;        /* last state pushed to the UI */
  int  ui_temp_x10;  /* last temperature pushed to the UI */
};

static struct dev_model_s g_iron =
  { true, AMBIENT_TEMP_X10, IRON_SETPOINT, 0, false, 0 };
static struct dev_model_s g_plate =
  { true, AMBIENT_TEMP_X10, PLATE_SETPOINT, 0, false, 0 };
static int                g_chip_x10 = AMBIENT_TEMP_X10;

/* Shared switch request -- kept defined for the tbswitch helper binary,
 * but THIS build renders a single page and deliberately ignores it. */

volatile int g_tbdemo_switch_req = -1;

/* Diagnostics shared with the heartbeat task */

static volatile uint32_t g_loops;      /* main-loop iterations */
static volatile uint32_t g_touchcnt;   /* indev samples seen */
static volatile int      g_con_state = CON_UNKNOWN;
static volatile uint32_t g_hbticks;
static int               g_hb_started;

static volatile uint32_t g_lvlogcnt;   /* LVGL logs silenced into a counter */

static lv_point_t g_lasttouch = { -1, -1 };
static int g_dotx = -100;
static int g_doty = -100;

static int g_indevfd = -1;
static lv_indev_state_t g_touch_state = LV_INDEV_STATE_RELEASED;

/* UI objects touched by the periodic updater (main thread only) */

static lv_obj_t *g_lbl_iron_temp;
static lv_obj_t *g_lbl_iron_state;
static lv_obj_t *g_lbl_iron_w;
static lv_obj_t *g_bar_iron;
static lv_obj_t *g_btn_iron;
static lv_obj_t *g_lbl_iron_btn;

static lv_obj_t *g_lbl_plate_temp;
static lv_obj_t *g_lbl_plate_state;
static lv_obj_t *g_lbl_plate_w;
static lv_obj_t *g_bar_plate;
static lv_obj_t *g_btn_plate;
static lv_obj_t *g_lbl_plate_btn;

static lv_obj_t *g_lbl_chip;
static lv_obj_t *g_lbl_clock;
static lv_obj_t *g_lbl_bar;
static lv_obj_t *g_touchdot;      /* crosshair at last touch (mapping check) */

static int g_tempfd = -1;
static int g_keyfd = -1;
static int g_key_last = 1;

/****************************************************************************
 * Console heartbeat (unchanged contract: probe with FIONWRITE, write only
 * into a fully drained ring, chunked so it can never block)
 ****************************************************************************/

static int heartbeat_main(int argc, FAR char *argv[])
{
  int cfd;
  int last_pending = 0;
  int stuck = 0;
  char line[HB_LINE_MAX];
  int len = 0;
  int off = 0;

  cfd = open("/dev/console", O_WRONLY);
  if (cfd < 0)
    {
      g_con_state = CON_UNKNOWN;
    }

  for (; ; )
    {
      if (cfd >= 0)
        {
          int pending = -1;

          if (ioctl(cfd, FIONWRITE, (unsigned long)&pending) < 0)
            {
              pending = -1;
            }

          if (pending == 0)
            {
              if (g_con_state == CON_WEDGED)
                {
                  g_con_state = CON_RECOVERED;
                }
              else if (g_con_state != CON_RECOVERED)
                {
                  g_con_state = CON_OK;
                }

              stuck = 0;

              if (off == 0)
                {
                  struct timespec ts;

                  clock_gettime(CLOCK_MONOTONIC, &ts);
                  len = snprintf(line, sizeof(line),
                                 "HB up=%lds lp=%lu tc=%lu\n",
                                 (long)ts.tv_sec,
                                 (unsigned long)g_loops,
                                 (unsigned long)g_touchcnt);
                  if (len < 0 || len >= (int)sizeof(line))
                    {
                      len = sizeof(line) - 1;
                    }
                }

              {
                int chunk = len - off;

                if (chunk > HB_CHUNK)
                  {
                    chunk = HB_CHUNK;
                  }

                write(cfd, line + off, (size_t)chunk);
                off += chunk;
                if (off >= len)
                  {
                    off = 0;
                  }
              }
            }
          else if (pending > 0)
            {
              if (pending >= HB_CHUNK || pending == last_pending)
                {
                  stuck++;
                }
              else
                {
                  stuck = 0;
                }

              if (stuck >= 2)
                {
                  g_con_state = CON_WEDGED;
                }
            }

          last_pending = pending;
        }

      g_hbticks++;
      sleep(HB_INTERVAL_S);
    }

  return 0;
}

/****************************************************************************
 * LVGL log sink: count, never print (a wedged console would otherwise
 * block the main loop inside LVGL's first warning)
 ****************************************************************************/

static void lvlog_sink(lv_log_level_t level, const char *buf)
{
  (void)level;
  (void)buf;
  g_lvlogcnt++;
}

/****************************************************************************
 * Touch: own indev over the kernel GT911 driver (/dev/input0)
 ****************************************************************************/

static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
  struct touch_sample_s sample;
  ssize_t n;

  /* Always report the current state; LVGL needs it on every call */

  data->state = g_touch_state;

  n = read(g_indevfd, &sample, sizeof(sample));
  if (n == (ssize_t)sizeof(sample))
    {
      g_touchcnt++;

      if ((sample.point[0].flags & TOUCH_DOWN) != 0 ||
          (sample.point[0].flags & TOUCH_MOVE) != 0)
        {
          data->state = LV_INDEV_STATE_PRESSED;
          data->point.x = sample.point[0].x;
          data->point.y = sample.point[0].y;
          g_lasttouch.x = sample.point[0].x;
          g_lasttouch.y = sample.point[0].y;
          g_touch_state = LV_INDEV_STATE_PRESSED;
        }
      else if ((sample.point[0].flags & TOUCH_UP) != 0)
        {
          data->state = LV_INDEV_STATE_RELEASED;
          g_touch_state = LV_INDEV_STATE_RELEASED;
        }
    }

  (void)indev;
}

/****************************************************************************
 * UI helpers
 ****************************************************************************/

static lv_obj_t *make_card(lv_obj_t *parent, int x, const char *title)
{
  lv_obj_t *card = lv_obj_create(parent);

  lv_obj_set_pos(card, x, CARD_Y);
  lv_obj_set_size(card, CARD_W, CARD_H);
  lv_obj_set_style_bg_color(card, lv_color_hex(COL_CARD), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_border_color(card, lv_color_hex(COL_CARD_BD), 0);
  lv_obj_set_style_border_width(card, 1, 0);
  lv_obj_set_style_radius(card, 10, 0);
  lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *lbl = lv_label_create(card);
  lv_label_set_text(lbl, title);
  lv_obj_set_style_text_color(lbl, lv_color_hex(COL_ACCENT), 0);
  lv_obj_set_style_text_font(lbl, &lv_font_montserrat_20, 0);
  lv_obj_set_pos(lbl, 14, 10);

  return card;
}

static lv_obj_t *make_big_temp(lv_obj_t *card, int y)
{
  lv_obj_t *lbl = lv_label_create(card);

  lv_obj_set_pos(lbl, 14, y);
  lv_obj_set_style_text_color(lbl, lv_color_hex(COL_TEXT), 0);
  lv_obj_set_style_text_font(lbl, &lv_font_montserrat_28, 0);
  return lbl;
}

static lv_obj_t *make_dim_label(lv_obj_t *card, int x, int y, const char *txt)
{
  lv_obj_t *lbl = lv_label_create(card);

  lv_obj_set_pos(lbl, x, y);
  lv_label_set_text(lbl, txt);
  lv_obj_set_style_text_color(lbl, lv_color_hex(COL_DIM), 0);
  return lbl;
}

static lv_obj_t *make_bar(lv_obj_t *card, int y)
{
  lv_obj_t *bar = lv_bar_create(card);

  lv_obj_set_pos(bar, 14, y);
  lv_obj_set_size(bar, CARD_W - 28, 14);
  lv_bar_set_range(bar, 0, 100);
  lv_bar_set_value(bar, 0, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(bar, lv_color_hex(COL_BAR_BG), 0);
  lv_obj_set_style_bg_color(bar, lv_color_hex(COL_HOT), LV_PART_INDICATOR);
  return bar;
}

static lv_obj_t *make_power_btn(lv_obj_t *card, int y,
                                lv_event_cb_t cb,
                                lv_obj_t **lbl_out)
{
  lv_obj_t *btn = lv_obj_create(card);

  lv_obj_set_pos(btn, 14, y);
  lv_obj_set_size(btn, 140, 52);
  lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(btn, LV_OBJ_FLAG_SCROLL_ON_FOCUS);
  lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);      /* no inner sliding */
  lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLL_ELASTIC);
  lv_obj_set_style_bg_color(btn, lv_color_hex(COL_OK), 0);
  lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(btn, 8, 0);
  lv_obj_set_style_border_width(btn, 0, 0);

  lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);

  *lbl_out = lv_label_create(btn);
  lv_obj_set_style_text_color(*lbl_out, lv_color_hex(0x08110a), 0);
  lv_obj_set_style_text_font(*lbl_out, &lv_font_montserrat_20, 0);
  lv_label_set_text(*lbl_out, "POWER ON");
  lv_obj_center(*lbl_out);

  return btn;
}

/****************************************************************************
 * Device state <-> UI sync (called from the main thread only)
 ****************************************************************************/

static void sync_device(struct dev_model_s *d,
                        lv_obj_t *temp_lbl, lv_obj_t *state_lbl,
                        lv_obj_t *w_lbl, lv_obj_t *bar,
                        lv_obj_t *btn, lv_obj_t *btn_lbl,
                        const char *name)
{
  char buf[48];

  /* Push to the UI only when something actually changed: every skipped
   * update is display bandwidth saved (the DSI path is the fragile one
   * on this board). */

  if (d->temp_x10 == d->ui_temp_x10 && d->on == d->ui_on)
    {
      return;
    }

  d->ui_temp_x10 = d->temp_x10;
  d->ui_on = d->on;

  snprintf(buf, sizeof(buf), "%d.%d C", d->temp_x10 / 10, d->temp_x10 % 10);
  lv_label_set_text(temp_lbl, buf);

  snprintf(buf, sizeof(buf), "SET %d C   %d W",
           d->setpoint, d->on ? d->watts : 0);
  lv_label_set_text(w_lbl, buf);

  if (d->on)
    {
      lv_label_set_text(state_lbl, "HEATING");
      lv_obj_set_style_text_color(state_lbl, lv_color_hex(COL_HOT), 0);
      lv_label_set_text(btn_lbl, "POWER OFF");
      lv_obj_set_style_bg_color(btn, lv_color_hex(COL_OFF), 0);
      lv_obj_set_style_text_color(btn_lbl, lv_color_hex(COL_TEXT), 0);
    }
  else
    {
      lv_label_set_text(state_lbl, "STANDBY");
      lv_obj_set_style_text_color(state_lbl, lv_color_hex(COL_DIM), 0);
      lv_label_set_text(btn_lbl, "POWER ON");
      lv_obj_set_style_bg_color(btn, lv_color_hex(COL_OK), 0);
      lv_obj_set_style_text_color(btn_lbl, lv_color_hex(0x08110a), 0);
    }

  /* Temp progress toward setpoint, 0..100 */

  int span = d->setpoint * 10 - AMBIENT_TEMP_X10;
  int prog = 0;

  if (span > 0)
    {
      prog = (d->temp_x10 - AMBIENT_TEMP_X10) * 100 / span;
      if (prog < 0)   prog = 0;
      if (prog > 100) prog = 100;
    }

  lv_bar_set_value(bar, prog, LV_ANIM_OFF);

  (void)name;
}

static void iron_btn_cb(lv_event_t *e)
{
  g_iron.on = !g_iron.on;
  sync_device(&g_iron, g_lbl_iron_temp, g_lbl_iron_state,
              g_lbl_iron_w, g_bar_iron, g_btn_iron, g_lbl_iron_btn,
              "iron");
}

static void plate_btn_cb(lv_event_t *e)
{
  g_plate.on = !g_plate.on;
  sync_device(&g_plate, g_lbl_plate_temp, g_lbl_plate_state,
              g_lbl_plate_w, g_bar_plate, g_btn_plate, g_lbl_plate_btn,
              "plate");
}

/* Simulate one 0.5 s step: first-order approach to the setpoint */

static void step_device(struct dev_model_s *d)
{
  int target_x10 = (d->on ? d->setpoint : 30) * 10;
  int delta = target_x10 - d->temp_x10;

  /* ~12% per step plus 0.4 C quantised jitter when near the target */

  d->temp_x10 += delta / 8;
  if (d->temp_x10 < target_x10 - 4 && d->on)
    {
      d->temp_x10 += 4;
    }

  if (d->on)
    {
      int err = target_x10 - d->temp_x10;
      if (err < 0) err = -err;
      d->watts = 20 + err / 6;      /* more power when further away */
      if (d->watts > 80) d->watts = 80;
    }
  else
    {
      d->watts = 0;
    }
}

/****************************************************************************
 * Public Functions
 ****************************************************************************/

int tbdemo_main(int argc, FAR char *argv[])
{
  lv_nuttx_dsc_t info;
  lv_nuttx_result_t result;
  lv_indev_t *touch;
  uint32_t tick = 0;

  (void)argc;
  (void)argv;

  if (lv_is_initialized())
    {
      return 1;
    }

  /* Start the console heartbeat before anything else */

  if (!g_hb_started)
    {
      g_hb_started = 1;
      task_create("tbheart", HB_PRIORITY, HB_STACKSIZE,
                  heartbeat_main, (FAR char * const *)NULL);
    }

  lv_init();
  lv_log_register_print_cb(lvlog_sink);

  /* Open peripherals up front (console prints are still safe here) */

  g_indevfd = open("/dev/input0", O_RDONLY | O_NONBLOCK);
  printf("tbdemo: input0 fd=%d\n", g_indevfd);

  g_tempfd = open(HEART_DEV, O_RDONLY);
  printf("tbdemo: %s fd=%d\n", HEART_DEV, g_tempfd);

  g_keyfd = open(KEY_DEV_PATH, O_RDONLY);
  printf("tbdemo: %s fd=%d\n", KEY_DEV_PATH, g_keyfd);

  lv_nuttx_dsc_init(&info);
  info.fb_path = "/dev/fb0";
  info.input_path = NULL;           /* own indev below */

  lv_nuttx_init(&info, &result);
  if (!result.disp)
    {
      printf("tbdemo: display init failed\n");
      return 1;
    }

  /* NO console output past this point */

  lv_obj_t *root = lv_screen_active();
  lv_obj_set_style_bg_color(root, lv_color_hex(COL_BG), 0);
  lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);

  /* ---- Header ---- */

  lv_obj_t *hdr = lv_obj_create(root);
  lv_obj_set_pos(hdr, 0, 0);
  lv_obj_set_size(hdr, UI_W, HDR_H);
  lv_obj_set_style_bg_color(hdr, lv_color_hex(COL_BAR_BG), 0);
  lv_obj_set_style_bg_opa(hdr, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(hdr, 0, 0);
  lv_obj_set_style_radius(hdr, 0, 0);
  lv_obj_clear_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *t = lv_label_create(hdr);
  lv_label_set_text(t, "DeskMesh  Debug Gateway");
  lv_obj_set_style_text_color(t, lv_color_hex(COL_TEXT), 0);
  lv_obj_set_style_text_font(t, &lv_font_montserrat_24, 0);
  lv_obj_set_pos(t, 16, 14);

  t = lv_label_create(hdr);
  lv_label_set_text(t, "BLE: --");
  lv_obj_set_style_text_color(t, lv_color_hex(COL_DIM), 0);
  lv_obj_set_pos(t, 760, 18);

  t = lv_label_create(hdr);
  lv_label_set_text(t, "WiFi: --");
  lv_obj_set_style_text_color(t, lv_color_hex(COL_DIM), 0);
  lv_obj_set_pos(t, 880, 18);

  /* ---- Card 1: soldering iron ---- */

  lv_obj_t *card = make_card(root, CARD1_X, "Soldering Iron  T12");

  g_lbl_iron_temp = make_big_temp(card, 44);
  make_dim_label(card, 190, 62, "C");
  g_bar_iron = make_bar(card, 100);
  g_lbl_iron_w = make_dim_label(card, 14, 128, "SET 350 C   0 W");
  g_lbl_iron_state = make_dim_label(card, 14, 152, "HEATING");
  g_btn_iron = make_power_btn(card, 190, iron_btn_cb, &g_lbl_iron_btn);

  make_dim_label(card, 14, 260, "Voice: mic pending (M4)");
  make_dim_label(card, 14, 284, "BLE: link pending (M2)");

  /* ---- Card 2: heating plate ---- */

  card = make_card(root, CARD2_X, "Heating Plate");

  g_lbl_plate_temp = make_big_temp(card, 44);
  make_dim_label(card, 190, 62, "C");
  g_bar_plate = make_bar(card, 100);
  g_lbl_plate_w = make_dim_label(card, 14, 128, "SET 150 C   0 W");
  g_lbl_plate_state = make_dim_label(card, 14, 152, "HEATING");
  g_btn_plate = make_power_btn(card, 190, plate_btn_cb, &g_lbl_plate_btn);

  make_dim_label(card, 14, 260, "Linked to iron: idle");
  make_dim_label(card, 14, 284, "Alarm @ 180 C");

  /* ---- Card 3: gateway itself ---- */

  card = make_card(root, CARD3_X, "Gateway");

  make_dim_label(card, 14, 44, "On-board temperature");
  g_lbl_chip = make_big_temp(card, 66);
  make_dim_label(card, 190, 84, "C");

  make_dim_label(card, 14, 130, "Uptime");
  g_lbl_clock = make_big_temp(card, 152);
  make_dim_label(card, 190, 170, "h:m:s");

  make_dim_label(card, 14, 220, "MCU: ESP32-P4 (openvela)");
  make_dim_label(card, 14, 244, "RF : ESP32-C6 (esp-hosted)");
  make_dim_label(card, 14, 268, "GUI: LVGL 9.2 @ MIPI-DSI");

  /* ---- Bottom status bar ---- */

  lv_obj_t *bar = lv_obj_create(root);
  lv_obj_set_pos(bar, 0, BAR_Y);
  lv_obj_set_size(bar, UI_W, UI_H - BAR_Y);
  lv_obj_set_style_bg_color(bar, lv_color_hex(COL_BAR_BG), 0);
  lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(bar, 0, 0);
  lv_obj_set_style_radius(bar, 0, 0);
  lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

  g_lbl_bar = lv_label_create(bar);
  lv_obj_set_style_text_color(g_lbl_bar, lv_color_hex(COL_DIM), 0);
  lv_label_set_text(g_lbl_bar, "deskmesh ready");
  lv_obj_set_pos(g_lbl_bar, 12, 14);

  /* Touch marker: shows where LVGL thinks the finger is; used to verify
   * the panel<->touch coordinate mapping on-site. */

  g_touchdot = lv_obj_create(root);
  lv_obj_set_size(g_touchdot, 14, 14);
  lv_obj_set_style_radius(g_touchdot, 7, 0);
  lv_obj_set_style_bg_color(g_touchdot, lv_color_hex(0xff3b30), 0);
  lv_obj_set_style_bg_opa(g_touchdot, LV_OPA_70, 0);
  lv_obj_set_style_border_width(g_touchdot, 0, 0);
  lv_obj_clear_flag(g_touchdot, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_clear_flag(g_touchdot, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_pos(g_touchdot, -100, -100);

  /* ---- Touch indev (kernel GT911 driver) ---- */

  touch = lv_indev_create();
  lv_indev_set_type(touch, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(touch, touch_read_cb);
  lv_indev_set_display(touch, result.disp);

  /* Render everything once (the proven-safe boot-time full render) */

  lv_obj_invalidate(root);

  /* Main loop: 10 ms tick; UI refresh every 50 ticks (0.5 s) */

  for (; ; )
    {
      /* BOOT key: falling edge toggles the iron (hands-free demo moment) */

      if (g_keyfd >= 0)
        {
          int value = 1;

          if (ioctl(g_keyfd, GPIOC_READ, (unsigned long)&value) == 0)
            {
              int level = (value == 0) ? 0 : 1;

              if (level == 0 && g_key_last == 1)
                {
                  g_iron.on = !g_iron.on;
                }

              g_key_last = level;
            }
        }

      g_loops++;
      tick++;

      /* Device simulation + UI push: every 1.5 s.  The cadence is a
       * deliberate trade: each LVGL refresh cycle writes the PSRAM
       * framebuffer, and sustained write pressure is the prime suspect
       * for the DSI/panel stall (freezes after ~8 min at 2 Hz). */

      if ((tick % 150) == 0)
        {
          char buf[64];
          lv_mem_monitor_t mon;

          step_device(&g_iron);
          step_device(&g_plate);

          sync_device(&g_iron, g_lbl_iron_temp, g_lbl_iron_state,
                      g_lbl_iron_w, g_bar_iron, g_btn_iron,
                      g_lbl_iron_btn, "iron");
          sync_device(&g_plate, g_lbl_plate_temp, g_lbl_plate_state,
                      g_lbl_plate_w, g_bar_plate, g_btn_plate,
                      g_lbl_plate_btn, "plate");

          if (g_touchdot != NULL &&
              (g_lasttouch.x != g_dotx || g_lasttouch.y != g_doty))
            {
              g_dotx = g_lasttouch.x;
              g_doty = g_lasttouch.y;
              lv_obj_set_pos(g_touchdot, g_dotx - 7, g_doty - 7);
            }

          if ((g_tempfd >= 0) && (tick % 300) == 0)
            {
              float celsius = 0.0f;

              if (read(g_tempfd, &celsius, sizeof(celsius)) == 0)
                {
                  g_chip_x10 = (int)(celsius * 10);
                }

              snprintf(buf, sizeof(buf), "%d.%d",
                       g_chip_x10 / 10, g_chip_x10 % 10);
              lv_label_set_text(g_lbl_chip, buf);
            }

          if ((tick % 300) == 150)
            {
              struct timespec ts;
              const char *cons;
              long ups;

              clock_gettime(CLOCK_MONOTONIC, &ts);
              ups = ts.tv_sec;

              switch (g_con_state)
                {
                case CON_OK:
                  cons = "ok";
                  break;
                case CON_WEDGED:
                  cons = "wedge";
                  break;
                case CON_RECOVERED:
                  cons = "recov";
                  break;
                default:
                  cons = "?";
                  break;
                }

              lv_mem_monitor(&mon);

              snprintf(buf, sizeof(buf), "%02ld:%02ld:%02ld",
                       ups / 3600, (ups / 60) % 60, ups % 60);
              lv_label_set_text(g_lbl_clock, buf);

              snprintf(buf, sizeof(buf),
                       "up:%lds lp:%lu con:%s tc:%lu m:%du%% f:%du%% "
                       "touch:(%d,%d)",
                       ups,
                       (unsigned long)g_loops,
                       cons,
                       (unsigned long)g_touchcnt,
                       (unsigned)mon.used_pct,
                       (unsigned)mon.frag_pct,
                       g_lasttouch.x, g_lasttouch.y);
              lv_label_set_text(g_lbl_bar, buf);
            }
        }

      lv_timer_handler();
      usleep(10 * 1000);
    }

  return OK;
}
