# Adaptive GTK4 instrument layouts

The serial viewport has first claim on window height without crushing button or input borders against their labels. At 720–760 logical pixels high, a collapsed workspace must give the viewport at least 78% of the inner window height at standard desktop font sizes (<= 14 pt), 75% at 17 pt, and 72% at larger accessibility sizes (20–22 pt+). Measure the widget that actually draws or scrolls serial content. A notebook page or a bezel also includes chrome and overstates the available space.

## Choosing a container

| Surface | Layout | Resize behavior |
| --- | --- | --- |
| Connection and send strips | Priority overflow | Move lower-priority controls into one overflow menu per strip. Keep controls on one line. |
| Quick-command deck and dialog action banks | Height for width | Wrap complete controls. Let the containing panel request the height of all its lines. |
| Device identifiers and filesystem paths | Bounded selection | Provide the full value in a tooltip. Ordinary localized choices need their full width. |
| Instructions and descriptions | Wrapping label | Use word/character wrapping so an unbroken translated word can move onto another line. |
| Terminal data and editable values | Scrollable content | Preserve cursor navigation, selection and scrolling inside the viewport. |

A resting workspace uses the notebook header, a connection/status strip and a send strip. Put optional line signals, recording, presentation settings and advanced controls behind a trigger. Keep timed sending and command decks available from the composer. Opened content can use more space while the user is interacting with it.

## Runtime metrics

Link the `tio-adaptive-ui` target against GTK 4.12 or later. Install the metrics provider once per display on the GTK main thread. The application's `tio_retro_install_css()` does this during startup. A new host can call `tio_ui_adaptive_metrics_install(display)` after loading its theme. Call `tio_ui_adaptive_metrics_refresh(display)` when applying an application-specific language or font preference.

`tio_ui_adaptive_metrics_measure(widget)` returns a `TioUiAdaptiveMetrics` value in logical pixels. It reads Pango ascent, descent and recommended height, then measures the logical and ink rectangles of `Ag中文gy123`, including fallback glyphs. A label also contributes its actual layout. Ink above or below a line's logical rectangle contributes to the corresponding inset. The cap guard covers rasterization at the current surface scale. When converting a safe outer control height into CSS, subtract padding and borders to obtain the CSS content minimum. Adding those insets twice costs terminal space at every font size.

The metrics provider installs sizing rules above the application's Braun palette. Text size, translated copy, window scale and font fallback belong to the measured window. Dialog and card controls use generous optical vertical padding (5–7 px) with at least a 28 px control height, while single-row workspace strips (notebook header, connection strip, send composer) use a slightly tighter compact tier (3–4 px vertical padding, preserving full Pango line-height and clear spacing around text and CJK glyphs). Terminal scrollback has its own font. Leave colors, keycap skirts, focus treatment and surface shading in the theme.

## Adding a control

```c
GtkWidget *bar = tio_adaptive_bar_new(4);
GtkWidget *send = gtk_button_new_with_label(_("Send"));
tio_adaptive_bar_append(bar, send, 100);
```

Assign a higher priority to an operation that should remain visible longer. Connect signals, actions, accessibility properties and translated text on the control. Keep related items together when separating their label and input would make the overflow menu ambiguous.

Size choices against every translated string in their model. A test of the currently selected short value cannot detect a long value that appears after the user changes the selection. Treat arbitrary device paths as a separate input case. Avoid max-width settings and ellipsization on actions, tab titles and dialog captions.

A macro deck uses the same GTK widgets across line breaks.

```c
GtkWidget *deck = tio_adaptive_wrap_box_new(3);
tio_adaptive_wrap_box_append(deck, gtk_button_new_with_label(_("Reset")));

const char *modes[] = {_("Text"), "HEX", NULL};
GtkWidget *mode = gtk_drop_down_new_from_strings(modes);
tio_adaptive_dropdown_configure(GTK_DROP_DOWN(mode), FALSE);
tio_adaptive_bar_append(bar, mode, 40);
```

A bar takes ownership of each unparented child. Keep a pointer to the control if its action or state will change. Its parent can become the overflow popover during a resize. A GTK size group connects the popover to a measurement proxy so a label change inside a closed menu can invalidate the bar's size request. Give a wrap box its gap at construction and use its append helper. `GtkBox` spacing and orientation setters expect GTK's stock box layout manager.

Use `tio_adaptive_label_configure()` for wrapping explanatory text. Use `tio_adaptive_window_clamp_min()` after populating a dialog and before first presentation. Let GTK measure the localized contents and retain the user's ability to resize. A single oversized control may need a scrollable area even when the enclosing window fits the monitor.

## Porting and verification

Keep the adaptive sizing provider and the application's color palette separate. An application supplies its own colors, borders, gradients and focus appearance. Use GTK logical pixels for layout. A capture rendered at twice that resolution still exercises the original logical allocation.

Exercise live windows and popovers under a functioning GTK display. Check the allocated width as well as the requested width so a window silently growing to its minimum cannot pass a narrow-width case. Measure the viewport with optional panels collapsed, then open the folded controls and inspect their content on their own native surfaces. Exercise the resize in both directions so an action lost during reparenting cannot pass as a clean layout.

Run the production gate against a configured native or VTE build with a display available.

```sh
ctest --test-dir "$build" --output-on-failure -R '^ui-adaptive-matrix$'
```

The matrix draws its locales from the PO catalogs plus English. Each backend exercises a serial session over an owned PTY in light and dark themes at 10, 13, 17 and 22 points. Each width (680, 960 and 1280 logical pixels) is checked at both 720 and 760 pixels tall with optional panels collapsed. At 760 it also inspects the highlighted terminal, popovers and dialogs. `ui-text-audit` contains negative controls for clipped glyphs and actual Pango ellipsization. `ui-adaptive-components` exercises the reusable widgets themselves. Add each new dialog or disclosure to the corresponding backend fixture so its open state is represented.

For one diagnostic cell, use the same isolated test runner as CTest. The proof command additionally records 2× renderings at 13 and 20 points.

```sh
python3 tests/ui_adaptive_runner.py "$build/ui-adaptive-matrix-test" --case zh_CN dark 22 680
TIO_ADAPTIVE_PROOF_DIR="$MYGIT_EVIDENCE_DIR/captures" \
  python3 tests/ui_adaptive_runner.py "$build/ui-adaptive-matrix-test" --proof
```
