# Look and feel: making Thunder Perform look like Thunder Plus

How to make this app wear Thunder Plus's design language. Thunder Plus (`matthettich/thunder-plus`, `native`
branch) is the reference for every value below; file/line references are into its `index.html` (the whole web app
is one file, styles included). This document is the spec; the implementation target is the ImGui UI in
`app/ui/ui.cpp`.

Thunder Perform is a different app (a clip launcher, not a synth), so the goal is **same family, same
discipline — not a pixel clone**. Keep Thunder Plus's rules: flat, square, ink-on-paper, one accent per module
family, no shadows, no gradients, no rounded corners.

---

## 1. The rules that define the look

1. **Full-width bands split by 1px ink lines.** The page is a stack of horizontal bands (`.top`, `.band`,
   `.band.grey`), each separated by a single `1px solid var(--line)` line. There are no floating cards, no
   gaps between sections, no page margins around content. Content is edge-to-edge bands.
2. **Square everything.** `border-radius: 0` globally (`* { box-sizing:border-box; border-radius:0 }`).
   Buttons, inputs, cards, screens: square corners. (The `pastel` skin relaxes this to 9 px, but the default
   Minimal skin does not.)
3. **Flat. No shadows, no gradients, no glow.** Depth is expressed with 1px borders and background colour
   changes only (`--bench` → `--side` → `--panel2`). The only shadows in Thunder Plus are in non-default skins.
4. **Ink, not grey, carries structure.** Lines are `var(--line)` = `var(--ink)` = `#111` in the default skin.
   Secondary structure uses `--track` (#e6e6e6) for the weakest rules (list row separators, track rails).
5. **One type scale, two typefaces.** Jost (Futura-style; shipped in the repo, SIL OFL) for prose and labels;
   JetBrains Mono (also OFL) for data, readouts and micro-labels. All caps + letterspacing for section labels.
6. **Family colours are content, not decoration.** Colour identifies the *instrument family* of a module
   (STD/FM/ADD/NOISE/SMP/PL/FX/REC). Never use them decoratively.
7. **State is shown by fill, not by colour invention.** Active/on = filled with `--ink` and `--inv` text.
   Selection = thicker border or an ink outline. Mute = dimmed; solo = filled.

## 2. Design tokens (default "Minimal" skin, light)

From `index.html` `:root` (the default; `data-skin="minimal"` is the absence of an attribute):

```css
/* type scale */                     /* surfaces */
--fs-1: 9px;    /* micro caps      */  --bench:   #ffffff;  /* page background        */
--fs-2: 10.5px; /* small labels    */  --panel:   #ffffff;  /* raised surface (cards) */
--fs-3: 12px;   /* secondary/body  */  --panel2:  #f3f3f3;  /* inset / hover surface  */
--fs-4: 13.5px; /* body / values   */  --side:    #efefef;  /* grey band              */
--fs-5: 16px;   /* headings        */  --track:   #e6e6e6;  /* weakest rule / rail    */

/* ink */                            --inv:     #ffffff;  /* text on --ink fills    */
--ink:   #111111;  /* text, 1px lines, active fills */
--muted: #555555;  /* secondary text */

/* screen (the black monitor area) */
--screen: #000000; --screen-ink: #ffffff; --screen-line: #3a3a3a;

/* family accents (content colours) */
--std:#2f6fc7; --fm:#8a4fd0; --add:#139a9a; --noise:#e07a2e;
--smp:#d1456e; --pl:#b8860b; --fx:#c447b0;  --rec:#d33b2c;
/* complements (the voice card sits opposite its layer card) */
--stdc:#c78f2f; --fmc:#50c74f; --addc:#9a3013; --noisec:#2e5de0;
--smpc:#45d1a8; --plc:#0b4bb8; --wvc:#d15522;

/* meters */
--meter-ok:#4fd18a; --meter-hot:#e8b93c; --meter-clip:#e0564a;

/* title bars (panel/window heads) */
--ttl: var(--side); --ttl-ink: var(--ink); --ttl-mut: var(--muted);

--line: var(--ink);        /* THE border colour */
--voice: #e8def9;          /* voice card tint */
--font: Futura,"Futura PT",Jost,"Century Gothic","Avenir Next",system-ui,sans-serif;
--mono: "JetBrains Mono",ui-monospace,Menlo,monospace;
```

Shared chrome metrics: band padding `9px 16px`; control height 30–34 px; gaps of 6–10 px; `1px` borders
(2–3.5 px only for selection/emphasis); `box-sizing: border-box` everywhere.

## 3. Typography

- **Body/labels:** Jost/Futura, `--fs-4` (13.5 px) body, weight 400–600. Buttons 500–600.
- **Values & data:** JetBrains Mono, `font-variant-numeric: tabular-nums` (numbers must not jitter as they change).
- **Micro-labels / section heads:** Mono, 10.5 px, weight 700, `letter-spacing: .12em`, **uppercase**, colour
  `--muted` (or `--ink` for slightly stronger heads). This is the single most recognisable Thunder Plus habit
  after the bands (e.g. `.gset h3`, `.gfile .mhd`).
- **Wordmark:** 600 weight, ~22 px, tight tracking. The Thunder Plus mark sets the `+` in `--wv` (#22958d) with a
  #ff1493 duplicate offset by (2 px, 3 px) behind it (paint-order stroke). If Thunder Perform gets its own mark,
  keep the construction: heavy word + offset duplicate of the accent glyph — don't invent a new logo language.

## 4. Components (as they exist in Thunder Plus)

| Component | Recipe |
|---|---|
| **Top bar** | Full-width, `padding: 9px 16px`, 1px bottom line, `--bench` background. Brand left, flexible meter in the middle, menus right. |
| **Band** | Full-width block, `9px 16px` padding, 1px bottom line. `.grey` variant paints `--side`. Alternating bands are how the app gets rhythm — never cards floating on a grey page. |
| **Button** | `--panel` bg, `1px solid var(--line)`, square, `min-height:34px`, `6px 11px` padding, font 13.5/500. Hover: `border-color: var(--muted)`. `.on`: `--ink` bg, `--inv` text. Disabled: opacity .4. Focus: `2px solid --ink` outline, offset 2px. |
| **Segmented control** (`.seg`) | Inline-flex; outer 1px border, inner right-borders; active segment filled `--ink`/`--inv`. |
| **Card / module** | `--panel` bg, `2.5px solid var(--fam)` for family-tinted item cards (the `lcell` layer palette); 1px `--panel2` fill steps inside. Selected = border 3.5px + `--panel2` bg. Off/empty = dashed border, `--muted` text. |
| **Screen** | Black (`--screen`) region with `--screen-line` hairlines and `--screen-ink` text. The one place darkness is allowed in the light skin. |
| **Slider** | Track: thin line/rail in `--track`; thumb: **9×16 px solid rectangle**, `--ink`, no radius; hover thumb → accent (`--pl`). Scrub affordance comes from the rectangle, never a circle. |
| **Meter** | Thin horizontal bar; fill `--meter-ok`, turning `--meter-hot`, clipping at `--meter-clip`. Peak tick is a 2 px line. |
| **Toggle/checkbox** | Square box 1.5 px border; on = `--ink` fill with a check drawn as two strokes in `--inv`. Never a round iOS switch. |
| **Menu / dropdown** | Flat panel, 1px ink border, **no shadow**, 6 px padding; items left-aligned rows with a right-aligned kbd hint; hover = `--panel2` fill; exactly one open; Esc/outside-tap closes. |
| **Title bar (panel heads)** | `--ttl` (=`--side`) strip, `--ttl-ink` text, small caps mono 10.5 px, 700 weight, `.12em` tracking. |
| **List rows** | Separated by `--track` 1px bottom borders, not zebra striping. Selected row: `--ink` text on `--panel2`, or filled `--ink`/`--inv` for hard selection. |

## 5. Colour roles map (for Thunder Perform's content)

Thunder Perform has no synth families; map accents by *function*, not by copying:

- **Launch / playing state:** `--rec` (#d33b2c) is Thunder Plus's record/alert red — use it for the launch/record
  affordance and the "clip is playing" state, consistent with its meaning (live, hot).
- **Scene/clip playing fill:** filled `--ink` block + `--inv` text (the global "on" language), not a new colour.
- **Pads:** `--panel` with `2.5px solid var(--line)`; playing = filled `--ink`; hover = `--panel2`.
  Do **not** rainbow the pads (Thunder Plus's rainbow pads are a specific skin, not the base look).
- **Clip colours in the grid:** reuse the eight family hues, in order: `--fm` purple, `--add` teal,
  `--std` blue, `--pl` amber, `--smp` rose, `--fx` magenta, `--add`… — assign per-track, deterministically,
  and keep chroma identical to Thunder Plus so the two apps read as siblings.
- **Meters:** always `--meter-ok` / `--meter-hot` / `--meter-clip`. Never theme these.
- **Warnings/errors:** `--rec`. Info/neutral: `--muted` on `--side`.

## 6. Dark variant (optional)

Thunder Plus ships the same grammar in dark skins. If Thunder Perform wants a dark mode, the cheapest faithful
choice is **Minimal black** (`minblack`): `--bench/#000`, `--panel/#0b0b0d…#1a1a1a family`, `--ink:#f4f4f4`,
`--muted:#a6a6a6`, rest unchanged, keep `border-radius:0`. Avoid the neon/glow skins — they are themes for a
different product moment and break the "instrument, not toy" read. One dark variant only.

## 7. Mapping onto ImGui (`app/ui/ui.cpp`)

Concrete starting points (ImGui 1.9x):

| Thunder Plus token | ImGui setting |
|---|---|
| `--bench` / page bg | `ImGuiCol_WindowBg` = `#FFFFFF` (and clear color) |
| bands `--side` | child windows styled with `#EFEFEF` + 1px bottom border via draw list (ImGui has no per-window bottom border; draw a line or use a 2px `ChildBorderSize` frame on a wrapper) |
| `--ink` lines | `ImGuiCol_Border = #111111`, `FrameBorderSize = 1`, `ChildBorderSize = 1`, `WindowBorderSize = 0` |
| `--panel` surfaces | `ImGuiCol_FrameBg = #FFFFFF`, `Button = #FFFFFF`, `ButtonHovered = #F3F3F3`, `ButtonActive = #111111` + `Text = #FFFFFF` when active |
| active/on | emulate with `ButtonActive`/checked state drawing `#111` fill + `#FFF` text |
| `--track` rails | slider `FrameBg` = `#E6E6E6`, height via `FramePadding` |
| fonts | load Jost (regular/medium/semibold) + JetBrains Mono at the §2 sizes; `io.Fonts->AddFontFromFileTTF`. Set `Style.FrameRounding = 0`, `GrabRounding = 0`, `WindowRounding = 0` |
| slider thumb | draw a 9×16 `#111` rect instead of the default grab (custom draw or `Slider` with `ImGuiSliderFlags` + custom draw callback); simplest: keep round grabs but square them via `GrabRounding = 0` and a wide-but-thin grab size |
| micro-labels | `ImGui::TextDisabled` with Mono font + uppercase + `##` prefixes; letter-spacing has no ImGui equivalent — fake it by inserting thin spaces or just accept it |
| tabular numbers | no tabular figures in ImGui; pad manually or accept width jitter |
| meter | keep the existing peak meter but recolor to `--meter-ok/hot/clip` with a 2px peak tick |

Current gaps in `ui.cpp` to close to get there: dark navy palette → light tokens; rounded everything
(`S(6)` grabs/frames) → 0; `#FFB020` amber accent → ink/`--rec`; centred play pad → band/button language;
keep the full-width layout — it already matches the band grammar.

## 8. Do / don't

**Do:** 1px ink lines; square corners; bands over cards; `--muted` for secondary text; JetBrains Mono + uppercase
+ tracking for section heads; meter colors exactly as specified; family hues only to identify instrument families;
`border-radius: 0`; flat 1px borders.

**Don't:** shadows, gradients, glows, blur, rounded corners, iOS-style toggles, emoji in chrome, more than one
accent hue per module, zebra-striped lists, colored backgrounds for whole sections, new fonts, centered body text.

## 9. Where the truth lives

`thunder-plus` repo, `native` branch, `index.html` (all CSS is inline there). Default skin = `:root` block
("Minimal"); alternatives under `:root[data-skin=…]`; fonts in `fonts/` (Jost, JetBrains Mono — both SIL OFL,
fine to redistribute with attribution in `THIRD_PARTY_NOTICES.md`).
Reference line numbers will drift; search for `--meter-ok`, `.seg`, `.band`, `lcell` to land on the current sources.
