# pebble-pill-menu

The PebbleOS round action menu, for Pebble apps. On round watches the actions slide
in beside a circle that grows out of the row you opened them from, as the firmware's
own menus do (Alarms, notifications). Rectangular watches get the SDK `ActionMenu`.

The API is the `ActionMenu` API renamed: `action_menu_*` becomes `pill_menu_*`,
`ActionMenu*` becomes `PillMenu*`.

![Opening out of a list row on Gabbro](docs/gabbro-open.png)

Closing plays the opening backwards, into the row:

![Closing on Gabbro](docs/gabbro-close.png)

Light and dark themes, as the firmware's round menus look with the system dark
mode off and on:

![Light theme on Gabbro](docs/gabbro-light.png)

![Dark theme on Gabbro](docs/gabbro-dark.png)

Chalk, with the same geometry scaled to its 180 px screen:

![Opening on Chalk](docs/chalk-open.png)

Emery, and every other rectangular watch: the SDK `ActionMenu`, from the same calls.

![The ActionMenu on Emery](docs/emery-fallback.png)

`Thin` levels, such as emoji, are a grid:

![An emoji grid on Gabbro](docs/gabbro-grid.png)

## Platforms

| Platform | Shape | What you get |
| --- | --- | --- |
| gabbro (Pebble Round 2) | round | the pill menu, with touch |
| chalk (Pebble Time Round) | round | the pill menu |
| aplite, basalt, diorite, emery, flint | rect | the SDK `ActionMenu`, inline, no code added |

The firmware draws this menu on round watches only and uses its `ActionMenu` on
rectangular ones, so this package does the same.

Added code: about 8 KB on gabbro and 7.3 KB on chalk, and nothing on rectangular
platforms. While open, the menu takes a few hundred bytes of heap plus a snapshot
of the part of its origin that is on screen, one byte per pixel: about 11 KB for
a list row on gabbro, 8 KB on chalk. A taller origin, such as a long message,
takes at most half the free heap and never more than 32 KB.

## Install

Add the package to your app's `package.json`:

```json
"dependencies": {
  "pebble-pill-menu": "github:TomBolger/pebble-pill-menu"
}
```

Pin a tag or commit for reproducible builds, e.g.
`"github:TomBolger/pebble-pill-menu#v1.0.0"`. Then include it:

```c
#include <pebble-pill-menu/pebble-pill-menu.h>
```

It builds with SDK 4.x and `sdkVersion` `"3"`. The repository carries the built
`dist.zip` the SDK links against, so nothing more is needed.

## Example

```c
static void prv_delete(PillMenu *menu, const PillMenuItem *item, void *context) {
  delete_message(pill_menu_item_get_action_data(item));
}

static void prv_did_close(PillMenu *menu, const PillMenuItem *performed, void *context) {
  pill_menu_hierarchy_destroy(pill_menu_get_root_level(menu), NULL, NULL);
}

static void prv_select(MenuLayer *menu_layer, MenuIndex *index, void *context) {
  PillMenuLevel *root = pill_menu_level_create(2);
  pill_menu_level_add_action(root, "Delete", prv_delete, &s_messages[index->row]);
  pill_menu_level_add_action(root, "Archive", prv_archive, &s_messages[index->row]);
  PillMenuConfig config = {
    .root_level = root,
    .colors = {.background = GColorCobaltBlue, .foreground = GColorWhite},
    .did_close = prv_did_close,
    // Round only: grow out of the selected row, with an icon in the circle
    .menu_layer = menu_layer,
    .icon_resource_id = RESOURCE_ID_MENU_ICON,
  };
  pill_menu_open(&config);
}
```

[`example/`](example) is a complete app with sub-levels and a second menu
chained from `did_close`. Build it with `pebble build` in that directory.

## Migrating from ActionMenu

Rename. Then, on round, say where the menu comes from.

Before:

```c
ActionMenuLevel *root = action_menu_level_create(2);
ActionMenuLevel *modes = action_menu_level_create(3);
action_menu_level_add_child(root, modes, "Travel mode");
action_menu_level_add_action(root, "Remove", prv_action, (void *)100);
/* ... */
ActionMenuConfig config = {
  .root_level = root,
  .colors = {.background = GColorChromeYellow, .foreground = GColorBlack},
  .align = ActionMenuAlignCenter,
  .context = data,
  .did_close = prv_did_close,
};
data->menu = action_menu_open(&config);

static void prv_action(ActionMenu *menu, const ActionMenuItem *item, void *context) {
  int action = (int)action_menu_item_get_action_data(item);
  /* ... */
}

static void prv_did_close(ActionMenu *menu, const ActionMenuItem *item, void *context) {
  action_menu_hierarchy_destroy(action_menu_get_root_level(menu), NULL, NULL);
}
```

After:

```c
PillMenuLevel *root = pill_menu_level_create(2);
PillMenuLevel *modes = pill_menu_level_create(3);
pill_menu_level_add_child(root, modes, "Travel mode");
pill_menu_level_add_action(root, "Remove", prv_action, (void *)100);
/* ... */
PillMenuConfig config = {
  .root_level = root,
  // The menu's highlight colour, so the circle grows out of the row it is in
  .colors = {.background = GColorBlue, .foreground = GColorWhite},
  .align = PillMenuAlignCenter,
  .context = data,
  .did_close = prv_did_close,
  .menu_layer = data->menu_layer,
};
data->menu = pill_menu_open(&config);

static void prv_action(PillMenu *menu, const PillMenuItem *item, void *context) {
  int action = (int)pill_menu_item_get_action_data(item);
  /* ... */
}

static void prv_did_close(PillMenu *menu, const PillMenuItem *item, void *context) {
  pill_menu_hierarchy_destroy(pill_menu_get_root_level(menu), NULL, NULL);
}
```

| ActionMenu | pebble-pill-menu |
| --- | --- |
| `ActionMenu`, `ActionMenuLevel`, `ActionMenuItem` | `PillMenu`, `PillMenuLevel`, `PillMenuItem` |
| `ActionMenuConfig` | `PillMenuConfig`: the same fields, plus round-only ones |
| `ActionMenuPerformActionCb`, `ActionMenuDidCloseCb`, `ActionMenuEachItemCb` | `PillMenuPerformActionCb`, `PillMenuDidCloseCb`, `PillMenuEachItemCb`, same shapes |
| `ActionMenuAlignTop/Center`, `ActionMenuLevelDisplayModeWide/Thin` | `PillMenuAlignTop/Center`, `PillMenuLevelDisplayModeWide/Thin` |
| `action_menu_open`, `_close`, `_freeze`, `_unfreeze`, `_set_result_window`, `_get_context`, `_get_root_level` | `pill_menu_*` |
| `action_menu_level_create`, `_add_action`, `_add_child`, `_set_display_mode` | `pill_menu_level_*` |
| `action_menu_hierarchy_destroy`, `action_menu_item_get_label`, `_get_action_data` | `pill_menu_hierarchy_destroy`, `pill_menu_item_get_*` |

### Round-only config

All optional, and ignored on rectangular watches:

| Field | |
| --- | --- |
| `window` | The window to open over; the top window by default. |
| `menu_layer` | Grow out of this menu's selected row. The menu finds the highlight on screen in `colors.background`, so set that to the menu's highlight colour. |
| `origin` | Or give the shape to grow out of yourself, a `GRect` and corner radius in window coordinates, e.g. a selected message bubble. |
| `theme` | `PillMenuThemeLight` (the default) or `PillMenuThemeDark`. |
| `icon_resource_id` | A PDC image (`"type": "raw"` resource) held by the circle. |
| `icon_bitmap`, `icon_tint` | Or a `GBitmap` held by the circle, such as a PNG resource, optionally recoloured. |
| `rows` | Background and text colour of the rows, overriding the theme. |
| `vibe_at_ends` | Pulse when Up or Down is pressed at an end of the list. |
| `touch_bridge_disabled` | Set if your window keeps its touch bridge disabled, so the menu leaves it so when it closes. |

Without `menu_layer` or `origin`, a small circle grows in from just above the
screen and swings round to the left edge.

### Themes

The firmware draws its round menus' rows black on white, or white on black
with the system dark mode on. In both, the circle and the selected row's pill
are the highlight colour, with white text, and the icon keeps its own colours.
`theme` picks the rows' colours:

| | Light (default) | Dark |
| --- | --- | --- |
| Rows' background | white | black |
| Rows' text | black | white |
| Circle and selected pill (`colors.background`) | the rows' text colour, unless given | the same |
| Selected text (`colors.foreground`) | black or white, whichever reads, unless given | the same |

Explicit `colors` and `rows` override the theme. A `colors.background` that is
the rows' background, which would leave the circle invisible, is taken as
unset, and so is a `colors.foreground` that is the same as the circle. The firmware defaults to dark
mode off, hence light. To follow your app's own dark setting, pass it in each
config, including menus you open from `did_close`. If it can change while a
menu is open, call `pill_menu_set_colors()` to recolour that menu. On firmware with the
`DarkModeService` you can follow the system setting with
`dark_mode_service_peek()`.

On rectangular watches the theme does nothing: the SDK `ActionMenu` has no
theme to pass it to.

### Bitmap icons

`icon_bitmap` takes a palettized or 8-bit `GBitmap`, such as a PNG resource,
when you have no PDC icon. The menu copies it on opening, with `icon_tint`
applied to its opaque pixels, so you may destroy yours in `did_close`. The
firmware scales PDC icons point by point as the circle grows; a bitmap is
scaled by nearest pixel instead. It is below full size only for the first
few frames of the motion.

### Differences from ActionMenu

On rectangular watches there are none: the calls are `ActionMenu` calls.

On round watches:

- **No window of its own.** The menu draws over your window and takes its
  clicks while open. So your window gets no `disappear`/`appear` around it, as it
  does when an `ActionMenu` pushes its window: refresh in `did_close`. Close the
  menu (`pill_menu_close(menu, false)`) before you pop or destroy its window.
- **Back after closing.** Subscribing to Back marks a window as handling Back for
  good, so after closing, the menu leaves a small click provider on your window.
  It makes Back pop the window again, then calls yours. If your provider takes
  Back, yours wins. `window_get_click_config_provider()` returns that wrapper.
- **Result windows** are pushed at once, over the menu. The menu then closes
  without animation, as the firmware's hosted menus do.
- **One menu at a time.** `pill_menu_open()` returns NULL while another is open
  or closing. Opening one from `did_close` works.
- **Levels are not ActionMenuLevels on round.** Don't mix the two, or poke at
  their fields.
- `align` is ignored: rows are laid out around the middle of the screen.
  There are no separators.
- **`Thin` levels are a grid**, three to a row, as the firmware's ActionMenu
  draws them on round. Up and Down move one item at a time, and the selected
  item sits on a pill in the menu colour, round for a glyph and as wide as a
  longer label.
- **Touch (gabbro):** tap a row to do it, swipe right to close. A drag moves
  the rows with the finger when they don't all fit, and does nothing when they
  do. The pill stays on its row, or, where that row would leave the screen,
  at the edge, on the row under it; nothing is done until a tap or Select.
  On lifting, the rows settle onto their rows with a Moook, or coast on after
  a flick and rubber-band at the ends, as the firmware's touch lists do. This
  uses the SDK's gesture recognizers. The firmware hands an app's recognizers
  touches only once the app has called `app_touch_navigation_enable(true)` and
  the user has Touch on, as for a MenuLayer. While open, the window's touch
  bridge is turned off, and back on when the menu closes. Not yet tried on a
  watch.
- **A held Select.** If your window subscribes a long click on Select, the SDK
  holds single clicks back until the button comes up, which delays opening.

## Firmware that draws ActionMenus this way

Some PebbleOS builds for round watches show every app's plain `ActionMenu` as
this menu already: `action_menu_open()` opens it in a window of its own, the
circle swinging in from above the screen, with the rows in the system dark
mode and the end-of-list pulse as the user set it. On those, an app needs no
package for that look, and the firmware's menu costs it no code.

The package is still what gives you, on any firmware:

- the circle growing out of the row or shape the menu opened from
  (`menu_layer`, `origin`), and closing back into it;
- an icon in the circle, themes and row colours;
- the same menu on firmware that draws the `ActionMenu` with its ring, such as
  older releases and every Chalk watch.

If you need none of these, call `action_menu_open()` and let the firmware
choose. The firmware's menu needs a build for the watch's own display: an app
built only for Chalk runs on a Pebble Round 2 at 180 px, where the firmware
gives it the `ActionMenu` with its ring, while this package draws its menu at
that size.

## How close is it to the firmware menu?

The geometry, timing, curves and integer math are the firmware's, from
`pill_action_menu.c`, down to how the large shapes' edges are blended. In the
emulator, the frames line up with the firmware's at the same times:

![Firmware Alarms menu above, this package below](docs/compare-firmware.png)

Where it can't be identical, because apps can't reach firmware internals:

- **Finding the row.** The firmware reads the MenuLayer's highlight. The package
  finds it on screen on the menu's first frame, so the motion starts one frame
  later. Its corner radius is measured, so it also grows out of a square band,
  such as the highlight the SDK firmware draws.
- **The row's content inside the shape** is a snapshot taken when the menu
  opens. The firmware redraws the row instead. An action that changes the row
  shows once the menu has closed, and the menu closes into the row it opened
  from.
- **The menu's own highlight** is covered as it slides away, instead of hidden.
- **End-of-list pulse** follows `vibe_at_ends`. The firmware follows the user's
  menu setting, which apps can't read.
- **Selection callbacks** per level (`selection_changed`) aren't in the SDK.
- **Chalk** has no firmware build. The Gabbro geometry is scaled from 260 to
  180 px.
- The notification **banner** opening is firmware-only. Its "no banner" case is
  the swing in from above.

## Building the package

```sh
pebble build      # builds build/ and dist.zip
```

Commit `dist.zip` with any source change: apps that depend on the repository
link against it.

## License

Apache-2.0. Ported from the PebbleOS firmware.
