#!/usr/bin/env python3
# Contact sheets of the LEVEL theme: per level the game (top screen), the bottom screen
# while playing, the menu's GAME page and its SOUND page. Usage: sheets.py RUNS_DIR OUT_DIR
import os, sys
from PIL import Image, ImageDraw, ImageFont

runs, out = sys.argv[1], sys.argv[2]  # (the folder of tools/emu-levels.sh)
os.makedirs(out, exist_ok=True)

NAMES = [
    ("0x105", "Yoshi's Island 1"), ("0x103", "Yoshi's Island 3"), ("0x102", "Yoshi's Island 4"),
    ("0x101", "#1 Iggy's Castle (entrance)"), ("0x1F6", "Iggy's boss room (mode 7)"),
    ("0x015", "Donut Plains 1"), ("0x009", "Donut Plains 2 (layer 2 level)"), ("0x004", "Donut Ghost House (entrance)"),
    ("0x00A", "Donut Secret 1"), ("0x013", "Donut Secret House (entrance)"), ("0x014", "Yellow Switch Palace"),
    ("0x007", "#2 Morton's Castle (entrance)"), ("0x11A", "Vanilla Dome 1"), ("0x118", "Vanilla Dome 2"),
    ("0x109", "Vanilla Secret 1"), ("0x107", "Vanilla Ghost House (entrance)"), ("0x00B", "Vanilla Fortress"),
    ("0x00C", "Butter Bridge 1"), ("0x010", "Cookie Mountain"), ("0x011", "Soda Lake"),
    ("0x11E", "Forest of Illusion 1"), ("0x120", "Forest of Illusion 2"), ("0x11D", "Forest Ghost House (entrance)"),
    ("0x022", "Chocolate Island 1"), ("0x024", "Chocolate Island 2"), ("0x01B", "Chocolate Fortress"),
    ("0x018", "Sunken Ghost Ship"), ("0x116", "Valley of Bowser 1"), ("0x115", "Valley of Bowser 2 (layer 2 level)"), ("0x10D", "Front Door"),
    ("0x134", "Star World level"), ("0x12A", "Special: Gnarly"), ("0x128", "Special: Groovy"),
    ("ow-yi", "Overworld: Yoshi's Island map"), ("ow-main", "Overworld: main map"),
    ("ow-star", "Overworld: Star World"),
]

try:
    FONT = ImageFont.truetype("DejaVuSans-Bold.ttf", 15)
except OSError:
    FONT = ImageFont.load_default()

def frames(key):
    d = os.path.join(runs, key)
    if not os.path.isdir(d):
        return None
    fs = sorted(f for f in os.listdir(d) if f.startswith('frame_'))
    if key == 'ow-star' and len(fs) >= 4:
        # golevel's 3rd and 4th screenshots (2700 and 2822 from power-on; numbered
        # differently with the fast start): hidden on the Star World map, then the menu
        fs = [fs[2], fs[3], fs[3]]
    if len(fs) < 3:
        return None
    ims = [Image.open(os.path.join(d, f)).convert('RGB') for f in fs[:3]]
    top = ims[1].crop((72, 0, 328, 240))  # (the window's 256 columns; all 240 rows: the tall view, or 224 between bars)
    return (top,) + tuple(im.crop((40, 240, 360, 480)) for im in ims)

rows = []
for key, name in NAMES:
    f = frames(key)
    if f:
        rows.append((key, name, f))

# Detail sheets: 5 levels each.
GAP, LAB = 10, 24
HEAD = 22
RW = 256 + 3 * 320 + 5 * GAP
RH = LAB + 240 + GAP
cols = ["GAME", "WHILE PLAYING", "MENU", "MENU: SOUND"]
for page in range(0, len(rows), 5):
    chunk = rows[page:page + 5]
    sheet = Image.new('RGB', (RW, HEAD + len(chunk) * RH + GAP), (36, 36, 40))
    d = ImageDraw.Draw(sheet)
    xs = [GAP, 2 * GAP + 256, 3 * GAP + 256 + 320, 4 * GAP + 256 + 640]
    for x, c in zip(xs, cols):
        d.text((x, 4), c, fill=(170, 170, 190), font=FONT)
    for i, (key, name, (top, idle, game, sound)) in enumerate(chunk):
        y = HEAD + GAP + i * RH
        d.text((GAP, y + 2), f"{name}   [{key}]", fill=(255, 220, 80), font=FONT)
        sheet.paste(top, (xs[0], y + LAB))
        sheet.paste(idle, (xs[1], y + LAB))
        sheet.paste(game, (xs[2], y + LAB))
        sheet.paste(sound, (xs[3], y + LAB))
    sheet.save(os.path.join(out, f"levels-{page // 5 + 1}.png"))

# Overviews: every level's GAME page, and every level's bottom screen while playing.
COLS = 5
CW, CH = 320 + GAP, 240 + LAB + GAP
for name_out, idx in (("overview-menu.png", 2), ("overview-playing.png", 1)):
    ov = Image.new('RGB', (COLS * CW + GAP, ((len(rows) + COLS - 1) // COLS) * CH + GAP), (36, 36, 40))
    d = ImageDraw.Draw(ov)
    for i, (key, name, ims) in enumerate(rows):
        x, y = GAP + (i % COLS) * CW, GAP + (i // COLS) * CH
        d.text((x, y + 2), name, fill=(255, 220, 80), font=FONT)
        ov.paste(ims[idx + 0] if idx else ims[0], (x, y + LAB))
    ov.save(os.path.join(out, name_out))
print(len(rows), "levels")
