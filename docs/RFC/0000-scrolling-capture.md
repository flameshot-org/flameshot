# Vertical scrolling capture

**Status** Draft

**Author** [lpxiao](https://github.com/lipan118)

**Related request** [Scrolling screenshots](https://github.com/flameshot-org/flameshot/issues/1130)

## Motivation

A conversation, log, or document often spans several screens. Capturing each
viewport separately makes it easy to skip or duplicate lines. Browser page
capture helps with websites, but cannot capture a native application's
scrollable pane. Users should be able to select that pane once, inspect the
combined image, annotate it, and save or copy it with Flameshot.

## Proposed workflow

1. Scroll to the first line to include. Start `flameshot scroll` from a
   desktop shortcut. The desktop owns the binding. Existing shortcuts stay
   unchanged.
2. Hover to highlight a visible window on the current display. Click in the
   pane to scroll, or drag a rectangle for finer control. Escape cancels
   selection. For windows filling the display, reserve a narrow strip at the
   top for controls.
3. Release to begin scrolling down. A small control strip outside the region
   shows progress and offers **Finish** and **Cancel**. Repeat the shortcut
   or left-click to finish. Escape cancels without exporting. A plain click
   is consumed during capture. Moving the pointer outside the selection
   pauses scrolling. The original scroll position is not restored.
4. At the bottom, open the result in a scrollable Flameshot editor with the
   whole image selected. The user can inspect the joins and choose what to
   export. Cancel discards the session.

The initial scope is a single visible vertical pane. Horizontal panoramas,
background windows, and removing sticky elements are out of scope.

## Capture and matching

Keep platform-specific screen access and input separate from a Qt image
stitcher. Each accepted view supplies a reference for the next one. Work in
device pixels so fractional scaling does not introduce accumulated rounding
errors. Find a downward offset from unique matching scanlines, ignoring narrow
side gutters. Require several rows to agree, reject conflicting offsets, and
verify the overlapping pixels before appending only the newly exposed rows.
Store strips and flatten once when editing begins.

If fixed panes prevent the first join, estimate vertical motion in narrow
columns. Find the moving rectangle, extend through blank margins, and
verify the cropped pair with the same stitcher. Use that crop for later
frames. If a sticky heading appears later, retry alignment excluding the top
1/32 of the pane and require twelve matching scanlines instead of three.
Only newly revealed rows at the bottom are appended. If more than one
pane changes independently, manual selection can
give better results. Allow a few retries for animation to settle without
sending another wheel event.

The X11 prototype requires at least a quarter of a frame in common. It allows
up to 0.5% of compared pixels to change for small effects such as a blinking
caret. Three unchanged samples count as the end. Slow rendering can cause an
early stop. Repeated patterns, large jumps, animation, and reflow may make a
join ambiguous. If alignment fails, the display or focus changes, or a size
limit is reached, stop and offer the last verified result if one exists.
Default to discarding that partial result.

Bound the output to 32,767 pixels per dimension and 12 × 1024 × 1024 pixels
(48 MiB of ARGB32 data). Editing, flattening and clipboard transfer can need
additional memory. Keep intermediate frames in memory. Capture only content
the user is willing to include, since overlays on the selected area may appear
in the result.

## Platforms and trade-offs

The prototype builds the command on Linux when X11, XCB and XTest development
libraries are present. It grabs the selected region and sends one wheel step
at a time. Check focus, pointer position, window under the pointer, and
modifiers before sending input. Global input has a race if the user switches
targets, and wheel events can adjust controls such as sliders. Keep the
pointer over ordinary scrolling content.

A manual scrolling mode would avoid injected input and support applications
with custom scroll gestures. It needs a way to sample stable frames while the
user scrolls and to recover from scrolling too far. This is a candidate for a
common fallback. Wayland would require consent through a supported capture
portal and separate permission for any input automation. Windows and macOS
would need their own capture and permission handling. None of these backends
is implemented in the X11 prototype.

## Validation and open questions

Use generated pages with known pixel rows to check exact output across
different offsets, fractional scaling, repeated lines, cursor changes, and
size limits. Exercise cancel, early finish, focus loss, save, and clipboard
export interactively. Verify that builds without XTest retain normal capture.

Should manual scrolling be the default across platforms? Should the command
also be offered from the launcher? What output limit is appropriate for
machines with little memory and for desktop clipboard services?
