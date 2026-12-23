# Your page on the screen

A plug-in can draw its own picture in the host's page body through the `org.sixteen.screen` extension (SPEC 9, The
plug-in's screen). Without it, hosts show their own page of the plug-in's parameters, which is enough for many
effects: the template's filter has no page. The template's synth has one, in `template/src/synth_screen.cpp`.

![The template synth's page](images/template-synth-page.png)

Its four panels: a touch pad for cutoff and resonance, the envelope's shape, the other settings, and one light per
sounding voice. The big knob steps through the waveforms.

## How the host shows your page

- The host keeps its own header and its encoder strip and gives you the body between them: a canvas of at most 780 x
  285 pixels on the unit, shown 1:1.
- The host provides a way to replace the effect in the current slot, including while a custom editor is open
  ([SPEC 9.8](../SPEC.md#9-the-plug-ins-screen)). Your canvas holds the effect's own controls.
- Pixels are 32-bit `0xAARRGGBB` with straight alpha; paint opaque pixels (`0xFF......`). Rows are `stride` pixels
  apart, and `stride` may be larger than the width: never write past a row's width or below the last row.
- Every call of the extension comes on the host's main thread, except `request_redraw`, which any thread may call.
- The six encoders keep following your remote-controls pages while your page is open ([parameters.md](parameters.md)).
  If your page has tabs or sections, call `suggest_page` each time it opens and each time a tab is tapped, so that the
  encoders match what the player sees ([how](parameters.md#keep-the-encoders-on-the-page-you-show)).

## Version 2: draw only what changed

`get_extension(SIXTEEN_EXT_SCREEN)` returns a `sixteen_plugin_screen_t` (`include/sixteen/screen.h`). Fill in
`struct_size` and `version` so later versions can add fields:

```cpp
const sixteen_plugin_screen_t SynthScreen::kVersion2 = {sizeof(sixteen_plugin_screen_t),
                                                        SIXTEEN_SCREEN_VERSION,
                                                        preferredSize,
                                                        open2,
                                                        close2,
                                                        render2,
                                                        touch2,
                                                        turn2,
                                                        nullptr}; // the selector's push does nothing here
```

1. **Size.** `preferred_size` says what you would like. The host clamps it (780 x 285 at most, no side under 32) and
   passes the real size to `on_open`. Lay out to that size; the template computes its panels there.
2. **Render.** The host calls `render(surface, force_full, dirty, max_dirty)`:
   - `force_full`: paint every pixel and report one rectangle covering the canvas.
   - Otherwise paint only what changed and list those rectangles in `dirty`, at most `max_dirty` of them (16 today).
     More changes than that: report one rectangle around them all. Return the count; 0 means nothing changed.
   - A pixel you change outside the rectangles you report may never reach the screen. The checker fills the canvas
     with a pattern and fails a render that changes anything it did not report.
3. **When it renders.** Only when you ask, after an input you consumed, or for a new canvas. Ask with the host's
   `request_redraw` (`org.sixteen.screen-host/2`) when something on your page changed. The host merges requests and
   slows redraws when the audio is busy, so ask freely but not in a loop.

The template keeps a copy of what each panel shows. `render` compares it with the current values, repaints only
the panels that differ, each with its own rectangle as the clip, and reports those rectangles:

```cpp
for (int p = 0; p < kPanels; ++p)
{
    const auto panel = static_cast<Panel>(p);
    if (! full && ! differs(panel, now, shown_))
        continue;
    const Rect r = rect_[p].intersect({0, 0, c.width(), c.height()});
    if (r.empty())
        continue;
    c.setClip(r); // this panel cannot paint outside its own rectangle
    draw(c, panel, now);
    painted[count++] = r;
}
```

To ask for a render, it sets a flag once and calls the host, from whatever thread noticed the change (a host's
parameter edit on the audio thread, a voice starting, a preset load on the main thread). `render` clears the flag
before it reads the values. The flag and the values are different atomics, so each side needs a fence: then either
`render` reads the new value, or the change finds the flag cleared and asks again. With relaxed operations alone, an
ARM processor may let both miss, and the page keeps an old value.

```cpp
void PluginBase::screenChanged() // any thread, after the value is stored
{
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (hostScreen_ && ! redrawAsked_.exchange(true, std::memory_order_relaxed))
        hostScreen_->request_redraw(host_);
}

void PluginBase::screenRendered() // render, before it reads the values
{
    redrawAsked_.store(false, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_seq_cst);
}
```

Read values the audio thread writes through atomics, as the template does with its parameters and its voice mask;
never lock a mutex the audio thread also takes.

## Touch and the big knob

- `touch(phase, x, y)` gives `SIXTEEN_TOUCH_DOWN`, `MOVE` and `UP` in canvas pixels. Return true when you used it; the
  host then renders on its next frame. Return false for touches you ignore.
- `selector_turn(delta)` is the big knob, positive clockwise; `selector_push` its push. Same return rule.
- A drag that starts on a control should keep that control until the finger lifts, even if it leaves the control.
- A finger's reported position can drift while it taps. Choose the target of a tap at `DOWN`, keep it, and accept the
  tap when the finger lifts on the same target or within about 25 pixels of where it went down (SPEC 9.9). Never act on
  the neighbour the finger drifted to. Mouse clicks on a desktop do not show this fault, so try your page on the SP-16.
- A continuous control can follow the finger at once. Where one spot takes both a tap and a drag, treat the first
  25 pixels as a tap.
- Draw a control that has no effect in the current mode dimmed, but let the player set it: its value counts again when
  the mode changes, and a control that ignores the finger looks broken.
- When a touch or the selector changes a parameter, send it to the host in a gesture, a tap or a step as `BEGIN`,
  value and `END` at once ([parameters.md](parameters.md#gestures)). If the page closes or the canvas changes during a
  drag, end the gesture then: no `UP` arrives after `on_close` (SPEC 9.7).

```cpp
bool SynthScreen::touch(int32_t phase, int32_t x, int32_t y)
{
    using G = PluginBase::Gesture;
    if (phase == SIXTEEN_TOUCH_DOWN && ! rect_[kPad].contains(x, y))
        return false;
    if (phase != SIXTEEN_TOUCH_DOWN && ! dragging_)
        return false;
    // ... set cutoff and resonance from x and y, begin / end the gestures
```

A button that acts when the finger lifts remembers where it went down:

```cpp
constexpr int32_t kTapDrift = 25; // pixels a finger may move during a tap

bool MyScreen::touch(int32_t phase, int32_t x, int32_t y)
{
    if (phase == SIXTEEN_TOUCH_DOWN)
    {
        target_ = buttonAt(x, y); // the button is chosen here and nowhere else
        downX_ = x;
        downY_ = y;
        return target_ >= 0;
    }
    if (phase != SIXTEEN_TOUCH_UP || target_ < 0)
        return target_ >= 0;
    const bool near = std::abs(x - downX_) <= kTapDrift && std::abs(y - downY_) <= kTapDrift;
    if (near || buttonAt(x, y) == target_)
        press(target_);
    target_ = -1;
    return true;
}
```

## Version 1 for older hosts

Some hosts have only version 1 (`org.sixteen.screen/1`, `include/sixteen/screen-v1.h`; [hosts.md](hosts.md) says
which). Offer both: a host that has version 2 uses it. Version 1 differs in three ways:

- the canvas is always 780 x 285;
- the host calls `render(surface, force_full)` at its frame rate while the page is open, and you return whether
  anything changed (never change a pixel and return false);
- `knobs()` may name the six encoders' parameters and the strip's title. Leave it null to let the host page through
  your parameters six at a time in their order.

The template shares all its drawing between the two; version 1 simply drops the list of rectangles:

```cpp
bool render1(const void* p, const sixteen_screen_surface_v1_t* s, bool full)
{
    Canvas c(s->pixels, s->width, s->height, s->stride);
    sixteen_screen_rect_t dirty[SIXTEEN_SCREEN_MAX_DIRTY];
    return screenOf(p).paint(c, full, dirty, SIXTEEN_SCREEN_MAX_DIRTY) > 0;
}
```

## Design

- **Legible at arm's length.** Your page is read from where the hands are, often standing. The template draws
  labels with its 5 x 7 font at scale 2 (14 pixels tall) and main values at scale 3 (21 pixels), light on dark, with
  one accent colour. Test your page at its real size on the unit, not zoomed in on a desktop monitor.
- **Large touch targets.** Fingers are wide: make controls you drag or press big, and put space between them. The
  template's pad is about 300 x 260 pixels.
- **Show values as text** next to graphics, in the same words as your parameter texts.
- **Art, fonts and names you may ship** ([licensing.md](licensing.md#fonts-and-art)). Render the glyphs you need
  into a table at build time, as the template stores its hand-drawn font.
- **Keep render cheap.** It runs on the main thread next to the host's own UI. Prepare what you can in `on_open`,
  and do not allocate on every frame.

## Checking

Run the checker's groups for this guide ([what they
check](../conformance/README.md#sp16plugins-check-for-plug-in-authors)):

```sh
sp16plugins-check --only screen my-synth/build/template-plugins.clap
```
