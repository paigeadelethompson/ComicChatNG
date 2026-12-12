# AGENTS.md — ComicChatNG

Qt6 reimplementation of Microsoft Comic Chat 2.5. It connects to IRC
(plain or TLS) and renders conversation as comic-strip panels with
characters, speech balloons, and emotions, matching the original client.

## Layout

- `src/` — implementation; `include/` — headers (CMake + C++17, Qt6 Widgets/Network/Gui, zlib)
- `v2.5-beta-1-modern/comicart/` — original `.avb` avatar and `.bgb` backdrop art (25 characters)
- `res/` — UI icons/bitmaps (Qt resources); `font/` — bundled font
- `screenshot/` — README screenshots (main view, all-characters sheet)

## Build and run

```sh
cmake -S . -B build
cmake --build build
./build/ComicChatNG
```

Headless smoke test: `QT_QPA_PLATFORM=offscreen ./build/ComicChatNG`.
Art is found via `CCNG_DEFAULT_ART_DIR` (the repo `v2.5-beta-1-modern/comicart/`), cwd, or
next to the executable; overridable in View → Options → Settings.

## Fidelity rules — do not regress

The original Comic Chat behavior is the reference. Key invariants:

- Panels are square. Panels per row auto-fits on resize (default 3,
  up to 5; typically 3-4 at normal widths): largest count whose
  prospective panel width stays >= COMFORTABLEPANELWIDTH (3000 twips),
  persisted as UnitsWide. Only speakers and talk-tos are in frame.
  Character order/flipping uses the original greedy facing-penalty placement.
- Bodies are equal height (panel height / 1.9), floor-aligned; zoom-in
  keeps head tops fixed and crops below the floor (close-up), never
  raising heads into the balloon band.
- Balloons live in the top half of the panel. Balloons must not overlap
  characters, each other, or each other's tails. If a balloon cannot
  place clear, start a new frame — overlap means too many in one frame.
- Balloon geometry is in twips (px = twips/15) with the original
  constants and beta-spline outline (tension 5, bias 1) hugging the
  ragged text edge. Think = bubble trail, no tail. Whisper = white fill,
  dashed outline, italic. Action = boxed, no tail.
- Balloon/title text is Comic Sans MS 12pt weight 700 (whisper: same +
  italic), per ID_COMIC_FONT_NAME / IDS_DFLT_COMICSPNTSIZE /
  IDS_COMICS_BOLD_DFLT. The bundled `font/ComicSansMS.ttf` is Regular
  only: never gate on `QFont::exactMatch()` (false for bold/italic) or
  it falls back to DejaVu Sans — Qt synthesizes bold/oblique from the
  Regular face. Member list and other UI text keep the native GUI font,
  as in the original.
- Emotion rules are the original small table (all-caps/`!!!` shout,
  LOL laugh, `:) :( ;)` happy/sad/coy, "you…" point-other, "I…"
  point-self, hi/hello/bye wave). Do not invent keyword emotions.
- Protocol: never advertise backdrop on join or local change; `# BDrop`
  only via explicit sync, honored only from channel ops. Announce
  character (`# Appears as`) once on join, on change, and privately in
  reply to new comic users / `# GetCharInfo`. Message annotations carry
  mode, emotion/gesture index, and talk-to list.
- Member list: selecting users sets talk-to (T) targets; deselecting
  removes them. Sort operators, voice, others, alphabetical. Keep
  JOIN/PART/QUIT/KICK/NICK/MODE and NAMES prefixes in sync.
- Emote picker preview shows the currently selected character.
- TLS IRC: verify peer, register only after encryption, surface
  certificate errors — never silent accept-all. Default 6697 with TLS,
  6667 without.

## Testing

Drive the real `RoomWidget` offscreen with a scripted conversation and a
fake IRC server; assert balloon pairwise non-overlap, protocol wire
strings (talk-tos, annotations, no BDrop on join), member-list sync,
and TLS dialog behavior. Screenshot panels and eyeball them before
claiming a rendering fix.
