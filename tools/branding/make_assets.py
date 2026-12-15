#!/usr/bin/env python3
"""FXfit のロゴとアイコンの SVG を作る (assets/branding)。リポジトリーの最上位で実行する:

    python3 tools/branding/make_assets.py && scripts/make_icons.sh

シリーズ (FMLUME・POLYBRISK・SONOVEIL) の素材と同じ寸法・配色の決まりで作る。数値の出典と比較は docs/BRANDING.md。
SERIES は 3 製品に共通の値 (FMLUME tools/branding/make_assets.py、POLYBRISK・SONOVEIL の assets/branding/*.svg から読んだもの)、
PRODUCT は FXfit だけの値 (製品名、マーク、アクセントの色)。アプリの中のマーク (src/ui/Logo.cpp) も同じ値で描く。
"""
import os

# ---- シリーズに共通の値 (3 製品で同じ。変えない) ----
SERIES = {
    "canvas": 1024,                 # アイコンの画面 (px)
    "tile": (100, 100, 824),        # macOS の格子: 1024 の中の 824 の角丸の正方形
    "tile_radius": 186,             # 角の半径 (824 の 0.226。アプリの中は 0.22)
    "tile_gradient": ("#2a2d4a", "#0d0e17"),  # 背景: 上 → 下
    "glow": {"cx": 0.5, "cy": 0.45, "r": 0.6},  # アクセントの色の放射状の光 (中心の不透明度は PRODUCT)
    "rim": {"inset": 3, "radius": 183, "width": 6, "colour": "#ffffff", "opacity": 0.08},  # 縁の細い線
    "mark_span": (0.17, 0.83),      # マークの横の範囲 (タイルの幅に対する割合)
    "stroke": {"main": 0.062, "sub": 0.042},  # 線の太さ (タイルの幅に対する割合。FMLUME の主・副)
    "wordmark": {                   # 横長のロゴ (SVG だけ。PNG にしない)
        "height": 260, "mark_scale": 0.56, "mark_left": 50, "mark_centre_y": 130, "gap": 45, "right_margin": 40,
        "font_family": "'Avenir Next', 'Helvetica Neue', Helvetica, Arial, sans-serif",
        "font_size": 112, "font_weight": 800, "font_style": "italic", "letter_spacing": 6, "baseline": 168,
        "fill_dark": "#f4f5fb", "fill_light": "#14151f",
    },
    "logo_mark_margin": 30,         # logo-mark.svg: タイルのないマークの周りの余白
}

# ---- FXfit の値 ----
PRODUCT = {
    "name": "FXfit",
    "accent": "#5fe0a0",            # テーマのアクセント (src/ui/PluginEditor.cpp の Theme::series)
    "accent_start": "#3f8cff",      # マークのグラデーションの始まり (静かな音 = 青 → アクセントの緑)
    "glow_opacity": 0.25,           # 3 製品は 0.22〜0.30
    "text_width": 297,              # "FXfit" の文字の幅 (112 px、800 斜体、字間 6。sips で描いて測った値)
}

# マーク: 154 × 100 の格子。ふくらむ 7 本の棒 (x, y, 高さ。幅 10) と、終点の印 (幅 8 の線と旗)。src/ui/Logo.cpp と同じ。
GRID = (154.0, 100.0)
BARS = [(0, 44, 12), (18, 40, 20), (36, 35, 30), (54, 29, 42), (72, 22, 56), (90, 14, 72), (108, 5, 90)]
BAR_WIDTH = 10
END_LINE = (128, 8)                 # x、幅
FLAG = "M128 4 Q128 0 132 0 H150 Q154 0 154 4 V18 Q154 22 150 22 H128 Z"


def grads():
    # マークの格子の座標で、棒の全体 (0..118) に横に掛ける (3 製品は 1 本の線に objectBoundingBox で掛けている。棒は 7 つの図形なので、
    # 図形ごとにならないよう userSpaceOnUse。マークの <g> の変換の中で使う)
    return f"""    <linearGradient id="fit" gradientUnits="userSpaceOnUse" x1="0" y1="0" x2="118" y2="0">
      <stop offset="0" stop-color="{PRODUCT['accent_start']}"/>
      <stop offset="1" stop-color="{PRODUCT['accent']}"/>
    </linearGradient>"""


def mark(box_x, box_y, size):
    """タイル (size の正方形、左上 box_x, box_y) の中のマーク。横は mark_span、縦はタイルの中央。"""
    left, right = SERIES["mark_span"]
    scale = size * (right - left) / GRID[0]
    x0 = box_x + size * left
    y0 = box_y + size * 0.5 - GRID[1] * scale * 0.5
    bars = "\n".join(f'      <rect x="{x}" y="{y}" width="{BAR_WIDTH}" height="{h}" rx="{BAR_WIDTH / 2:g}"/>' for x, y, h in BARS)
    return f"""  <g transform="translate({x0:.2f} {y0:.2f}) scale({scale:.4f})">
    <!-- a sound swells and ends exactly on the end marker (the end of the bar it fits) -->
    <g fill="url(#fit)">
{bars}
    </g>
    <g fill="{PRODUCT['accent']}">
      <rect x="{END_LINE[0]}" y="0" width="{END_LINE[1]}" height="100" rx="{END_LINE[1] / 2:g}"/>
      <path d="{FLAG}"/>
    </g>
  </g>"""


def mark_bounds(size):
    """mark(0, 0, size) の範囲 (x0, y0, x1, y1)。"""
    left, right = SERIES["mark_span"]
    scale = size * (right - left) / GRID[0]
    x0 = size * left
    y0 = size * 0.5 - GRID[1] * scale * 0.5
    return x0, y0, x0 + GRID[0] * scale, y0 + GRID[1] * scale


def icon():
    c, (tx, ty, ts), r = SERIES["canvas"], SERIES["tile"], SERIES["tile_radius"]
    top, bottom = SERIES["tile_gradient"]
    g, rim = SERIES["glow"], SERIES["rim"]
    return f"""<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {c} {c}" width="{c}" height="{c}">
  <!-- FXfit app icon. macOS grid: 824px rounded square on a 1024px canvas (the series tile, as FMLUME / POLYBRISK / SONOVEIL).
       Made by tools/branding/make_assets.py (docs/BRANDING.md). -->
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="{top}"/>
      <stop offset="1" stop-color="{bottom}"/>
    </linearGradient>
{grads()}
    <radialGradient id="glow" cx="{g['cx']}" cy="{g['cy']}" r="{g['r']}">
      <stop offset="0" stop-color="{PRODUCT['accent']}" stop-opacity="{PRODUCT['glow_opacity']:.2f}"/>
      <stop offset="1" stop-color="{PRODUCT['accent']}" stop-opacity="0"/>
    </radialGradient>
  </defs>
  <rect x="{tx}" y="{ty}" width="{ts}" height="{ts}" rx="{r}" fill="url(#bg)"/>
  <rect x="{tx}" y="{ty}" width="{ts}" height="{ts}" rx="{r}" fill="url(#glow)"/>
  <rect x="{tx + rim['inset']}" y="{ty + rim['inset']}" width="{ts - 2 * rim['inset']}" height="{ts - 2 * rim['inset']}" rx="{rim['radius']}" fill="none" stroke="{rim['colour']}" stroke-opacity="{rim['opacity']}" stroke-width="{rim['width']}"/>
{mark(tx, ty, ts)}
</svg>
"""


def logo_mark():
    ts, m = SERIES["tile"][2], SERIES["logo_mark_margin"]
    x0, y0, x1, y1 = mark_bounds(ts)
    w, h = round(x1 - x0 + 2 * m), round(y1 - y0 + 2 * m)
    return f"""<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {w} {h}" width="{w}" height="{h}">
  <!-- FXfit symbol: the mark of the app icon without the tile. -->
  <defs>
{grads()}
  </defs>
  <g transform="translate({m - x0:.2f} {m - y0:.2f})">
{mark(0, 0, ts)}
  </g>
</svg>
"""


def wordmark(fill, background):
    wm, ts = SERIES["wordmark"], SERIES["tile"][2]
    x0, y0, x1, y1 = mark_bounds(ts)
    s = wm["mark_scale"]
    tx = wm["mark_left"] - x0 * s
    ty = wm["mark_centre_y"] - (y0 + y1) * 0.5 * s
    text_x = round(wm["mark_left"] + (x1 - x0) * s + wm["gap"])
    width = text_x + PRODUCT["text_width"] + wm["right_margin"]
    return f"""<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {wm['height']}" width="{width}" height="{wm['height']}">
  <!-- FXfit horizontal logo (for {background} backgrounds). Text uses system fonts; outline it before release. -->
  <defs>
{grads()}
  </defs>
  <g transform="translate({tx:.2f} {ty:.2f}) scale({s})">
{mark(0, 0, ts)}
  </g>
  <text x="{text_x}" y="{wm['baseline']}" font-family="{wm['font_family']}"
        font-size="{wm['font_size']}" font-weight="{wm['font_weight']}" font-style="{wm['font_style']}" letter-spacing="{wm['letter_spacing']}" fill="{fill}">{PRODUCT['name']}</text>
</svg>
"""


out = os.path.join("assets", "branding")
os.makedirs(out, exist_ok=True)
wm = SERIES["wordmark"]
for name, text in (("icon.svg", icon()), ("logo-mark.svg", logo_mark()),
                   ("logo-wordmark-dark.svg", wordmark(wm["fill_dark"], "dark")),
                   ("logo-wordmark-light.svg", wordmark(wm["fill_light"], "light"))):
    with open(os.path.join(out, name), "w") as f:
        f.write(text)
print("wrote", out)
