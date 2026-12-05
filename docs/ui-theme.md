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
* The tracker and tray keep their original mapping. The vertical tray label follows the selected font. Face markings, symbols and illustration geometry belong to the artwork.

Use the shared style bindings for live widgets. Theme previews take a temporary palette snapshot so browsing leaves the game behind the menu unchanged.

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
