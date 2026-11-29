/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-FileCopyrightText: 2026 Tom Bolger */
/* SPDX-License-Identifier: Apache-2.0 */

#include "../../include/pebble-pill-menu.h"

#include <pebble.h>

#if PBL_ROUND

#include <string.h>

// Geometry of the PebbleOS round action menu on a 260 px screen, scaled to the display.
#define SCALE(v) ((v) * PBL_DISPLAY_WIDTH / 260)

#define CENTER_X      (PBL_DISPLAY_WIDTH / 2)
#define CENTER_Y      (PBL_DISPLAY_HEIGHT / 2)
#define SCREEN_RADIUS (PBL_DISPLAY_WIDTH / 2)

// The circle the menu settles into: the round notification banner's circle, turned a quarter
// round so it hangs off the left edge, with the icon where the banner has it.
#define BUBBLE_RADIUS     SCALE(140)
#define BUBBLE_CENTER_X   (-SCALE(81))
#define BUBBLE_ICON_INSET SCALE(118)
// Without an origin, a small circle grows in from just above the screen.
#define HIDDEN_START_RADIUS SCALE(14)
#define HIDDEN_START_Y      (-HIDDEN_START_RADIUS - 2)

//! The first row starts this many rows above the centre, and the last stops as many below it
#define EDGE_ROWS 2

//! A row is this much taller than its font's size, its pill this much shorter than the row
#define ROW_PADDING      14
#define ROW_PILL_PADDING 6
#define TEXT_LEFT        (BUBBLE_CENTER_X + BUBBLE_RADIUS + 8)
#define TEXT_RIGHT       (PBL_DISPLAY_WIDTH - 10)
#define ROW_EDGE_GAP     8
#define ROW_MIN_WIDTH    60
// A tap this far left of the text column still picks a row.
#define TAP_SLACK_PX 10

//! A shape with corners this round or more is filled a scanline at a time
#define LARGE_SHAPE_RADIUS 64
//! The row's content is clipped to the morphing shape in this many bands
#define CONTENT_BANDS 6
//! The most the origin's content snapshot takes
#define SNAPSHOT_MAX_BYTES (32 * 1024)
//! A menu's pill is this much shorter than its row, at the top and at the bottom
#define PILL_INSET_Y 3

#define OPEN_MS         320
#define GLIDE_MS        150
#define CLICK_REPEAT_MS 100
#define MAX_DEPTH       4
//! Thin levels have this many items to a row
#define GRID_COLUMNS 3

#define MIN(a, b)        (((a) < (b)) ? (a) : (b))
#define MAX(a, b)        (((a) > (b)) ? (a) : (b))
#define CLAMP(v, lo, hi) MIN(MAX((v), (lo)), (hi))
#define ABS(v)           (((v) < 0) ? -(v) : (v))

struct PillMenuItem {
  const char *label;
  PillMenuPerformActionCb perform_action;
  void *action_data;
  PillMenuLevel *next_level;
};

struct PillMenuLevel {
  PillMenuLevel *parent_level;
  uint16_t max_items;
  uint16_t num_items;
  uint16_t default_selected_item;
  uint8_t display_mode;
  PillMenuItem items[];
};

typedef struct {
  GFont font;
  int16_t points;
} PillFont;

struct PillMenu {
  PillMenuConfig config;
  Window *window;
  Layer *layer;
  GRect root_bounds;
  bool started;
  bool open;
  bool closing;
  //! Closing from all the way open, it lands with the bounce it opened with
  bool closing_bounces;
  bool from_origin;
  bool frozen;
  bool performing;
  bool closed_while_performing;
  const PillMenuItem *performed_item;
  Window *result_window;

  GColor color;
  GColor text_color;
  GColor background;
  GColor foreground;
  PillFont font;
  PillFont small_font;
  int16_t row_height;
  ClickConfigProvider window_click_config;
  void *window_click_context;

  GDrawCommandImage *icon;
  GDrawCommandImage *scaled_icon;
  //! A bitmap icon: a tinted copy of the app's, and the copy it is scaled into, sharing its palette
  GBitmap *bitmap_icon;
  GBitmap *scaled_bitmap;

  const PillMenuLevel *levels[MAX_DEPTH];
  uint16_t selected[MAX_DEPTH];
  uint8_t depth;
  // How wide each label of the level shown is at the large size, -1 until first drawn
  int16_t *label_widths;

  // Out of an origin: its shape, and its content as it was on screen, clear where there is none
  PillMenuShape pill;
  GRect row;
  GColor8 *content;
  //! The part of the origin on screen, which the content holds
  GRect snap;
  //! The window's background beside the origin, to hide the origin as the window slides away
  GColor cover;
  // Without one: the circle it starts as, in polar form around the screen centre
  int32_t angle;
  int32_t distance;
  int32_t radius;

  Animation *motion;
  int32_t progress; // 0..1000, linear in time; eased when drawing
  int32_t motion_from;
  int32_t motion_to;

  Animation *glide;
  int32_t list_pos;
  int32_t glide_from;
  int32_t glide_to;

#if PBL_TOUCH
  Recognizer *tap;
  Recognizer *pan;
  Recognizer *swipe;
  int16_t drag_rows_applied;
#endif
};

// Recognizers carry no context, so the open menu is kept here.
static PillMenu *s_menu;

// ---------------------------------------------------------------------------------------------
// Helpers

static int32_t prv_lerp(int32_t from, int32_t to, int32_t e) {
  return from + (((to - from) * e) / 1000);
}

//! floor(sqrt(x)), one result bit per step
static uint32_t prv_sqrt_u32(uint32_t x) {
  if (x == 0) {
    return 0;
  }
  uint32_t res = 0;
  uint32_t bit = 1u << ((31 - __builtin_clz(x)) & ~1);
  while (bit != 0) {
    if (x >= res + bit) {
      x -= res + bit;
      res = (res >> 1) + bit;
    } else {
      res >>= 1;
    }
    bit >>= 2;
  }
  return res;
}

//! The firmware's integer_sqrt, which keeps Newton's result at (r + 1)^2 - 1
static int32_t prv_isqrt(int64_t x) {
  if (x <= 0) {
    return 0;
  }
  const uint32_t r = prv_sqrt_u32((uint32_t)x);
  if ((uint64_t)x != ((uint64_t)r * r) + (2u * r)) {
    return (int32_t)r;
  }
  uint32_t last = 0x3fff;
  for (int i = 0; (last > 0) && (i < 15); i++) {
    last = (((uint32_t)x / last) + last) / 2;
  }
  return (int32_t)last;
}

//! Ease out overshooting a little and settling back, for time \a t in thousandths
static int32_t prv_ease_out_overshoot(int32_t t) {
  const int64_t u = t - 1000;
  const int64_t u2 = u * u / 1000;
  const int64_t u3 = u2 * u / 1000;
  return (int32_t)(1000 + (2200 * u3) / 1000 + (1200 * u2) / 1000);
}

//! How far the opening has gone, eased, in thousandths: past 1000 as it overshoots, and closing
//! from all the way open, past 0 as it lands
static int32_t prv_eased(PillMenu *menu) {
  if (menu->closing_bounces) {
    return 1000 - prv_ease_out_overshoot(1000 - menu->progress);
  }
  return prv_ease_out_overshoot(menu->progress);
}

static const PillMenuLevel *prv_level(PillMenu *menu) {
  return menu->levels[menu->depth - 1];
}

static uint16_t prv_count(PillMenu *menu) {
  return prv_level(menu)->num_items;
}

static uint16_t prv_selected(PillMenu *menu) {
  return menu->selected[menu->depth - 1];
}

static bool prv_accepts_input(PillMenu *menu) {
  return menu && menu->open && menu->started && !menu->closing && !menu->frozen;
}

static PillMenuShape prv_bubble(void) {
  return (PillMenuShape){
    .box = GRect(BUBBLE_CENTER_X - BUBBLE_RADIUS, CENTER_Y - BUBBLE_RADIUS, 2 * BUBBLE_RADIUS,
                 2 * BUBBLE_RADIUS),
    .radius = BUBBLE_RADIUS,
  };
}

//! The shape \a progress thousandths of the way from \a from to \a to; past either end it keeps
//! its size and only its centre carries on
static PillMenuShape prv_morph(const PillMenuShape *from, const PillMenuShape *to,
                               int32_t progress) {
  const int32_t m = CLAMP(progress, 0, 1000);
  const GRect *a = &from->box;
  const GRect *b = &to->box;
  const int16_t w = (int16_t)MAX(prv_lerp(a->size.w, b->size.w, m), 2);
  const int16_t h = (int16_t)MAX(prv_lerp(a->size.h, b->size.h, m), 2);
  const int32_t center_x =
      prv_lerp(a->origin.x + (a->size.w / 2), b->origin.x + (b->size.w / 2), progress);
  const int32_t center_y =
      prv_lerp(a->origin.y + (a->size.h / 2), b->origin.y + (b->size.h / 2), progress);
  const int32_t radius = prv_lerp(from->radius, to->radius, m);
  return (PillMenuShape){
    .box = GRect(center_x - (w / 2), center_y - (h / 2), w, h),
    .radius = (uint16_t)CLAMP(radius, 0, MIN(w, h) / 2),
  };
}

//! Scroll position of the rows with \a selected selected: the selection walks down to the
//! middle, the list then scrolls under it and stops with the last row EDGE_ROWS below the middle
static int32_t prv_list_scroll(uint16_t selected, uint16_t count, int16_t row_h) {
  const int32_t max_scroll = MAX(((int32_t)count - 1 - (2 * EDGE_ROWS)) * row_h, 0);
  const int32_t target = MAX(((int32_t)selected - EDGE_ROWS) * row_h, 0);
  return MIN(target, max_scroll);
}

static bool prv_inside(const PillMenuShape *shape, int32_t x, int32_t y, int32_t inset) {
  const GRect *b = &shape->box;
  const int32_t x0 = b->origin.x + inset;
  const int32_t y0 = b->origin.y + inset;
  const int32_t x1 = b->origin.x + b->size.w - inset;
  const int32_t y1 = b->origin.y + b->size.h - inset;
  if ((x < x0) || (x >= x1) || (y < y0) || (y >= y1)) {
    return false;
  }
  const int32_t r = shape->radius - inset;
  if (r <= 0) {
    return true;
  }
  // In half pixels, from the centre of the pixel to the nearest corner's centre
  const int32_t px = (2 * x) + 1;
  const int32_t py = (2 * y) + 1;
  const int32_t dx = px - CLAMP(px, 2 * (x0 + r), 2 * (x1 - r));
  const int32_t dy = py - CLAMP(py, 2 * (y0 + r), 2 * (y1 - r));
  return ((dx * dx) + (dy * dy)) <= (4 * r * r);
}

// ---------------------------------------------------------------------------------------------
// Framebuffer

//! The firmware's 33% blend of one 2-bit channel of \a s over \a d, as a table of 16
static uint32_t prv_blend_channel(uint32_t s, uint32_t d) {
  static const uint32_t s_table = 0xE9A5A490; // (s * 4 + d) -> 2 bits
  return (s_table >> (2 * ((s * 4) + d))) & 3;
}

//! gcolor_blend of \a src over \a dst with factor \a a of 0..3
static GColor8 prv_blend(GColor8 src, GColor8 dst, uint8_t a) {
  if (a == 0) {
    return dst;
  }
  if (a == 3) {
    return src;
  }
  uint8_t out = 0xc0;
  for (int i = 0; i < 3; i++) {
    const uint32_t s = (src.argb >> (2 * i)) & 3;
    const uint32_t d = (dst.argb >> (2 * i)) & 3;
    out |= (uint8_t)(((a == 1) ? prv_blend_channel(s, d) : prv_blend_channel(d, s)) << (2 * i));
  }
  return (GColor8){.argb = out};
}

//! A horizontal line from \a x1 to \a x2 in eighths of a pixel, with blended ends, as the
//! firmware draws one
static void prv_hline(GBitmap *fb, GRect clip, int16_t y, int32_t x1, int32_t x2, GColor8 color) {
  if ((y < clip.origin.y) || (y >= clip.origin.y + clip.size.h)) {
    return;
  }
  const int32_t min_valid = clip.origin.x;
  const int32_t max_valid = clip.origin.x + clip.size.w - 1;
  if ((x1 >> 3) < min_valid) {
    x1 = min_valid << 3;
  }
  if ((x2 >> 3) > max_valid) {
    x2 = max_valid << 3;
  }
  if ((x2 >> 3) >= max_valid) {
    x2 &= ~7;
  }
  const GBitmapDataRowInfo info = gbitmap_get_data_row_info(fb, (uint16_t)y);
  x1 = MAX(x1, info.min_x << 3);
  x2 = MIN(x2, info.max_x << 3);
  int32_t i1 = x1 >> 3;
  const int32_t i2 = x2 >> 3;
  if (i1 > i2) {
    return;
  }
  GColor8 *row = (GColor8 *)info.data;
  if (x1 & 7) {
    row[i1] = prv_blend(color, row[i1], (uint8_t)((8 - (x1 & 7)) * 3 / 7));
    i1++;
  }
  if (i2 - i1 + 1 > 0) {
    memset(&row[i1], color.argb, (size_t)(i2 - i1 + 1));
  }
  if (x2 & 7) {
    row[i2] = prv_blend(color, row[i2], (uint8_t)((x2 & 7) * 3 / 7));
  }
}

//! Fills a shape with corners LARGE_SHAPE_RADIUS round or more a scanline at a time, from where
//! its round ends cross each one, with blended ends: the round rect fill leaves steps there
static void prv_fill_large(GBitmap *fb, GRect clip, const PillMenuShape *shape, GColor8 color) {
  const GRect box = shape->box;
  const int32_t r_fixed = shape->radius * 8;
  const int32_t top_center = (box.origin.y * 8) + r_fixed;
  const int32_t bottom_center = ((box.origin.y + box.size.h) * 8) - r_fixed;
  const int16_t first = MAX(box.origin.y, clip.origin.y);
  const int16_t last = MIN(box.origin.y + box.size.h, clip.origin.y + clip.size.h);
  for (int16_t y = first; y < last; y++) {
    const int32_t row_center = (y * 8) + 4;
    int32_t dy = 0;
    if (row_center < top_center) {
      dy = top_center - row_center;
    } else if (row_center > bottom_center) {
      dy = row_center - bottom_center;
    }
    if (dy >= r_fixed) {
      continue;
    }
    const int32_t inset = r_fixed - prv_isqrt(((int64_t)r_fixed * r_fixed) - ((int64_t)dy * dy));
    const int32_t left = (box.origin.x * 8) + inset;
    const int32_t right = ((box.origin.x + box.size.w) * 8) - inset - 8;
    if (right >= left) {
      prv_hline(fb, clip, y, left, right, color);
    }
  }
}

//! The origin's content, \a shift to the left, inside \a band
static void prv_blit_content(PillMenu *menu, GBitmap *fb, GRect band, int16_t shift) {
  const GRect src = menu->snap;
  const int16_t x0 = MAX(band.origin.x, src.origin.x + shift);
  const int16_t x1 = MIN(band.origin.x + band.size.w, src.origin.x + src.size.w + shift);
  const int16_t y0 = MAX(band.origin.y, src.origin.y);
  const int16_t y1 = MIN(band.origin.y + band.size.h, src.origin.y + src.size.h);
  for (int16_t y = MAX(y0, 0); y < MIN(y1, PBL_DISPLAY_HEIGHT); y++) {
    const GBitmapDataRowInfo info = gbitmap_get_data_row_info(fb, (uint16_t)y);
    const GColor8 *in = &menu->content[(y - src.origin.y) * src.size.w];
    GColor8 *row = (GColor8 *)info.data;
    for (int16_t x = MAX(x0, info.min_x); x < MIN(x1, info.max_x + 1); x++) {
      const GColor8 c = in[x - shift - src.origin.x];
      if (c.argb != 0) {
        row[x] = c;
      }
    }
  }
}

//! Where \a menu_layer's highlight is on screen, as \a color runs through it
static bool prv_find_highlight(GBitmap *fb, MenuLayer *menu_layer, GColor8 color,
                               PillMenuShape *out) {
  Layer *layer = menu_layer_get_layer(menu_layer);
  const GPoint origin = layer_convert_point_to_screen(layer, GPointZero);
  const GSize size = layer_get_frame(layer).size;
  const int16_t mx0 = MAX(origin.x, 0);
  const int16_t mx1 = MIN(origin.x + size.w, PBL_DISPLAY_WIDTH) - 1;
  const int16_t my0 = MAX(origin.y, 0);
  const int16_t my1 = MIN(origin.y + size.h, PBL_DISPLAY_HEIGHT) - 1;
  const int16_t mid_y = (my0 + my1) / 2;
  if ((mx1 <= mx0) || (my1 <= my0)) {
    return false;
  }
#define PX(x, y)                                                                \
  ({                                                                            \
    const GBitmapDataRowInfo _i = gbitmap_get_data_row_info(fb, (uint16_t)(y)); \
    (((x) >= _i.min_x) && ((x) <= _i.max_x) && (_i.data[(x)] == color.argb));   \
  })
  // A run of the colour down a column, every few columns, nearest the middle
  int16_t top = -1;
  int16_t bottom = -1;
  int32_t best = INT32_MAX;
  for (int16_t x = mx0 + 3; x <= mx1; x += 6) {
    int16_t start = -1;
    for (int16_t y = my0; y <= my1 + 1; y++) {
      const bool hit = (y <= my1) && PX(x, y);
      if (hit && (start < 0)) {
        start = y;
      } else if (!hit && (start >= 0)) {
        const int16_t len = y - start;
        const int32_t distance = ABS(((start + y) / 2) - mid_y);
        if ((len >= 8) && (len <= (my1 - my0) / 2) &&
            ((distance < best) || ((distance == best) && (len > bottom - top)))) {
          best = distance;
          top = start;
          bottom = y;
        }
        start = -1;
      }
    }
  }
  if (top < 0) {
    return false;
  }
  // Its full height: every column's run through it, then its ends along its middle
  const int16_t run_top = top;
  const int16_t run_bottom = bottom;
  for (int16_t x = mx0; x <= mx1; x += 3) {
    for (int16_t y = run_top; y < run_bottom; y++) {
      if (PX(x, y)) {
        int16_t t = y;
        while ((t > my0) && PX(x, t - 1)) {
          t--;
        }
        top = MIN(top, t);
        break;
      }
    }
    for (int16_t y = run_bottom - 1; y >= run_top; y--) {
      if (PX(x, y)) {
        int16_t b = y + 1;
        while ((b <= my1) && PX(x, b)) {
          b++;
        }
        bottom = MAX(bottom, b);
        break;
      }
    }
  }
  const int16_t y = (top + bottom) / 2;
  int16_t left = mx0;
  while ((left < mx1) && !PX(left, y)) {
    left++;
  }
  int16_t right = mx1;
  while ((right > left) && !PX(right, y)) {
    right--;
  }
  const int16_t h = bottom - top;
  const int16_t w = right - left + 1;
  // Its corners: as round as where the colour starts along its top row says, a pill at most
  int16_t dx = 0;
  while ((dx < w / 2) && !PX(left + dx, top)) {
    dx++;
  }
  int16_t radius = 0;
  while ((radius < MIN(w, h) / 2) && ((radius - prv_isqrt(radius) + 1) < dx)) {
    radius++;
  }
  *out = (PillMenuShape){
    .box = GRect(left, top, w, h),
    .radius = (uint16_t)radius,
  };
#undef PX
  return true;
}

//! On the first frame, with the window at rest: where the origin is, and what it holds
static void prv_capture(PillMenu *menu, GContext *ctx) {
  GBitmap *fb = graphics_capture_frame_buffer(ctx);
  if (!fb) {
    menu->from_origin = false;
    return;
  }
  const GColor8 color = menu->color;
  if (!menu->from_origin && menu->config.menu_layer) {
    menu->from_origin = prv_find_highlight(fb, menu->config.menu_layer, color, &menu->pill);
  }
  if (menu->from_origin) {
    const GRect box = menu->pill.box;
    menu->row = GRect(box.origin.x, box.origin.y - PILL_INSET_Y, box.size.w,
                      box.size.h + (2 * PILL_INSET_Y));
    // Only what is on screen: a tall origin, such as a long message, may reach far past it
    GRect snap = box;
    grect_clip(&snap, &GRect(0, 0, PBL_DISPLAY_WIDTH, PBL_DISPLAY_HEIGHT));
    // and at most half the free heap, keeping the rows nearest its middle
    const int32_t budget = MIN((int32_t)heap_bytes_free() / 2, SNAPSHOT_MAX_BYTES);
    const int16_t rows = (snap.size.w > 0) ? (int16_t)MIN(snap.size.h, budget / snap.size.w) : 0;
    if (rows < snap.size.h) {
      const int16_t middle = MIN(MAX(box.origin.y + (box.size.h / 2), snap.origin.y + (rows / 2)),
                                 snap.origin.y + snap.size.h - ((rows + 1) / 2));
      snap.origin.y = middle - (rows / 2);
      snap.size.h = rows;
    }
    if ((snap.size.w > 0) && (snap.size.h > 0)) {
      menu->snap = snap;
      menu->content = malloc((size_t)snap.size.w * snap.size.h);
    }
  }
  if (menu->from_origin) {
    // The window's background next to the origin: the colour most of a few points there have
    const GRect b = menu->pill.box;
    const int16_t r = menu->pill.radius;
    const GPoint points[] = {
      GPoint(b.origin.x + r, b.origin.y + b.size.h + 1),
      GPoint(b.origin.x + b.size.w - 1 - r, b.origin.y + b.size.h + 1),
      GPoint(b.origin.x + r, b.origin.y - 2),
      GPoint(b.origin.x + b.size.w - 1 - r, b.origin.y - 2),
    };
    uint8_t seen[ARRAY_LENGTH(points)];
    int found = 0;
    for (unsigned i = 0; i < ARRAY_LENGTH(points); i++) {
      const GPoint p = points[i];
      if ((p.y < 0) || (p.y >= PBL_DISPLAY_HEIGHT)) {
        continue;
      }
      const GBitmapDataRowInfo info = gbitmap_get_data_row_info(fb, (uint16_t)p.y);
      if ((p.x >= info.min_x) && (p.x <= info.max_x) && (info.data[p.x] != color.argb)) {
        seen[found++] = info.data[p.x];
      }
    }
    int best = 0;
    for (int i = 0; i < found; i++) {
      int n = 0;
      for (int j = 0; j < found; j++) {
        n += (seen[j] == seen[i]);
      }
      if (n > best) {
        best = n;
        menu->cover.argb = seen[i];
      }
    }
  }
  if (menu->content) {
    const GRect box = menu->snap;
    GColor8 *out = menu->content;
    for (int16_t y = box.origin.y; y < box.origin.y + box.size.h; y++) {
      const GBitmapDataRowInfo info = gbitmap_get_data_row_info(fb, (uint16_t)y);
      for (int16_t x = box.origin.x; x < box.origin.x + box.size.w; x++, out++) {
        out->argb = 0;
        if ((x >= info.min_x) && (x <= info.max_x) && prv_inside(&menu->pill, x, y, 1) &&
            (info.data[x] != color.argb)) {
          out->argb = info.data[x];
        }
      }
    }
  }
  graphics_release_frame_buffer(ctx, fb);
}

// ---------------------------------------------------------------------------------------------
// Drawing

// ---------------------------------------------------------------------------------------------
// Bitmap icon

//! Bits per pixel of the formats a bitmap icon is copied and scaled in, 0 for the others
static uint8_t prv_bits_per_pixel(GBitmapFormat format) {
  switch (format) {
    case GBitmapFormat1BitPalette:
      return 1;
    case GBitmapFormat2BitPalette:
      return 2;
    case GBitmapFormat4BitPalette:
      return 4;
    case GBitmapFormat8Bit:
      return 8;
    default:
      return 0;
  }
}

//! Pixel \a x of a row, the first pixel in the most significant bits
static uint8_t prv_get_pixel(const uint8_t *row, int16_t x, uint8_t bpp) {
  if (bpp == 8) {
    return row[x];
  }
  const int16_t per_byte = 8 / bpp;
  const uint8_t shift = (uint8_t)(8 - (bpp * ((x % per_byte) + 1)));
  return (uint8_t)((row[x / per_byte] >> shift) & ((1 << bpp) - 1));
}

static void prv_set_pixel(uint8_t *row, int16_t x, uint8_t bpp, uint8_t value) {
  if (bpp == 8) {
    row[x] = value;
    return;
  }
  const int16_t per_byte = 8 / bpp;
  const uint8_t shift = (uint8_t)(8 - (bpp * ((x % per_byte) + 1)));
  const uint8_t mask = (uint8_t)(((1 << bpp) - 1) << shift);
  row[x / per_byte] = (uint8_t)((row[x / per_byte] & ~mask) | ((value << shift) & mask));
}

//! \a color in \a tint, keeping its alpha; as it is if \a tint is clear or it is transparent
static GColor8 prv_tinted(GColor8 color, GColor8 tint) {
  if (!(tint.argb & 0xc0) || !(color.argb & 0xc0)) {
    return color;
  }
  return (GColor8){.argb = (uint8_t)((color.argb & 0xc0) | (tint.argb & 0x3f))};
}

//! Copies the app's bitmap icon, tinted, and makes the copy it is scaled into
static void prv_prepare_bitmap_icon(PillMenu *menu) {
  GBitmap *source = menu->config.icon_bitmap;
  const GBitmapFormat format = gbitmap_get_format(source);
  const uint8_t bpp = prv_bits_per_pixel(format);
  if (!bpp) {
    return;
  }
  const GRect bounds = gbitmap_get_bounds(source);
  const GColor8 tint = menu->config.icon_tint;
  GColor8 *palette = NULL;
  if (format != GBitmapFormat8Bit) {
    const int colors = 1 << bpp;
    palette = malloc((size_t)colors * sizeof(GColor8));
    if (!palette) {
      return;
    }
    const GColor8 *from = gbitmap_get_palette(source);
    for (int i = 0; i < colors; i++) {
      palette[i] = prv_tinted(from[i], tint);
    }
    menu->bitmap_icon = gbitmap_create_blank_with_palette(bounds.size, format, palette, true);
    if (!menu->bitmap_icon) {
      free(palette);
      return;
    }
    menu->scaled_bitmap = gbitmap_create_blank_with_palette(bounds.size, format, palette, false);
  } else {
    menu->bitmap_icon = gbitmap_create_blank(bounds.size, format);
    menu->scaled_bitmap = gbitmap_create_blank(bounds.size, format);
  }
  if (!menu->bitmap_icon) {
    return;
  }
  const uint8_t *in = gbitmap_get_data(source);
  uint8_t *out = gbitmap_get_data(menu->bitmap_icon);
  const uint16_t in_stride = gbitmap_get_bytes_per_row(source);
  const uint16_t out_stride = gbitmap_get_bytes_per_row(menu->bitmap_icon);
  for (int16_t y = 0; y < bounds.size.h; y++) {
    const uint8_t *in_row = in + ((bounds.origin.y + y) * in_stride);
    uint8_t *out_row = out + (y * out_stride);
    for (int16_t x = 0; x < bounds.size.w; x++) {
      uint8_t value = prv_get_pixel(in_row, bounds.origin.x + x, bpp);
      if (!palette) {
        value = prv_tinted((GColor8){.argb = value}, tint).argb;
      }
      prv_set_pixel(out_row, x, bpp, value);
    }
  }
}

static void prv_destroy_bitmap_icon(PillMenu *menu) {
  // The scaled copy shares the palette the icon frees
  gbitmap_destroy(menu->scaled_bitmap);
  gbitmap_destroy(menu->bitmap_icon);
  menu->scaled_bitmap = NULL;
  menu->bitmap_icon = NULL;
}

//! The bitmap icon at \a scale thousandths of its size, scaled by nearest pixel, as the PDC icon
//! is scaled point by point
static void prv_draw_bitmap_icon(PillMenu *menu, GContext *ctx, GPoint center, int32_t scale) {
  GBitmap *icon = menu->bitmap_icon;
  if (!icon || (scale <= 0)) {
    return;
  }
  const GSize size = gbitmap_get_bounds(icon).size;
  GBitmap *drawn = icon;
  GSize drawn_size = size;
  if ((scale < 1000) && menu->scaled_bitmap) {
    drawn_size = GSize(size.w * scale / 1000, size.h * scale / 1000);
    if ((drawn_size.w <= 0) || (drawn_size.h <= 0)) {
      return;
    }
    const uint8_t bpp = prv_bits_per_pixel(gbitmap_get_format(icon));
    const uint8_t *in = gbitmap_get_data(icon);
    uint8_t *out = gbitmap_get_data(menu->scaled_bitmap);
    const uint16_t in_stride = gbitmap_get_bytes_per_row(icon);
    const uint16_t out_stride = gbitmap_get_bytes_per_row(menu->scaled_bitmap);
    for (int16_t y = 0; y < drawn_size.h; y++) {
      const uint8_t *in_row = in + ((y * size.h / drawn_size.h) * in_stride);
      uint8_t *out_row = out + (y * out_stride);
      for (int16_t x = 0; x < drawn_size.w; x++) {
        prv_set_pixel(out_row, x, bpp, prv_get_pixel(in_row, x * size.w / drawn_size.w, bpp));
      }
    }
    gbitmap_set_bounds(menu->scaled_bitmap, GRect(0, 0, drawn_size.w, drawn_size.h));
    drawn = menu->scaled_bitmap;
  }
  graphics_context_set_compositing_mode(ctx, GCompOpSet);
  graphics_draw_bitmap_in_rect(
      ctx, drawn,
      GRect(center.x - drawn_size.w / 2, center.y - drawn_size.h / 2, drawn_size.w, drawn_size.h));
  graphics_context_set_compositing_mode(ctx, GCompOpAssign);
}

static void prv_draw_icon(PillMenu *menu, GContext *ctx, GPoint center, int32_t scale) {
  GDrawCommandImage *icon = menu->icon;
  if (!icon) {
    prv_draw_bitmap_icon(menu, ctx, center, scale);
    return;
  }
  if (scale <= 0) {
    return;
  }
  const GSize size = gdraw_command_image_get_bounds_size(icon);
  if ((scale >= 1000) || !menu->scaled_icon) {
    gdraw_command_image_draw(ctx, icon, GPoint(center.x - size.w / 2, center.y - size.h / 2));
    return;
  }
  const GSize scaled = GSize(size.w * scale / 1000, size.h * scale / 1000);
  if ((scaled.w <= 0) || (scaled.h <= 0)) {
    return;
  }
  // Each point of the icon, scaled, as the firmware scales a copy of it
  GDrawCommandList *from = gdraw_command_image_get_command_list(icon);
  GDrawCommandList *to = gdraw_command_image_get_command_list(menu->scaled_icon);
  const uint32_t commands = gdraw_command_list_get_num_commands(from);
  for (uint32_t i = 0; i < commands; i++) {
    GDrawCommand *a = gdraw_command_list_get_command(from, (uint16_t)i);
    GDrawCommand *b = gdraw_command_list_get_command(to, (uint16_t)i);
    const uint16_t points = gdraw_command_get_num_points(a);
    for (uint16_t j = 0; j < points; j++) {
      const GPoint p = gdraw_command_get_point(a, j);
      gdraw_command_set_point(
          b, j,
          GPoint(size.w ? (p.x * scaled.w / size.w) : 0, size.h ? (p.y * scaled.h / size.h) : 0));
    }
  }
  gdraw_command_image_set_bounds_size(menu->scaled_icon, scaled);
  gdraw_command_image_draw(ctx, menu->scaled_icon,
                           GPoint(center.x - scaled.w / 2, center.y - scaled.h / 2));
}

//! How wide label \a i of the level shown is at the large size, measured once per level
static int16_t prv_label_width(PillMenu *menu, uint16_t i) {
  int16_t *width = menu->label_widths ? &menu->label_widths[i] : NULL;
  if (width && (*width >= 0)) {
    return *width;
  }
  const char *label = prv_level(menu)->items[i].label;
  const GSize size = graphics_text_layout_get_content_size(
      label ? label : "", menu->font.font, GRect(0, 0, 400, menu->row_height - ROW_PILL_PADDING),
      GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft);
  if (width) {
    *width = size.w;
  }
  return size.w;
}

//! Items side by side on a row: Thin levels are a grid, as the ActionMenu draws them on round
static uint16_t prv_columns(PillMenu *menu) {
  const PillMenuLevel *level = prv_level(menu);
  if (level->display_mode != PillMenuLevelDisplayModeThin) {
    return 1;
  }
  return (uint16_t)CLAMP(level->num_items, 1, GRID_COLUMNS);
}

static uint16_t prv_row_count(PillMenu *menu) {
  const uint16_t columns = prv_columns(menu);
  return (uint16_t)((prv_count(menu) + columns - 1) / columns);
}

//! Where row \a row is now, and how wide, kept inside the round screen at its height
static bool prv_row_span(PillMenu *menu, uint16_t row, int32_t *center_y, int32_t *left,
                         int32_t *right) {
  const int16_t row_height = menu->row_height;
  *center_y = CENTER_Y + ((int32_t)row - EDGE_ROWS) * row_height - menu->list_pos;
  if ((*center_y + (row_height / 2) < 0) || (*center_y - (row_height / 2) > PBL_DISPLAY_HEIGHT)) {
    return false;
  }
  const int32_t dy = *center_y - CENTER_Y;
  const int32_t half_chord = prv_isqrt(MAX((int64_t)SCREEN_RADIUS * SCREEN_RADIUS - dy * dy, 0));
  *left = MAX(CENTER_X - half_chord + ROW_EDGE_GAP, TEXT_LEFT);
  *right = MIN(CENTER_X + half_chord - ROW_EDGE_GAP, TEXT_RIGHT);
  return (*right - *left) >= ROW_MIN_WIDTH;
}

//! The columns of a grid, the same on every row so they line up: as wide as the screen is at the
//! middle of the rows above and below the middle one
static void prv_grid_span(PillMenu *menu, int32_t *left, int32_t *right) {
  const int32_t dy = (EDGE_ROWS * menu->row_height) - (menu->row_height / 2);
  const int32_t half_chord = prv_isqrt(MAX((int64_t)SCREEN_RADIUS * SCREEN_RADIUS - dy * dy, 0));
  *left = MAX(CENTER_X - half_chord + ROW_EDGE_GAP, TEXT_LEFT);
  *right = MIN(CENTER_X + half_chord - ROW_EDGE_GAP, TEXT_RIGHT);
}

//! A grid row: each item centred in its cell, the selected one on a disc
static void prv_draw_grid_row(PillMenu *menu, GContext *ctx, uint16_t row, int32_t center_y,
                              int16_t shift) {
  int32_t left;
  int32_t right;
  prv_grid_span(menu, &left, &right);
  const PillMenuLevel *level = prv_level(menu);
  const uint16_t columns = prv_columns(menu);
  const int16_t pill_height = menu->row_height - ROW_PILL_PADDING;
  const int32_t cell_w = (right - left) / columns;
  for (uint16_t c = 0; c < columns; c++) {
    const uint16_t i = (uint16_t)(row * columns + c);
    if (i >= level->num_items) {
      break;
    }
    const int32_t cell_x = left + shift + (c * cell_w);
    if (i == prv_selected(menu)) {
      graphics_context_set_fill_color(ctx, menu->color);
      graphics_fill_rect(ctx,
                         GRect(cell_x + ((cell_w - pill_height) / 2), center_y - (pill_height / 2),
                               pill_height, pill_height),
                         pill_height / 2, GCornersAll);
      graphics_context_set_text_color(ctx, menu->text_color);
    } else {
      graphics_context_set_text_color(ctx, menu->foreground);
    }
    const char *label = level->items[i].label;
    graphics_draw_text(
        ctx, label ? label : "", menu->font.font,
        GRect(cell_x, center_y - (menu->font.points * 7 / 10), cell_w, menu->font.points + 8),
        GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
  }
}

static void prv_draw_rows(PillMenu *menu, GContext *ctx, int16_t shift) {
  const PillMenuLevel *level = prv_level(menu);
  const uint16_t selected = prv_selected(menu);
  const int16_t pill_height = menu->row_height - ROW_PILL_PADDING;
  const bool grid = prv_columns(menu) > 1;
  const uint16_t rows = prv_row_count(menu);
  for (uint16_t i = 0; i < rows; i++) {
    int32_t center_y;
    int32_t left;
    int32_t right;
    if (!prv_row_span(menu, i, &center_y, &left, &right)) {
      continue;
    }
    if (grid) {
      prv_draw_grid_row(menu, ctx, i, center_y, shift);
      continue;
    }

    // Too long: a step smaller
    const PillFont *font =
        (prv_label_width(menu, i) > right - left - 12) ? &menu->small_font : &menu->font;
    const GRect pill = GRect(left + shift, center_y - (pill_height / 2), right - left, pill_height);
    if (i == selected) {
      graphics_context_set_fill_color(ctx, menu->color);
      graphics_fill_rect(ctx, pill, pill_height / 2, GCornersAll);
      graphics_context_set_text_color(ctx, menu->text_color);
    } else {
      graphics_context_set_text_color(ctx, menu->foreground);
    }
    // Gothic draws its letters about a quarter of its size below the top of the box
    const char *label = level->items[i].label;
    graphics_draw_text(ctx, label ? label : "", font->font,
                       GRect(pill.origin.x + 8, center_y - (font->points * 7 / 10),
                             pill.size.w - 16, font->points + 8),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
  }
}

//! The origin moves left and morphs into the circle, a single shape on every frame, carrying its
//! content in bands narrowed to its round ends
static void prv_draw_morph(PillMenu *menu, GContext *ctx, int32_t e) {
  const PillMenuShape bubble = prv_bubble();
  const PillMenuShape shape = prv_morph(&menu->pill, &bubble, e);
  const bool large = shape.radius >= LARGE_SHAPE_RADIUS;
  if (!large) {
    graphics_context_set_fill_color(ctx, menu->color);
    graphics_fill_rect(ctx, shape.box, shape.radius, GCornersAll);
  }
  GBitmap *fb = graphics_capture_frame_buffer(ctx);
  if (fb) {
    const GRect clip = GRect(0, 0, PBL_DISPLAY_WIDTH, PBL_DISPLAY_HEIGHT);
    if (large) {
      prv_fill_large(fb, clip, &shape, menu->color);
    }
    if (menu->content) {
      const GRect box = shape.box;
      const int32_t r = shape.radius;
      const int16_t row_top = menu->row.origin.y;
      const int16_t row_bottom = menu->row.origin.y + menu->row.size.h;
      const int16_t band_h = (menu->row.size.h + CONTENT_BANDS - 1) / CONTENT_BANDS;
      for (int16_t y0 = row_top; y0 < row_bottom; y0 += band_h) {
        const int16_t top = MAX(y0, box.origin.y);
        const int16_t bottom = MIN(MIN(y0 + band_h, row_bottom), box.origin.y + box.size.h);
        if (bottom <= top) {
          continue;
        }
        const int32_t d =
            CLAMP(MAX((box.origin.y + r) - top, bottom - (box.origin.y + box.size.h - r)), 0, r);
        const int16_t inset = (int16_t)(r - prv_isqrt((r * r) - (d * d)));
        const GRect band = GRect(box.origin.x + inset, top, box.size.w - (2 * inset), bottom - top);
        if (band.size.w > 0) {
          prv_blit_content(menu, fb, band, (int16_t)(-PBL_DISPLAY_WIDTH * e / 1000));
        }
      }
    }
    graphics_release_frame_buffer(ctx, fb);
  }

  // The icon grows in from the origin's left end to where the circle holds it
  const GPoint from = GPoint(menu->pill.box.origin.x + menu->pill.radius,
                             menu->pill.box.origin.y + (menu->pill.box.size.h / 2));
  const GPoint to = GPoint(BUBBLE_CENTER_X + BUBBLE_ICON_INSET, CENTER_Y);
  prv_draw_icon(menu, ctx, GPoint(prv_lerp(from.x, to.x, e), prv_lerp(from.y, to.y, e)),
                CLAMP(e, 0, 1000));
}

//! The circle swings around the screen centre from above the screen to the left edge
static void prv_draw_swing(PillMenu *menu, GContext *ctx, int32_t e) {
  const int32_t angle = prv_lerp(menu->angle, TRIG_MAX_ANGLE / 2, e);
  const int32_t distance = prv_lerp(menu->distance, CENTER_X - BUBBLE_CENTER_X, e);
  const int32_t radius = MAX(prv_lerp(menu->radius, BUBBLE_RADIUS, e), 1);
  const int32_t cos_a = cos_lookup(angle);
  const int32_t sin_a = sin_lookup(angle);
  const GPoint center = GPoint(CENTER_X + cos_a * distance / TRIG_MAX_RATIO,
                               CENTER_Y + sin_a * distance / TRIG_MAX_RATIO);
  graphics_context_set_fill_color(ctx, menu->color);
  graphics_fill_circle(ctx, center, (uint16_t)radius);

  // The icon sits on the side of the circle facing the screen centre, so it turns with it
  const int32_t inset = prv_lerp(0, BUBBLE_ICON_INSET, e);
  const GPoint icon_center =
      GPoint(center.x - cos_a * inset / TRIG_MAX_RATIO, center.y - sin_a * inset / TRIG_MAX_RATIO);
  prv_draw_icon(menu, ctx, icon_center, MIN((radius - 6) * 1000 / 24, 1000));
}

static void prv_run_motion(PillMenu *menu, int32_t to);

static void prv_update_proc(Layer *layer, GContext *ctx) {
  PillMenu *menu = *(PillMenu **)layer_get_data(layer);
  if (!menu->started) {
    // The window is still at rest under the menu: find and keep what it opens from, then move
    menu->started = true;
    if (menu->from_origin || menu->config.menu_layer) {
      prv_capture(menu, ctx);
    }
    if (!menu->closing) {
      prv_run_motion(menu, 1000);
    }
  }
  const GRect bounds = layer_get_bounds(layer);
  const int32_t e = prv_eased(menu);

  if (menu->from_origin && menu->cover.argb) {
    // The origin itself, gone into the morphing shape, slides away with the window
    GRect box = menu->pill.box;
    box.origin.x -= (int16_t)(PBL_DISPLAY_WIDTH * e / 1000);
    graphics_context_set_fill_color(ctx, menu->cover);
    graphics_fill_rect(ctx, grect_inset(box, GEdgeInsets(-1)), 0, GCornerNone);
  }

  // The actions come in from the right behind a sweeping edge, as what was there slides out to
  // the left
  graphics_context_set_fill_color(ctx, menu->background);
  const int32_t edge = MAX(PBL_DISPLAY_WIDTH - (PBL_DISPLAY_WIDTH * e / 1000), 0);
  if (edge < bounds.size.w) {
    graphics_fill_rect(ctx, GRect(edge, 0, bounds.size.w - edge, bounds.size.h), 0, GCornerNone);
  }
  prv_draw_rows(menu, ctx, (int16_t)(PBL_DISPLAY_WIDTH * (1000 - e) / 1000));

  if (menu->from_origin) {
    prv_draw_morph(menu, ctx, e);
  } else {
    prv_draw_swing(menu, ctx, e);
  }
}

// ---------------------------------------------------------------------------------------------
// Clicks of the window

static void prv_move(PillMenu *menu, int16_t rows);
static void prv_activate(PillMenu *menu, uint16_t index);
static void prv_back(PillMenu *menu);

// Subscribing to Back marks a window as handling it, for good: a window whose clicks are put
// back pops on Back again through this, unless its own clicks take Back.
#define RESTORE_SLOTS 4
static struct {
  Window *window;
  ClickConfigProvider provider;
} s_restore[RESTORE_SLOTS];

static void prv_pop_click(ClickRecognizerRef recognizer, void *context) {
  window_stack_pop(true);
}

static void prv_restored_click_config(void *context) {
  window_single_click_subscribe(BUTTON_ID_BACK, prv_pop_click);
  Window *window = window_stack_get_top_window();
  for (int i = 0; i < RESTORE_SLOTS; i++) {
    if ((s_restore[i].window == window) && s_restore[i].provider) {
      s_restore[i].provider(context);
      return;
    }
  }
}

static void prv_restore_clicks(PillMenu *menu) {
  ClickConfigProvider provider = menu->window_click_config;
  if (provider != prv_restored_click_config) {
    int slot = 0;
    for (int i = RESTORE_SLOTS - 1; i >= 0; i--) {
      if (s_restore[i].window == menu->window) {
        slot = i;
        break;
      }
      if (!s_restore[i].window) {
        slot = i;
      }
    }
    if ((s_restore[slot].window != menu->window) && s_restore[slot].window) {
      memmove(&s_restore[1], &s_restore[0], sizeof(s_restore[0]) * (RESTORE_SLOTS - 1));
      slot = 0;
    }
    s_restore[slot].window = menu->window;
    s_restore[slot].provider = provider;
  }
  window_set_click_config_provider_with_context(menu->window, prv_restored_click_config,
                                                menu->window_click_context);
}

static void prv_up_click(ClickRecognizerRef recognizer, void *context) {
  if (prv_accepts_input(context)) {
    prv_move(context, -1);
  }
}

static void prv_down_click(ClickRecognizerRef recognizer, void *context) {
  if (prv_accepts_input(context)) {
    prv_move(context, 1);
  }
}

static void prv_select_click(ClickRecognizerRef recognizer, void *context) {
  if (prv_accepts_input(context)) {
    prv_activate(context, prv_selected(context));
  }
}

static void prv_back_click(ClickRecognizerRef recognizer, void *context) {
  if (prv_accepts_input(context)) {
    prv_back(context);
  }
}

static void prv_click_config_provider(void *context) {
  // Held, they keep moving, as in an ActionMenu
  window_single_repeating_click_subscribe(BUTTON_ID_UP, CLICK_REPEAT_MS, prv_up_click);
  window_single_repeating_click_subscribe(BUTTON_ID_DOWN, CLICK_REPEAT_MS, prv_down_click);
  window_single_click_subscribe(BUTTON_ID_SELECT, prv_select_click);
  window_single_click_subscribe(BUTTON_ID_BACK, prv_back_click);
}

// ---------------------------------------------------------------------------------------------
// Touch

#if PBL_TOUCH
static bool s_in_touch;
static struct {
  Window *window;
  Recognizer *recognizers[3];
  bool pending;
} s_detach;

static void prv_detach_now(void) {
  if (!s_detach.pending) {
    return;
  }
  s_detach.pending = false;
  // A window gone from the stack may be gone; it destroys the recognizers it holds
  if (!window_stack_contains_window(s_detach.window)) {
    return;
  }
  for (int i = 0; i < 3; i++) {
    window_detach_recognizer(s_detach.window, s_detach.recognizers[i]);
    recognizer_destroy(s_detach.recognizers[i]);
  }
}

static void prv_detach_timer(void *data) {
  prv_detach_now();
}

static void prv_touch_drag(PillMenu *menu, const Recognizer *recognizer) {
  // Finger up moves down the list, a row per row height
  const int16_t dy = pan_recognizer_get_total_delta(recognizer).y;
  const int16_t rows = -dy / menu->row_height;
  if (rows != menu->drag_rows_applied) {
    prv_move(menu, rows - menu->drag_rows_applied);
    menu->drag_rows_applied = rows;
  }
}

//! The open menu, if \a recognizer is one of its own: one left on a window by a menu that closed
//! does nothing
static PillMenu *prv_menu_for(const Recognizer *recognizer) {
  PillMenu *menu = s_menu;
  if (!menu ||
      ((recognizer != menu->tap) && (recognizer != menu->pan) && (recognizer != menu->swipe))) {
    return NULL;
  }
  return menu;
}

static void prv_pan(const Recognizer *recognizer, RecognizerEvent event) {
  PillMenu *menu = prv_menu_for(recognizer);
  if (!prv_accepts_input(menu)) {
    return;
  }
  s_in_touch = true;
  if (event == RecognizerEvent_Started) {
    menu->drag_rows_applied = 0;
  }
  if (event != RecognizerEvent_Cancelled) {
    prv_touch_drag(menu, recognizer);
  }
  if ((event == RecognizerEvent_Completed) || (event == RecognizerEvent_Cancelled)) {
    menu->drag_rows_applied = 0;
  }
  s_in_touch = false;
}

static void prv_tap(const Recognizer *recognizer, RecognizerEvent event) {
  PillMenu *menu = prv_menu_for(recognizer);
  if ((event != RecognizerEvent_Completed) || !prv_accepts_input(menu)) {
    return;
  }
  const GPoint point = tap_recognizer_get_tap_point(recognizer);
  const int16_t row_height = menu->row_height;
  const int32_t from_first =
      point.y - CENTER_Y + (EDGE_ROWS * row_height) + menu->list_pos + (row_height / 2);
  if ((from_first < 0) || (point.x < TEXT_LEFT - TAP_SLACK_PX)) {
    return;
  }
  const int32_t row = from_first / row_height;
  int32_t index = row;
  const uint16_t columns = prv_columns(menu);
  if (columns > 1) {
    int32_t left;
    int32_t right;
    prv_grid_span(menu, &left, &right);
    if ((point.x < left) || (point.x >= right)) {
      return;
    }
    index = (row * columns) + ((point.x - left) * columns / (right - left));
  }
  if (index < prv_count(menu)) {
    s_in_touch = true;
    prv_activate(menu, (uint16_t)index);
    s_in_touch = false;
  }
}

static void prv_swipe(const Recognizer *recognizer, RecognizerEvent event) {
  PillMenu *menu = prv_menu_for(recognizer);
  if ((event == RecognizerEvent_Completed) &&
      (swipe_recognizer_get_direction(recognizer) == SwipeDirection_Right) &&
      prv_accepts_input(menu)) {
    s_in_touch = true;
    pill_menu_close(menu, true);
    s_in_touch = false;
  }
}

static void prv_touch_register(PillMenu *menu) {
  // A menu closed by a tap, e.g. with a result window, leaves its recognizers to the timer, as
  // this one may open from its did_close inside the tap
  if (!s_in_touch) {
    prv_detach_now();
  }
  menu->tap = tap_recognizer_create(prv_tap, NULL);
  menu->pan = pan_recognizer_create(prv_pan, NULL, PanAxis_Vertical);
  menu->swipe = swipe_recognizer_create(prv_swipe, NULL, SwipeDirection_Right);
  Recognizer *recognizers[] = {menu->tap, menu->pan, menu->swipe};
  for (int i = 0; i < 3; i++) {
    if (recognizers[i]) {
      window_attach_recognizer(menu->window, recognizers[i]);
    }
  }
  // The window's own touch handling would scroll what is under the menu
  window_set_touch_bridge_disabled(menu->window, true);
}

static void prv_touch_deregister(PillMenu *menu) {
  window_set_touch_bridge_disabled(menu->window, menu->config.touch_bridge_disabled);
  if (!s_in_touch) {
    // An earlier menu's, before they are forgotten
    prv_detach_now();
  }
  s_detach.window = menu->window;
  s_detach.recognizers[0] = menu->tap;
  s_detach.recognizers[1] = menu->pan;
  s_detach.recognizers[2] = menu->swipe;
  s_detach.pending = true;
  if (s_in_touch) {
    // Not from within one of them
    app_timer_register(0, prv_detach_timer, NULL);
  } else {
    prv_detach_now();
  }
}
#else
static void prv_touch_register(PillMenu *menu) {
}

static void prv_touch_deregister(PillMenu *menu) {
}
#endif

// ---------------------------------------------------------------------------------------------
// Motion

static void prv_unschedule(Animation **animation) {
  Animation *old = *animation;
  *animation = NULL;
  if (old) {
    animation_unschedule(old);
  }
}

//! Slides the window's content left, in step with the edge the actions come in behind, keeping
//! the menu's own layer in place
static void prv_slide(PillMenu *menu) {
  const int16_t offset = (int16_t)(PBL_DISPLAY_WIDTH * prv_eased(menu) / 1000);
  Layer *root = window_get_root_layer(menu->window);
  GRect bounds = menu->root_bounds;
  bounds.origin.x -= offset;
  layer_set_bounds(root, bounds);
  GRect frame = layer_get_frame(menu->layer);
  frame.origin.x = offset - menu->root_bounds.origin.x;
  layer_set_frame(menu->layer, frame);
}

static void prv_finish(PillMenu *menu) {
  if (menu->config.did_close) {
    menu->config.did_close(menu, menu->performed_item, menu->config.context);
  }
  free(menu);
}

//! Removes the menu from its window, then tells and frees it unless an action is running
static void prv_destroy(PillMenu *menu) {
  prv_unschedule(&menu->glide);
  prv_unschedule(&menu->motion);
  menu->open = false;
  menu->progress = 0;
  menu->closing_bounces = false;
  prv_slide(menu);
  prv_touch_deregister(menu);
  layer_remove_from_parent(menu->layer);
  layer_destroy(menu->layer);
  prv_restore_clicks(menu);
  if (menu->scaled_icon) {
    gdraw_command_image_destroy(menu->scaled_icon);
  }
  if (menu->icon) {
    gdraw_command_image_destroy(menu->icon);
  }
  prv_destroy_bitmap_icon(menu);
  free(menu->label_widths);
  free(menu->content);
  if (s_menu == menu) {
    s_menu = NULL;
  }
  if (menu->performing) {
    menu->closed_while_performing = true;
    return;
  }
  prv_finish(menu);
}

static void prv_motion_update(Animation *animation, const AnimationProgress p) {
  PillMenu *menu = animation_get_context(animation);
  menu->progress = menu->motion_from +
                   (menu->motion_to - menu->motion_from) * (int32_t)p / ANIMATION_NORMALIZED_MAX;
  prv_slide(menu);
  layer_mark_dirty(menu->layer);
}

static void prv_motion_stopped(Animation *animation, bool finished, void *context) {
  PillMenu *menu = context;
  if (animation != menu->motion) {
    return;
  }
  menu->motion = NULL;
  menu->progress = menu->motion_to;
  prv_slide(menu);
  if (menu->closing) {
    prv_destroy(menu);
  } else {
    layer_mark_dirty(menu->layer);
  }
}

static void prv_run_motion(PillMenu *menu, int32_t to) {
  prv_unschedule(&menu->motion);
  static const AnimationImplementation s_implementation = {
    .update = prv_motion_update,
  };
  menu->motion_from = menu->progress;
  menu->motion_to = to;
  const int32_t distance = ABS(to - menu->progress);
  Animation *motion = animation_create();
  if (motion) {
    menu->motion = motion;
    animation_set_implementation(motion, &s_implementation);
    animation_set_duration(motion, (uint32_t)(OPEN_MS * distance / 1000) + 1);
    animation_set_curve(motion, AnimationCurveLinear);
    animation_set_handlers(motion, (AnimationHandlers){.stopped = prv_motion_stopped}, menu);
    if (animation_schedule(motion)) {
      return;
    }
    menu->motion = NULL;
    animation_destroy(motion);
  }
  // No animation: jump to the end
  menu->progress = to;
  prv_slide(menu);
  if (menu->closing) {
    prv_destroy(menu);
  }
}

static void prv_glide_update(Animation *animation, const AnimationProgress p) {
  PillMenu *menu = animation_get_context(animation);
  menu->list_pos = menu->glide_from +
                   (menu->glide_to - menu->glide_from) * (int32_t)p / ANIMATION_NORMALIZED_MAX;
  layer_mark_dirty(menu->layer);
}

static void prv_glide_stopped(Animation *animation, bool finished, void *context) {
  PillMenu *menu = context;
  if (animation == menu->glide) {
    menu->glide = NULL;
    menu->list_pos = menu->glide_to;
  }
}

//! Glides the rows to show the selection
static void prv_selection_changed(PillMenu *menu, bool animated) {
  const int32_t target = prv_list_scroll(prv_selected(menu) / prv_columns(menu),
                                         prv_row_count(menu), menu->row_height);
  prv_unschedule(&menu->glide);
  layer_mark_dirty(menu->layer);
  if (animated && (target != menu->list_pos)) {
    static const AnimationImplementation s_implementation = {
      .update = prv_glide_update,
    };
    Animation *glide = animation_create();
    if (glide) {
      menu->glide = glide;
      menu->glide_from = menu->list_pos;
      menu->glide_to = target;
      animation_set_implementation(glide, &s_implementation);
      animation_set_duration(glide, GLIDE_MS);
      animation_set_curve(glide, AnimationCurveEaseOut);
      animation_set_handlers(glide, (AnimationHandlers){.stopped = prv_glide_stopped}, menu);
      if (animation_schedule(glide)) {
        return;
      }
      menu->glide = NULL;
      animation_destroy(glide);
    }
  }
  menu->list_pos = target;
}

//! Shows the level at the top of the stack, measuring its labels anew
static void prv_show_level(PillMenu *menu) {
  free(menu->label_widths);
  const size_t size = prv_count(menu) * sizeof(int16_t);
  menu->label_widths = malloc(size);
  if (menu->label_widths) {
    memset(menu->label_widths, 0xff, size);
  }
  prv_selection_changed(menu, false /* animated */);
}

// ---------------------------------------------------------------------------------------------
// Navigation

static void prv_move(PillMenu *menu, int16_t rows) {
  uint16_t *selected = &menu->selected[menu->depth - 1];
  const int32_t target = (int32_t)*selected + rows;
  if (((target < 0) || (target >= prv_count(menu))) && menu->config.vibe_at_ends) {
    // Already at the end: a pulse, as menus give there if asked to
    static const uint32_t s_segments[] = {50};
    vibes_enqueue_custom_pattern((VibePattern){.durations = s_segments, .num_segments = 1});
  }
  const uint16_t clamped = (uint16_t)CLAMP(target, 0, (int32_t)prv_count(menu) - 1);
  if (clamped != *selected) {
    *selected = clamped;
    prv_selection_changed(menu, true);
  }
}

static void prv_enter_level(PillMenu *menu, const PillMenuLevel *level) {
  if ((menu->depth >= MAX_DEPTH) || (level->num_items == 0)) {
    return;
  }
  menu->levels[menu->depth] = level;
  menu->selected[menu->depth] =
      (uint16_t)MIN(level->default_selected_item, (unsigned)level->num_items - 1);
  menu->depth++;
  prv_show_level(menu);
}

//! Performs \a item, then closes the menu unless the action froze it
static void prv_perform(PillMenu *menu, const PillMenuItem *item) {
  menu->performing = true;
  item->perform_action(menu, item, menu->config.context);
  menu->performed_item = item;
  if (!menu->frozen && !menu->closed_while_performing) {
    pill_menu_close(menu, true);
  }
  menu->performing = false;
  if (menu->closed_while_performing) {
    prv_finish(menu);
  }
}

static void prv_activate(PillMenu *menu, uint16_t index) {
  const PillMenuLevel *level = prv_level(menu);
  if (index >= level->num_items) {
    return;
  }
  menu->selected[menu->depth - 1] = index;
  prv_selection_changed(menu, true);
  const PillMenuItem *item = &level->items[index];
  if (item->perform_action) {
    prv_perform(menu, item);
  } else if (item->next_level) {
    // Sub-levels replace the rows in place
    prv_enter_level(menu, item->next_level);
  }
}

static void prv_back(PillMenu *menu) {
  if (menu->depth > 1) {
    menu->depth--;
    prv_show_level(menu);
  } else {
    pill_menu_close(menu, true);
  }
}

// ---------------------------------------------------------------------------------------------
// Hierarchy

char *pill_menu_item_get_label(const PillMenuItem *item) {
  return item ? (char *)item->label : NULL;
}

void *pill_menu_item_get_action_data(const PillMenuItem *item) {
  return (item && item->perform_action) ? item->action_data : NULL;
}

PillMenuLevel *pill_menu_level_create(uint16_t max_items) {
  PillMenuLevel *level = malloc(sizeof(PillMenuLevel) + (max_items * sizeof(PillMenuItem)));
  if (level) {
    *level = (PillMenuLevel){.max_items = max_items};
  }
  return level;
}

void pill_menu_level_set_display_mode(PillMenuLevel *level, PillMenuLevelDisplayMode display_mode) {
  if (level) {
    level->display_mode = (uint8_t)display_mode;
  }
}

PillMenuItem *pill_menu_level_add_action(PillMenuLevel *level, const char *label,
                                         PillMenuPerformActionCb cb, void *action_data) {
  if (!level || !label || !cb || (level->num_items >= level->max_items)) {
    return NULL;
  }
  PillMenuItem *item = &level->items[level->num_items++];
  *item = (PillMenuItem){.label = label, .perform_action = cb, .action_data = action_data};
  return item;
}

PillMenuItem *pill_menu_level_add_child(PillMenuLevel *level, PillMenuLevel *child,
                                        const char *label) {
  if (!level || !child || !label || (level->num_items >= level->max_items)) {
    return NULL;
  }
  child->parent_level = level;
  PillMenuItem *item = &level->items[level->num_items++];
  *item = (PillMenuItem){.label = label, .next_level = child};
  return item;
}

void pill_menu_hierarchy_destroy(const PillMenuLevel *root, PillMenuEachItemCb each_cb,
                                 void *context) {
  if (!root) {
    return;
  }
  for (int i = 0; i < root->num_items; i++) {
    const PillMenuItem *item = &root->items[i];
    if (!item->perform_action && item->next_level) {
      pill_menu_hierarchy_destroy(item->next_level, each_cb, context);
    }
    if (each_cb) {
      each_cb(item, context);
    }
  }
  free((void *)root);
}

// ---------------------------------------------------------------------------------------------
// Open / close

void *pill_menu_get_context(PillMenu *menu) {
  return menu ? menu->config.context : NULL;
}

PillMenuLevel *pill_menu_get_root_level(PillMenu *menu) {
  return menu ? (PillMenuLevel *)menu->config.root_level : NULL;
}

//! The colours of the menu's config, the theme's where none are given
static void prv_apply_colors(PillMenu *menu) {
  const PillMenuConfig *config = &menu->config;
  const bool dark = config->theme == PillMenuThemeDark;
  const GColor theme_bg = dark ? GColorBlack : GColorWhite;
  const GColor theme_fg = dark ? GColorWhite : GColorBlack;
  menu->color = (config->colors.background.argb & 0xc0) ? config->colors.background : theme_fg;
  menu->text_color = (config->colors.foreground.argb & 0xc0) ? config->colors.foreground
                                                             : gcolor_legible_over(menu->color);
  menu->background = (config->rows.background.argb & 0xc0) ? config->rows.background : theme_bg;
  menu->foreground = (config->rows.foreground.argb & 0xc0) ? config->rows.foreground : theme_fg;
}

void pill_menu_set_colors(PillMenu *menu, PillMenuTheme theme, GColor background,
                          GColor foreground) {
  if (!menu || !menu->open) {
    return;
  }
  menu->config.theme = theme;
  menu->config.colors.background = background;
  menu->config.colors.foreground = foreground;
  prv_apply_colors(menu);
  // The window under the menu changes too: its old background must not slide by on closing
  menu->cover.argb = 0;
  layer_mark_dirty(menu->layer);
}

void pill_menu_freeze(PillMenu *menu) {
  if (menu) {
    menu->frozen = true;
  }
}

void pill_menu_unfreeze(PillMenu *menu) {
  if (menu) {
    menu->frozen = false;
  }
}

void pill_menu_set_result_window(PillMenu *menu, Window *result_window) {
  if (!menu) {
    return;
  }
  if (menu->result_window) {
    window_stack_remove(menu->result_window, false);
  }
  // There is no menu window to slide away from over it
  if (result_window) {
    window_stack_push(result_window, true);
  }
  menu->result_window = result_window;
}

void pill_menu_close(PillMenu *menu, bool animated) {
  if (!menu || !menu->open) {
    return;
  }
  if (menu->closing) {
    // Not animated, it ends the closing that plays
    if (!animated) {
      prv_destroy(menu);
    }
    return;
  }
  menu->closing = true;
  if (menu->config.will_close) {
    menu->config.will_close(menu, menu->performed_item, menu->config.context);
  }
  // Under a result window nobody sees it go
  animated = animated && !menu->result_window;
  // Swung in, it swings back as it came; closed mid-opening, it turns back on the same curve
  menu->closing_bounces = !menu->from_origin && (menu->progress >= 1000);
  if (!animated || !menu->started) {
    prv_destroy(menu);
    return;
  }
  prv_run_motion(menu, 0);
}

PillMenu *pill_menu_open(PillMenuConfig *config) {
  const PillMenuLevel *root = config ? config->root_level : NULL;
  Window *window = (config && config->window) ? config->window : window_stack_get_top_window();
  if (s_menu || !root || (root->num_items == 0) || !window) {
    return NULL;
  }
  PillMenu *menu = calloc(1, sizeof(PillMenu));
  if (!menu) {
    return NULL;
  }
  Layer *root_layer = window_get_root_layer(window);
  const GSize size = layer_get_frame(root_layer).size;
  menu->layer = layer_create_with_data(GRect(0, 0, size.w, size.h), sizeof(PillMenu *));
  if (!menu->layer) {
    free(menu);
    return NULL;
  }
  *(PillMenu **)layer_get_data(menu->layer) = menu;
  menu->config = *config;
  menu->window = window;
  menu->root_bounds = layer_get_bounds(root_layer);
  menu->open = true;

  prv_apply_colors(menu);
  menu->font = (PillFont){fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD), 24};
  menu->small_font = (PillFont){fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD), 18};
  menu->row_height = 24 + ROW_PADDING;

  if (config->icon_resource_id) {
    menu->icon = gdraw_command_image_create_with_resource(config->icon_resource_id);
    if (menu->icon) {
      menu->scaled_icon = gdraw_command_image_create_with_resource(config->icon_resource_id);
    }
  }
  if (!menu->icon && config->icon_bitmap) {
    prv_prepare_bitmap_icon(menu);
  }

  if (config->origin.box.size.w > 0 && config->origin.box.size.h > 0) {
    menu->from_origin = true;
    menu->pill = config->origin;
    menu->pill.radius =
        MIN(menu->pill.radius, MIN(menu->pill.box.size.w, menu->pill.box.size.h) / 2);
  }
  // Without one, a small circle just above the screen
  const int32_t start_y = HIDDEN_START_Y;
  menu->radius = HIDDEN_START_RADIUS;
  menu->distance = CENTER_Y - start_y;
  menu->angle = atan2_lookup((int16_t)(start_y - CENTER_Y), 0);
  if (menu->angle < TRIG_MAX_ANGLE / 2) {
    menu->angle += TRIG_MAX_ANGLE;
  }

  menu->levels[0] = root;
  menu->selected[0] = (uint16_t)MIN(root->default_selected_item, (unsigned)root->num_items - 1);
  menu->depth = 1;

  menu->window_click_config = window_get_click_config_provider(window);
  menu->window_click_context = window_get_click_config_context(window);

  layer_set_update_proc(menu->layer, prv_update_proc);
  layer_add_child(root_layer, menu->layer);
  prv_show_level(menu);
  window_set_click_config_provider_with_context(window, prv_click_config_provider, menu);
  s_menu = menu;
  prv_touch_register(menu);
  // The motion starts on the first frame, once the window under it has been seen at rest
  layer_mark_dirty(menu->layer);
  return menu;
}

#else

// Rectangular displays use the SDK ActionMenu, inline (see the header).
typedef int pill_menu_rect_unit;

#endif
