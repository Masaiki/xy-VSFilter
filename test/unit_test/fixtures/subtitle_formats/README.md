# Subtitle format fixtures

These small UTF-8 fixtures cover the basic timing and text behavior described in [`docs/subtitle-formats.md`](../../../../docs/subtitle-formats.md). Cue timing is intentionally simple for render-frame checks.

- `basic.vtt`: cue `welcome` runs 1–3 seconds and cue `second` runs 4–6 seconds. It contains Chinese text, a multiline cue, and `<b>`, `<i>`, and `<u>` markup; the second cue uses an alternate valid time style.
- `styled.vtt`: a 1–3 second cue exercises default color classes, a `STYLE` block with text/background colors, nested styles, and alignment. A `NOTE` contains an arrow and a `REGION` block is present; neither should render as cue text.
- `lyrics.lrc`: metadata is ignored, then `第一句` is expected from 1.00–2.50 seconds, `第二句` and `同一时刻` share the 2.50–3.00 second interval, the empty timestamp clears the line from 3.00–4.25 seconds, and `小数时间` runs from 4.25–14.25 seconds. The fixture includes an ignored offset, fractional timestamp digits, and no word karaoke.
- `basic.ttml`: `你好 & 世界` followed by `第二行` is expected from 1–3 seconds; `seconds cue` is expected from 4–6 seconds. It uses a namespaced paragraph, nested span, line break, and escaped entities.
- `ticks.ttml`: `tick timed cue` is expected from 1–2.5 seconds using `ttp:tickRate="10000000"`, 10000000t through 25000000t.
- `basic.srt`: equivalent simple visible timing for comparison, with cues at 1–3 and 4–6 seconds.

The fixtures intentionally avoid full WebVTT positioning/regions/ruby/animations, full TTML style/region/parent timing, and LRC word karaoke.
