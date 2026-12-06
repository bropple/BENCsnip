# Fonts

`TerminusTTF-Bold.ttf` — Terminus (TTF) Bold 4.49.3, the TrueType conversion of
Dimitar Zhekov's Terminus by Tilman Blumenbach. It is `TerminusTTF-Bold-4.49.3.ttf`
from `terminus-ttf-4.49.3.zip` at <https://files.ax86.net/terminus-ttf/>,
renamed and nothing else. (Nerd Fonts ships the same design patched with icons as
"Terminess", the name it has to use because it modifies the font.)

**Bundled unmodified, and that is deliberate.** The SIL Open Font License permits
bundling and redistributing the font with software; it reserves the names
"Terminus Font" and "Terminus (TTF)" against *modified* versions. Shipping the
file exactly as released keeps that question from arising at all — so do not
subset it to save space, and do not re-generate it. `OFL.txt` is the licence and
must travel with any binary that embeds this.

Only the bold weight is here. The GUI uses one weight at four sizes. Terminus is
a bitmap design and the file carries the hand-drawn bitmaps for 12 to 32 pixels
beside the outlines, so `src/gui/sn_bitfont.cpp` loads those bitmaps directly at
each size rather than rasterising the outlines or scaling one instance.
