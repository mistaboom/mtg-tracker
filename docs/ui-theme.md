# Changing the tracker UI

Start with [the shared dimensions](../main/ui_theme.h) and [the widget builders and text roles](../main/ui_theme.c). Change a common default to update every component that inherits it. Change a component default to narrow the effect. Keep each screen responsible for its content and interactions.

| To change | Edit |
| --- | --- |
| Button curvature | `MTG_BUTTON_RADIUS` feeds action, menu, keyboard and ability radii. Circular edit controls and sliders keep their shape. |
| Spacing | `MTG_SPACE_*` feeds page, section and keyboard spacing. Use `MTG_ROW_GAP` for stacked actions and `MTG_ACTION_GAP` for pairs. |
| Footer alignment | `MTG_PAGE_INSET`, `MTG_FOOTER_INSET` and `MTG_ACTION_HEIGHT` position single and paired actions. Use `mtg_footer_action` for the bottom row and `mtg_row_action` above it. |
| Menu titles | `mtg_page_title` uses the expanded section title role, `MTG_TITLE_TOP` and `MTG_TITLE_HEIGHT`. A long title fits down within the same bounds. |
| Text | `text_styles` assigns ink and compact or expanded size limits. Fitted labels use the selected family. Font samples show their candidate family. |

## Color roles

[Presets](../main/theme_presets.def) supply accent, title, material tint and background. The [palette builder](../main/ui_palette.c) derives readable inks for the display's RGB565 precision. Use a role even when two colors happen to match in the current theme.

* Titles use title ink. Row names and ordinary navigation use body ink.
* Values, samples and choices use the accent. Text over a tappable surface uses action ink so it stays readable while pressed.
* The material tint colors surfaces and pressed states. Selected rows and primary actions use an accent fill with contrasting lettering. Disabled controls use a muted outline and text.
* The expanded tracker section has a solid focus color. Only the transition between Tracker and Transfers fades that fill toward the page background. It matches the background a quarter of the way to Transfers and fades back in during the last quarter of the return swipe. Compact sections, text, controls and dividers keep their normal colors.
* The vertical tray label follows the selected font. Face markings, symbols and illustration geometry belong to the artwork.

Use the shared style bindings for live widgets. Theme previews take a temporary palette snapshot so browsing leaves the game behind the menu unchanged.

## Scrolling menus

Build a new menu with `mtg_menu_list`. It sets the standard margins and calls `mtg_action_list`, which you can also use directly for a custom viewport. Both inherit the same drag behavior and display updates without a screen-specific callback. A drag keeps tracking outside the viewport, stops at the first or last row, and responds immediately when the finger reverses. A flick can still coast within the list.

Add rows as children of the list. Keep pinned controls on its parent. Use `mtg_action_list_fit` to center short lists and `mtg_fade_scroll_edges` for optional edge fades. A plain LVGL container has its own default scroll behavior.

## Rendering motion

Choose the smallest area that moves together. The [display driver](../main/board_display.h) consumes each request on the next refresh. Keep requesting updates through momentum and snapping. With no request, ordinary changed-region updates resume automatically.

| Interaction | How a component participates |
| --- | --- |
| Stationary controls | Use normal LVGL invalidation. The driver compares rendered pixels with its copy of the panel and skips unchanged areas. |
| A moving piece | Pass the previous and current bounds in display coordinates to `board_display_present_motion`. It invalidates their combined footprint so clearing the old position and drawing the new one can share a transfer. |
| A scrolling list | Use `mtg_action_list` or `mtg_menu_list`. Both request a single window for the visible list as it moves. Rows, fades and the scrollbar are drawn from current data. A custom scrolling widget can call `board_display_present_region` alongside its usual invalidation. |
| Horizontal navigation | The navigator can reuse images of both stationary pages. Plain pages use changed rectangles in horizontal strips, which avoids sending large areas of unchanged background. Mark a textured page with `page_slide_prefer_full_frame` to use one continuous write in either direction. |
| Dense motion | Call `board_display_present_frame` on each displacement, as the vertical dice picker does. This takes priority over smaller requests. |

For a page that changes appearance during a specific transition, return a slide effect for that page and neighbor in `slide_effect`. The navigator keeps that page live, applies the effect during dragging and settling, and resets it when the transition ends.

Call `page_slide_invalidate_page` when updates could change artwork outside the exposed area of a sliding page. Use `page_slide_invalidate_snapshot` for changes shared by both pages.

Large moving regions reuse the spare page in external RAM. If it is unavailable or LVGL merges the region into a larger redraw, normal strip updates can still display the change. A continuous panel write reduces gaps between strips, but the board lacks a connected panel refresh signal. Check slow drags, fast flicks, reversals and the final settled image on hardware.

## Leaving a page

Use **Back** for navigation. On a saved-value editor, call `mtg_edit_actions_update` whenever the draft or saved baseline changes. A difference enables **Save** and changes **Back** to **Cancel**. Returning to the saved value reverses both changes. Use **Cancel** for abandoning an operation, **Close** for dismissing a notice and **Done** for finishing. Name a consequential action directly, such as **Remove**.

## Checking a change

With the board dependencies installed, run the host suite from the checkout.

```sh
cmake -S tests/host -B build/host -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/host -j4
ctest --test-dir build/host -j3 --output-on-failure
```

Inspect the rendered PPM frames in the build directory. The settings tests exercise every palette transition and switch fonts over each tray card. The theme tests check normal, pressed, selected and disabled colors, including synthetic light and low-contrast palettes. Keep gesture thresholds, panel cutouts and artwork dimensions independent of menu spacing.
