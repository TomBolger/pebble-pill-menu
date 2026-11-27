/* SPDX-FileCopyrightText: 2026 Tom Bolger */
/* SPDX-License-Identifier: Apache-2.0 */

// A list of messages. Select opens the pill menu out of the selected row. Deleting asks again in
// a second menu, opened once the first has closed, without an origin: it grows in from above the
// screen. Rectangular watches get the SDK ActionMenu from the same calls.

#include <pebble-pill-menu/pebble-pill-menu.h>
#include <pebble.h>

#define HIGHLIGHT    PBL_IF_COLOR_ELSE(GColorCobaltBlue, GColorBlack)
#define NUM_MESSAGES 6
#define STATUS_LEN   24

typedef struct {
  const char *from;
  char status[STATUS_LEN];
} Message;

static Window *s_window;
static MenuLayer *s_menu_layer;
static Message s_messages[NUM_MESSAGES] = {
  {"Ana", "Lunch tomorrow?"}, {"Ben", "Running late"}, {"Chloe", "Photos are up"},
  {"Dad", "Call me back"},    {"Eli", "Game tonight"}, {"Fern", "Thanks!"},
};
static PillMenuLevel *s_root;
static PillMenuTheme s_theme = PillMenuThemeLight;
static const char *const s_replies[] = {"Yes", "No", "On my way", "Thanks!"};
static const char *const s_snoozes[] = {"5 minutes", "15 minutes", "1 hour", "Tomorrow"};

// --- Menu ------------------------------------------------------------------------------------

static Message *prv_selected_message(void) {
  return &s_messages[menu_layer_get_selected_index(s_menu_layer).row];
}

static void prv_reply(PillMenu *menu, const PillMenuItem *item, void *context) {
  snprintf(prv_selected_message()->status, STATUS_LEN, "You: %s",
           (const char *)pill_menu_item_get_action_data(item));
}

static void prv_snooze(PillMenu *menu, const PillMenuItem *item, void *context) {
  snprintf(prv_selected_message()->status, STATUS_LEN, "Snoozed %s",
           (const char *)pill_menu_item_get_action_data(item));
}

static void prv_mark(PillMenu *menu, const PillMenuItem *item, void *context) {
  snprintf(prv_selected_message()->status, STATUS_LEN, "%s", pill_menu_item_get_label(item));
}

static void prv_ask_delete(PillMenu *menu, const PillMenuItem *item, void *context) {
}

// The list and the menu follow the theme, as with the system dark mode
static void prv_apply_theme(void) {
  const bool dark = s_theme == PillMenuThemeDark;
  window_set_background_color(s_window, dark ? GColorBlack : GColorWhite);
  menu_layer_set_normal_colors(s_menu_layer, dark ? GColorBlack : GColorWhite,
                               dark ? GColorWhite : GColorBlack);
}

static void prv_toggle_theme(PillMenu *menu, const PillMenuItem *item, void *context) {
  s_theme = (s_theme == PillMenuThemeDark) ? PillMenuThemeLight : PillMenuThemeDark;
  prv_apply_theme();
}

static void prv_open(PillMenuLevel *root, MenuLayer *origin);

static void prv_did_close(PillMenu *menu, const PillMenuItem *performed, void *context) {
  pill_menu_hierarchy_destroy(s_root, NULL, NULL);
  s_root = NULL;
  menu_layer_reload_data(s_menu_layer);
  if (performed && (pill_menu_item_get_action_data(performed) == (void *)prv_ask_delete)) {
    // A menu may open from did_close, as the next step
    PillMenuLevel *confirm = pill_menu_level_create(2);
    pill_menu_level_add_action(confirm, "Delete", prv_mark, NULL);
    pill_menu_level_add_action(confirm, "Cancel", prv_mark, NULL);
    prv_open(confirm, NULL);
  }
}

static PillMenuLevel *prv_build(void) {
  PillMenuLevel *replies = pill_menu_level_create(ARRAY_LENGTH(s_replies));
  for (unsigned i = 0; i < ARRAY_LENGTH(s_replies); i++) {
    pill_menu_level_add_action(replies, s_replies[i], prv_reply, (void *)s_replies[i]);
  }
  PillMenuLevel *snoozes = pill_menu_level_create(ARRAY_LENGTH(s_snoozes));
  for (unsigned i = 0; i < ARRAY_LENGTH(s_snoozes); i++) {
    pill_menu_level_add_action(snoozes, s_snoozes[i], prv_snooze, (void *)s_snoozes[i]);
  }
  PillMenuLevel *root = pill_menu_level_create(6);
  pill_menu_level_add_child(root, replies, "Reply");
  pill_menu_level_add_child(root, snoozes, "Snooze");
  pill_menu_level_add_action(root, "Mark as read", prv_mark, NULL);
  pill_menu_level_add_action(root, "Archive", prv_mark, NULL);
  pill_menu_level_add_action(root, "Delete conversation", prv_ask_delete, (void *)prv_ask_delete);
  pill_menu_level_add_action(root, (s_theme == PillMenuThemeDark) ? "Light theme" : "Dark theme",
                             prv_toggle_theme, NULL);
  return root;
}

static void prv_open(PillMenuLevel *root, MenuLayer *origin) {
  s_root = root;
  PillMenuConfig config = {
    .root_level = root,
    .colors = {.background = HIGHLIGHT, .foreground = GColorWhite},
    .did_close = prv_did_close,
    .align = PillMenuAlignCenter,
    // Round only: grow out of the selected row (or, without one, in from above), with an icon
    .window = s_window,
    .menu_layer = origin,
    .icon_resource_id = RESOURCE_ID_MORE_ICON,
    .theme = s_theme,
  };
  if (!pill_menu_open(&config)) {
    pill_menu_hierarchy_destroy(root, NULL, NULL);
    s_root = NULL;
  }
}

// --- List ------------------------------------------------------------------------------------

static uint16_t prv_num_rows(MenuLayer *menu_layer, uint16_t section, void *context) {
  return NUM_MESSAGES;
}

static void prv_draw_row(GContext *ctx, const Layer *cell, MenuIndex *index, void *context) {
  const Message *message = &s_messages[index->row];
  menu_cell_basic_draw(ctx, cell, message->from, message->status, NULL);
}

static int16_t prv_cell_height(MenuLayer *menu_layer, MenuIndex *index, void *context) {
  return 44;
}

static void prv_select(MenuLayer *menu_layer, MenuIndex *index, void *context) {
  if (!s_root) {
    prv_open(prv_build(), menu_layer);
  }
}

static void prv_window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  s_menu_layer = menu_layer_create(layer_get_bounds(root));
  menu_layer_set_callbacks(s_menu_layer, NULL,
                           (MenuLayerCallbacks){
                             .get_num_rows = prv_num_rows,
                             .draw_row = prv_draw_row,
                             .get_cell_height = prv_cell_height,
                             .select_click = prv_select,
                           });
#if PBL_ROUND
  menu_layer_set_center_focused(s_menu_layer, true);
#endif
  prv_apply_theme();
  menu_layer_set_highlight_colors(s_menu_layer, HIGHLIGHT, GColorWhite);
  menu_layer_set_click_config_onto_window(s_menu_layer, window);
  layer_add_child(root, menu_layer_get_layer(s_menu_layer));
}

static void prv_window_unload(Window *window) {
  menu_layer_destroy(s_menu_layer);
}

int main(void) {
  s_window = window_create();
  window_set_window_handlers(s_window, (WindowHandlers){
                                         .load = prv_window_load,
                                         .unload = prv_window_unload,
                                       });
  window_stack_push(s_window, true);
  app_event_loop();
  window_destroy(s_window);
}
