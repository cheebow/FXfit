# FXfit のロゴとアイコン（シリーズとの比較と、作り方）

FXfit のロゴとアイコンは、独自の様式を作らず、CHEEBOW Audio Plugins の既存の素材に合わせる（D-012）。製品ごとに違うのは
**製品名、製品のマーク、アクセントの色**だけ。数値は推測でなく、各製品の SVG と生成スクリプトから読んだ（2026-12-08 の各リポジトリー）。
値と出典を、ここに残す。

比較画像: [`images/branding-comparison.png`](images/branding-comparison.png)（アイコン 1024 px と、横長のロゴを同じ縮尺で）。

## 1. 調べた素材

| 製品 | 置き場所 | SVG の作り方 | PNG・icns |
|---|---|---|---|
| FMLUME | `assets/branding/`（`icon.svg`、`logo-mark.svg`、`logo-wordmark-dark/light.svg`） | `tools/branding/make_assets.py`（式とパラメーターから全部の SVG を書く） | 手順は POLYBRISK と同じ（`icon-1024.png`、`FMLUME.icns`、`logo-mark.png`） |
| POLYBRISK | `assets/branding/`（同じ 4 つ） | 手で書いた SVG（シリーズの最初。D-013） | `scripts/make_icons.sh`（sips と iconutil） |
| SONOVEIL | `assets/branding/`（同じ 4 つ） | 手で書いた SVG（POLYBRISK・FMLUME と同じ構成。D-068） | `scripts/make_icons.sh`（同じ手順。`site/assets/icon.svg` へも写す） |
| FXtend | `assets/logo/`（`fxtend-icon.svg`、`fxtend-mark.svg`、`fxtend-logo-on-dark/light.svg`） | 手で書いた SVG。文字は Outfit の輪郭 | PNG を同じ場所に（ロゴも PNG）。icns なし |

アプリの中のマーク: FMLUME・POLYBRISK・SONOVEIL は製品の `drawLogoMark`（Kit の `Header::drawLogo`）で、SVG と同じ図形を描く。
FXtend は `LogoView`（独自のヘッダー部品）。

## 2. 比較

| 項目 | FMLUME | POLYBRISK | SONOVEIL | FXtend | **FXfit** |
|---|---|---|---|---|---|
| 横長のロゴの文字 | Avenir Next 800 斜体、112 px、字間 6 | 同じ | Avenir Next 600、112 px、字間 10 | Outfit の輪郭（"FX" Bold・"tend" Light） | **Avenir Next 800 斜体、112 px、字間 6** |
| 文字の位置 | x 430、ベースライン 168 | x 450、168 | x 340、170 | — | **x = マークの右 + 45、168** |
| 文字の色 | `#f4f5fb`（暗い背景）・`#14151f` | `#f4f5fb`・`#12131c` | `#f4f5fb`・`#1b1d2b` | `#f2f3f5`・`#14161c` | **`#f4f5fb`・`#14151f`** |
| ロゴのキャンバス | 1060 × 260 | 1180 × 260 | 1180 × 260 | 560 × 140（PNG は 2 倍） | **737 × 260**（名前が短い） |
| ロゴの中のマーク | アイコンの座標 × 0.56 | × 0.56 | マークの座標 × 0.48 | 154 × 100 の格子 | **アイコンの座標 × 0.56、左 50、縦の中心 130** |
| アイコンの背景 | 縦のグラデーション `#2a2d4a` → `#0d0e17` | 同じ | 同じ | `#2b2f3a` → `#15171d` | **`#2a2d4a` → `#0d0e17`** |
| 光（放射状） | アクセント系 `#6b7bff`、中心 0.30、cx 0.5 cy 0.45 r 0.6 | `#ff6a3c` 0.28、同じ位置 | `#eba2b8` 0.22、cy 0.5 | なし | **アクセント `#5fe0a0` 0.25、cx 0.5 cy 0.45 r 0.6** |
| 縁の線 | 白 8 %、幅 6、3 px 内側（角 183） | 同じ | 同じ | `#3a3f4d`、幅 8、4 px 内側 | **白 8 %、幅 6、3 px 内側** |
| タイルと角の半径 | 1024 の中の 824、x・y 100、角 186（0.226） | 同じ | 同じ | 同じ（角 186） | **同じ** |
| アプリの中のタイル | `#2a2d4a` → 背景、角 0.22 × 大きさ | 同じ | 同じ | Kit の `drawLogoTile` | **同じ（`src/ui/Logo.cpp`）** |
| マークの大きさ・位置 | 横 0.17〜0.83（240〜784）、縦は中央 | 横 196〜828（SVG）、アプリの中は 0.16〜0.84 | 横 0.17〜0.83 | 横 240〜784、縦 318〜706 | **横 0.17〜0.83（240〜784）、縦は中央** |
| 線の太さ（タイルの幅に対する割合） | 主 0.062、副 0.042 | 主 52 px（0.063）、副 34 px（0.041） | 0.05 | 棒 10/154 | **棒・終点の線 0.043（副と同じ）** |
| 線の形 | 丸い端・丸い角 | 同じ | 丸い端 | 丸い端の棒 | **丸い端の棒**（`rx` = 幅の半分） |
| アクセントの使い方 | マークの横のグラデーション（3 色）、副の線は不透明度 0.5〜0.55 | 同じ（3 色）、副 0.55〜0.6 | 2 色、下の線ほど薄く（1.0・0.75・0.5） | 3 色のグラデーション | **2 色の横のグラデーション（`#3f8cff` → アクセント）、終点の印はアクセントの単色** |
| 書き出し | `icon-1024.png`（1024²）、`FMLUME.icns`（16〜512@2x の 10 枚）、`logo-mark.png`（SVG の大きさ）。ロゴは SVG だけ | 同じ | 同じ | 1024 の PNG、ロゴの PNG（1120 × 280） | **FMLUME と同じ** |

FXtend は様式が違う（タイルの色、縁、文字）。FXfit は、3 製品（FMLUME・POLYBRISK・SONOVEIL）に共通の値に合わせ、文字は FMLUME・POLYBRISK の
800 斜体にした（SONOVEIL の 600・字間 10 は製品の柔らかさのための例外と見た）。

## 3. FXfit の値と作り方

- 値は `tools/branding/make_assets.py` の先頭の 2 つの表にまとめた: `SERIES`（3 製品に共通。変えない）と `PRODUCT`（FXfit だけ）。
  共通の生成基盤を作るときは、`SERIES` をそのまま共通の既定値にでき、`PRODUCT` とマークの図形が製品ごとの入力になる。
- マーク（製品のシンボル）: 154 × 100 の格子に、ふくらむ 7 本の棒（幅 10、高さ 12〜90）と、波形の END の印と同じ形の線（幅 8）と旗。
  「音がふくらみ、終点の印でちょうど終わる」（リバースシンバルを終点に合わせる、FXfit の働き）。同じ数値を `src/ui/Logo.cpp` が使う。
- グラデーションは、棒が 7 つの図形なので `objectBoundingBox`（図形ごと）でなく、マークの格子の座標（`userSpaceOnUse`、x 0〜118）で掛ける。
- 文字の幅（297 px）は、sips で描いて測った値（`PRODUCT["text_width"]`）。キャンバスの幅は「文字の位置 + 文字の幅 + 右の余白 40」。
- 文字はシステムのフォント（3 製品と同じ）。横長のロゴの SVG は、製品名を文字（フォント名の指定）のまま置いている。フォントは同梱しない
  （`THIRD_PARTY_NOTICES.md`）。

```sh
python3 tools/branding/make_assets.py   # assets/branding/*.svg を書く
scripts/make_icons.sh                   # icon-1024.png、FXfit.icns、logo-mark.png（sips と iconutil。macOS の標準）
```

- アイコンは `CMakeLists.txt` の `ICON_BIG`（`cheebow_add_plugin` の `JUCE_ARGS`）。
- 比較画像は、各製品の素材を sips で PNG にし、Python（Pillow）で並べた（ロゴは元のキャンバスの高さを揃えた同じ縮尺）。並べる道具は
  リポジトリーに入れていない（一度きりの確認のため）。

## 4. 調べて分かったこと（3 製品の間の違い）

- 3 製品の間でも、細かな違いがある: 光の色と強さ（0.22〜0.30、cy 0.45 と 0.5）、明るい背景用の文字の色（3 通り）、ロゴの中のマークの縮尺
  （0.56 と 0.48）、文字の位置（x 340〜450）、POLYBRISK の SVG のマークの横の範囲（アプリの中と違う）。
- ロゴの文字の位置は手で決めている（文字の幅を測っていない）ので、名前の長さで右の余白がばらつく（18〜170 px）。FXfit は測った幅で決めた。
- 共有ライブラリーのヘッダーは、短い製品名だと名前を描かない。FXfit は、ロゴの場所の幅を固定して出している（D-011）。

## 5. ロゴの文字

- 横長のロゴの SVG（`logo-wordmark-*.svg`）は、製品名を文字（フォント名の指定: Avenir Next）のまま置いている。フォントは同梱しない
  （`THIRD_PARTY_NOTICES.md`）。Avenir Next のない環境では、SVG に書いた代わりのフォント（Helvetica Neue など）で描かれる。
