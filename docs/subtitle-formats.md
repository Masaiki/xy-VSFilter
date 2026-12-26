# Subtitle format support

Both DirectShow filters can load text files and receive subtitle streams from a splitter. The splitter determines which embedded formats are available. These features cover common files and packets. Some layout and timing features remain unsupported.

## Capability matrix

| Format | External file | Embedded media | Support and limits |
| --- | --- | --- | --- |
| ASS/SSA | `.ass`, `.ssa` | `MEDIASUBTYPE_ASS`, `MEDIASUBTYPE_SSA`, `MEDIASUBTYPE_ASS2` | libass or the classic renderer with optional VSFilterMod compatibility |
| WebVTT | `.vtt` | `MEDIASUBTYPE_WEBVTT` or UTF-8 with a WebVTT header | Multiline and overlapping cues, bold, italic, underline, alignment, default color classes and basic `::cue` colors. Background colors map to the outline color. Regions, vertical layout, detailed positioning, ruby layout, timed highlighting and the full CSS cascade are unsupported. |
| LRC | `.lrc` | No dedicated subtype | Multiple timestamps per line, simultaneous lines and blank clearing lines. The last line lasts up to ten seconds. Legacy lyrics use the selected character set when UTF-8 decoding fails. Enhanced LRC word times are hidden. Metadata, including `[offset:]`, is ignored. |
| TTML | `.ttml` | No dedicated subtype | Paragraphs, nested text, entities and `<br>`. Elements and attributes match by local name. Styles, regions and nested timing are unsupported. |
| XSUB | No | `MEDIATYPE_Video` with `MEDIASUBTYPE_XSUB` | DivX four-color RLE bitmaps with transparent palette entry 0. Uses the absolute times inside each packet and scales bitmap coordinates from the subtitle canvas to the video surface. |
| DVD subpicture | No | `MEDIATYPE_Video` with `MEDIASUBTYPE_DVD_SUBPICTURE` | Raw packets use the VobSub decoder. The fallback palette supplies RGB and respects packet contrast, including fully transparent pixels. Encrypted streams and PES packs are unsupported. |

### WebVTT streams

WebVTT block keywords are case-sensitive. For example, `NOTE 1` starts a comment, while `Note 1` can identify a cue.

A UTF-8 track can supply the `WEBVTT` header in codec private data or in a first sample with a blank line after the header. A preloaded document remains available across seeks until the first streamed cue replaces it. Streamed cues clear on seek and the track keeps its styles.

A single cue uses the sample interval when available. A fragment with multiple cues, or a timed cue without a sample interval, uses the timestamps in the text. Plain cue text requires sample timing. WebM blocks can include an ID line and a settings line before the text. The parser applies alignment and hides those fields. Empty fields still separate the header from dialogue, so text starting with `Note` remains visible. Without a settings line or an empty field separator, the first line remains visible even if it contains only digits.

### XSUB playback

Overlapping pictures are composited until each picture ends. A new start or stop invalidates the cached composition. Playback retains up to 60 seconds of expired pictures for subtitle delay adjustments. Seeking starts a new segment.

A valid second-field offset can skip padding. If the offset is missing, out of bounds or the field fails to decode there, the decoder tries consecutive fields. The origin and dimensions determine the rectangle even when the redundant bottom-right coordinates disagree.

### DVD subpicture timing and layout

The SPU stop command takes priority over the sample end time. With neither a stop command nor a usable sample end, the picture stays visible until the next picture, a clear command or a segment change. A one-tick sample duration counts as a placeholder for raw DVD only. VobSub retains its zero-duration clear behavior.

Raw DVD subpictures use the size supplied by the splitter. With no subtitle size, the filter checks the splitter's connected video output for 480 or 576 lines. If neither provides a size, the fallback is 720×576. The decoder skips bounded `CHG_COLCON` commands and uses the global palette. Regional color and contrast changes are unsupported.

### TTML timing and whitespace

Default XML whitespace collapses across inline spans. Source indentation does not cause a line break. Use `<br/>` for line breaks or `xml:space="preserve"` to keep spacing and newlines, including line breaks at the start and end of a paragraph.

Use `begin` with `end`, `dur` or both. The earlier end wins when both are present. The parser accepts clock times, frame clocks with optional subframes, and offsets in hours, minutes, seconds, milliseconds, frames or ticks. It reads `ttp:frameRate`, `ttp:frameRateMultiplier`, `ttp:subFrameRate` and `ttp:tickRate`. Paragraphs with timed ancestors or descendants are skipped to avoid displaying text at the wrong time.

## Loading and extensions

The default auto-load extension list appends `vtt;lrc;ttml` after the previous default list, preserving previous priority. Missing configuration or exactly the old default migrates to the appended list. Custom lists, including an explicit empty value, are left unchanged.

`.mks` is not an independently decoded external subtitle file here. Matroska subtitle streams in `.mks` depend on the player and splitter exposing supported embedded subtitle media types; adding `.mks` to an extension list alone is insufficient.

The [sample files](../test/unit_test/fixtures/subtitle_formats/) exercise external loading. Unit tests use synthetic DirectShow packets and do not establish compatibility with a particular player or splitter.

The WebVTT and XSUB implementations draw on [MPC-BE](https://github.com/Aleksoid1978/MPC-BE) GPLv3 code. See the source headers for attribution. The original format investigation used VSFilter-BE revision `88cdd94`.
