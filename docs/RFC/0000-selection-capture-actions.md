# Reuse the current selection for scrolling screenshots and region recording

**Status** — Proposed for discussion by @Gu-Ue

## Decision requested

Should Flameshot let an optional capture backend take over the rectangle a user
has already selected? The first two use cases are a scrolling screenshot
([#1130](https://github.com/flameshot-org/flameshot/issues/1130)) and a silent
region recording ([#172](https://github.com/flameshot-org/flameshot/issues/172)).
The decision here concerns the handoff and session controls. Each backend
could be reviewed and enabled independently.

## User experience

Consider documenting a long settings pane. The user frames the pane once,
excluding the sidebar and a private account name. Asking them to repeat that
selection in another tool risks including the very content they excluded.

1. After selection, show **Scrolling screenshot** and **Record region** alongside
   Copy for available, enabled backends. Ordinary capture stays unchanged.
2. On an explicit click, freeze the bounds and dismiss the editor. Wait for
   the overlay to disappear before taking the first live frame. If the editor
   contains annotations, explain that live capture excludes them and allow
   the user to go back before discarding edits.
3. Keep the rectangle visible with a click-through border. Place controls
   outside it. If no space is available, use a control surface excluded from
   capture or ask the user to adjust the selection before starting.
4. **Finish** saves the result and copies the image or a file reference for
   video. **Cancel** discards temporary output and leaves the clipboard intact.
   Neither action needs a new global shortcut.

### Scrolling screenshot

The user scrolls down in the original application. Match consecutive frames
in the overlap and append only new rows. Ignore stationary frames. On an
ambiguous match, keep the last accepted frame, show the accumulated height
and ask the user to scroll back. Repeated rows, sticky headers and animations
can produce false matches. Start with manual vertical scrolling, bound memory
use and let the user finish a partial result when the limit is reached.

### Record region

Show elapsed media time and **Pause**, **Cancel** and **Finish**. While paused,
freeze the timer, change the border color and display **Paused** and **Resume**
so color alone never conveys state. Finishing from pause must drain the encoder
without capturing another frame. Exclude audio and live drawing from the
initial scope. Coordinate with the [GIF recording proposal](https://github.com/flameshot-org/flameshot/pull/5043)
to avoid two competing selection or overlay implementations.

## Integration and boundaries

- Offer the actions only for interactive desktop captures. Keep file editing,
  scripted exports and existing command-line behavior unchanged.
- Resolve the selection through the same screen transform used for capture.
  Pass a screen identifier, the rectangle in source pixels and the requested
  operation to the backend. Reject an unsupported multi-screen selection
  before starting. Stop if display changes invalidate the mapping.
- A backend advertises supported operations and reports progress, pause state,
  completion or failure. Keep session controls in Flameshot. An optional
  backend can own frame acquisition, stitching or encoding without requiring
  every installation to ship a video stack. Avoid arbitrary shell commands
  from configuration.
- Require platform consent for live capture. A screenshot grant alone does
  not authorize a stream. If a portal or OS cannot provide the requested
  region, fail visibly without silently expanding capture to the full screen.
- Publish the result only after a successful write. Report clipboard failure
  separately so the user can still locate the saved file.

## Alternatives and costs

An external script can already consume selection geometry. That is useful for
automation but requires users to arrange launch, status, cancellation and
clipboard handling themselves. A built-in recorder would simplify discovery
but add codecs, permissions and maintenance across platforms. An optional
backend still costs us a lifecycle API and tests. A smaller first step would
be to validate the handoff with scrolling screenshots alone.

## Prototype evidence and acceptance tests

A local Flameshot 15.0.0 prototype on Ubuntu 24.04 with GNOME X11 used two
toolbar actions and a separate GTK helper. It used GStreamer for VP8/WebM
and manual scrolling with overlap matching. These are observations from
one setup, not dependencies proposed for all platforms.

- A 399 × 299 selection produced a 399 × 299 video and a 399 × 779 image
  after six 80-pixel scrolls, without a second selection.
- A solid red test screen appeared only during pause. Decoding all 99 frames
  after resuming found no red frames. Finishing directly from pause also
  produced a decodable file. Cancelling preserved the previous clipboard.
- Before enabling another backend, repeat those checks at fractional scale
  and negative monitor offsets. Test permission denial, display removal,
  insufficient disk space, ambiguous overlaps and controls near screen edges.

## Open questions

Would maintainers prefer a narrow handoff to an external companion or an
optional module within Flameshot? Which platforms should be required for the
first implementation, and should scrolling capture be reviewed first?
