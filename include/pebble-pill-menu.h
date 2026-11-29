/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-FileCopyrightText: 2026 Tom Bolger */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

//! @file pebble-pill-menu.h
//! An action menu with the look of the PebbleOS round action menu, as a near drop-in for the SDK
//! ActionMenu: rename action_menu_* to pill_menu_* and ActionMenu* to PillMenu*.
//!
//! On round watches the menu opens over your window instead of in a window of its own. The
//! actions slide in from the right behind a sweeping edge, as rows highlighted with a pill, while
//! your window slides out to the left and a circle settles hanging off the left edge of the
//! screen, holding an optional icon. The circle grows out of the highlight it opens from (see
//! PillMenuConfig.origin and .menu_layer), or, without one, in from just above the screen.
//! Closing plays the opening backwards. Sub-levels replace the rows in place.
//!
//! On rectangular watches every call is the SDK ActionMenu call, inline: the types are the
//! ActionMenu types and the round-only config fields are ignored.

#include <pebble.h>

//! A box with rounded corners, in the coordinates of the window's root layer
typedef struct PillMenuShape {
  GRect box;
  uint16_t radius;
} PillMenuShape;

typedef ActionMenuAlign PillMenuAlign;
#define PillMenuAlignTop    ActionMenuAlignTop
#define PillMenuAlignCenter ActionMenuAlignCenter

typedef ActionMenuLevelDisplayMode PillMenuLevelDisplayMode;
#define PillMenuLevelDisplayModeWide ActionMenuLevelDisplayModeWide
#define PillMenuLevelDisplayModeThin ActionMenuLevelDisplayModeThin

//! How the rows look on round watches, as the firmware's round action menus look with the system
//! dark mode off or on
typedef enum {
  //! Black text on white, the default
  PillMenuThemeLight = 0,
  //! White text on black
  PillMenuThemeDark,
} PillMenuTheme;

#if PBL_ROUND
struct PillMenu;
typedef struct PillMenu PillMenu;
struct PillMenuItem;
typedef struct PillMenuItem PillMenuItem;
struct PillMenuLevel;
typedef struct PillMenuLevel PillMenuLevel;
#else
typedef ActionMenu PillMenu;
typedef ActionMenuItem PillMenuItem;
typedef ActionMenuLevel PillMenuLevel;
#endif

//! As ActionMenuPerformActionCb: the menu closes after it unless it froze the menu
typedef void (*PillMenuPerformActionCb)(PillMenu *menu, const PillMenuItem *action, void *context);
//! As ActionMenuDidCloseCb; \a performed_action is NULL if nothing was performed
typedef void (*PillMenuDidCloseCb)(PillMenu *menu, const PillMenuItem *performed_action,
                                   void *context);
//! As ActionMenuEachItemCb
typedef void (*PillMenuEachItemCb)(const PillMenuItem *item, void *context);

typedef struct PillMenuConfig {
  //! The fields of ActionMenuConfig, in its order
  const PillMenuLevel *root_level;
  void *context;
  struct {
    //! Round: the circle, the selected row's pill and the selected grid item's. Match your
    //! MenuLayer's highlight colour when opening from one. The rows' text colour if left clear,
    //! or if it is the rows' background.
    GColor background;
    //! Round: the selected row's text; black or white, whichever reads on .background, if clear
    //! or the same as .background
    GColor foreground;
  } colors;
  PillMenuDidCloseCb will_close;
  PillMenuDidCloseCb did_close;
  //! Ignored on round, where the rows are laid out around the middle of the screen
  PillMenuAlign align;

  //! Round only, all optional
  //! The window to open over; the top window if NULL
  Window *window;
  //! The highlight the circle grows out of and closes back into. Its content is carried inside
  //! the shape as it morphs. Leave it zero to use .menu_layer, or to grow in from above.
  PillMenuShape origin;
  //! Without an origin: find the highlight of this menu's selected row on screen, in
  //! .colors.background, and grow out of it
  MenuLayer *menu_layer;
  //! Light or dark rows; .rows overrides either colour
  PillMenuTheme theme;
  //! A PDC image resource held by the circle; 0 for none
  uint32_t icon_resource_id;
  //! Or a palettized or 8-bit bitmap held by the circle, when there is no PDC icon. It is copied
  //! when the menu opens, so yours stays yours to destroy. It grows in through the opening,
  //! scaled by nearest pixel.
  GBitmap *icon_bitmap;
  //! The bitmap icon's opaque pixels drawn in this colour, keeping their alpha; as they are if
  //! clear
  GColor icon_tint;
  //! Behind the rows and their text; from .theme if left clear
  struct {
    GColor background;
    GColor foreground;
  } rows;
  //! Pulse at either end of the list, as menus do when the user asks for it
  bool vibe_at_ends;
  //! Set if the window keeps its touch bridge disabled, so the menu leaves it so on closing. The
  //! menu disables it while open, as the window's touch handling would act on what is under it.
  bool touch_bridge_disabled;
} PillMenuConfig;

#if PBL_ROUND

char *pill_menu_item_get_label(const PillMenuItem *item);
void *pill_menu_item_get_action_data(const PillMenuItem *item);
PillMenuLevel *pill_menu_level_create(uint16_t max_items);
//! Thin levels are a grid, three to a row
void pill_menu_level_set_display_mode(PillMenuLevel *level, PillMenuLevelDisplayMode display_mode);
PillMenuItem *pill_menu_level_add_action(PillMenuLevel *level, const char *label,
                                         PillMenuPerformActionCb cb, void *action_data);
PillMenuItem *pill_menu_level_add_child(PillMenuLevel *level, PillMenuLevel *child,
                                        const char *label);
void pill_menu_hierarchy_destroy(const PillMenuLevel *root, PillMenuEachItemCb each_cb,
                                 void *context);
void *pill_menu_get_context(PillMenu *menu);
PillMenuLevel *pill_menu_get_root_level(PillMenu *menu);
//! Opens the menu. One menu can be open at a time, including while one closes.
//! @return the menu, or NULL if it could not open
PillMenu *pill_menu_open(PillMenuConfig *config);
void pill_menu_freeze(PillMenu *menu);
void pill_menu_unfreeze(PillMenu *menu);
//! Pushes \a result_window at once, over the menu; the menu then closes without animation
void pill_menu_set_result_window(PillMenu *menu, Window *result_window);
//! Closes the menu; not animated, it also ends a closing that is playing
void pill_menu_close(PillMenu *menu, bool animated);
//! Recolours an open menu, as with \a theme and colors \a background and \a foreground in its
//! config (clear for the theme's), for example when your app's dark mode changes while it is open
void pill_menu_set_colors(PillMenu *menu, PillMenuTheme theme, GColor background,
                          GColor foreground);

#else

static inline char *pill_menu_item_get_label(const PillMenuItem *item) {
  return action_menu_item_get_label(item);
}

static inline void *pill_menu_item_get_action_data(const PillMenuItem *item) {
  return action_menu_item_get_action_data(item);
}

static inline PillMenuLevel *pill_menu_level_create(uint16_t max_items) {
  return action_menu_level_create(max_items);
}

static inline void pill_menu_level_set_display_mode(PillMenuLevel *level,
                                                    PillMenuLevelDisplayMode display_mode) {
  action_menu_level_set_display_mode(level, display_mode);
}

static inline PillMenuItem *pill_menu_level_add_action(PillMenuLevel *level, const char *label,
                                                       PillMenuPerformActionCb cb,
                                                       void *action_data) {
  return action_menu_level_add_action(level, label, cb, action_data);
}

static inline PillMenuItem *pill_menu_level_add_child(PillMenuLevel *level, PillMenuLevel *child,
                                                      const char *label) {
  return action_menu_level_add_child(level, child, label);
}

static inline void pill_menu_hierarchy_destroy(const PillMenuLevel *root,
                                               PillMenuEachItemCb each_cb, void *context) {
  action_menu_hierarchy_destroy(root, each_cb, context);
}

static inline void *pill_menu_get_context(PillMenu *menu) {
  return action_menu_get_context(menu);
}

static inline PillMenuLevel *pill_menu_get_root_level(PillMenu *menu) {
  return action_menu_get_root_level(menu);
}

static inline PillMenu *pill_menu_open(PillMenuConfig *config) {
  ActionMenuConfig action_config = {
    .root_level = config->root_level,
    .context = config->context,
    .colors = {.background = config->colors.background, .foreground = config->colors.foreground},
    .will_close = config->will_close,
    .did_close = config->did_close,
    .align = config->align,
  };
  return action_menu_open(&action_config);
}

static inline void pill_menu_freeze(PillMenu *menu) {
  action_menu_freeze(menu);
}

static inline void pill_menu_unfreeze(PillMenu *menu) {
  action_menu_unfreeze(menu);
}

static inline void pill_menu_set_result_window(PillMenu *menu, Window *result_window) {
  action_menu_set_result_window(menu, result_window);
}

//! The ActionMenu has no colours to change once open
static inline void pill_menu_set_colors(PillMenu *menu, PillMenuTheme theme, GColor background,
                                        GColor foreground) {
}

static inline void pill_menu_close(PillMenu *menu, bool animated) {
  action_menu_close(menu, animated);
}

#endif
