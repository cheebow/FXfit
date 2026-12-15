#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""PluginLab の fixture (サンプルを埋め込んだ状態) を作る。

PluginLab はファイルを読み込ませる手段を持たない。代わりに、サンプルを埋め込んだ FXfit の状態を `loadState` で渡す。
PluginLab の状態は JUCE のホストの形式で包まれている (VST3: バイナリーの XML の中の IComponent、AU: ClassInfo の
プロパティリストの jucePluginState) ので、PluginLab で保存した状態 (雛形) の中身を、製品のテストが書き出した素の状態
(*.fxfitstate) に差し替える。手順は docs/DEVELOPMENT.md の「PluginLab」。

    python3 tests/pluginlab/make_fixtures.py --raw <素の状態のフォルダー> \
        --vst3-template <VST3 の雛形の .bin> --au-template <AU の雛形の .bin> --out tests/pluginlab/fixtures

Python 3 の標準ライブラリーだけを使う。書いた後に、包みを開き直して素の状態と一致することを確かめる。
"""
import argparse
import pathlib
import plistlib
import re
import struct
import sys

JUCE_XML_MAGIC = 0x21324356
JUCE_B64 = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"
PRIVATE_ID = b"JUCEPrivateData"


def juce_b64_encode(data: bytes) -> str:
    """juce::MemoryBlock::toBase64Encoding と同じ (「バイト数.」の後に、下位のビットから 6 ビットずつ)。"""
    value = int.from_bytes(data, "little")
    chars = (len(data) * 8 + 5) // 6
    return str(len(data)) + "." + "".join(JUCE_B64[(value >> (6 * i)) & 63] for i in range(chars))


def juce_b64_decode(text: str) -> bytes:
    size_text, _, body = text.strip().partition(".")
    size = int(size_text)
    value = 0
    for i, c in enumerate(body):
        value |= JUCE_B64.index(c) << (6 * i)
    return (value & ((1 << (8 * size)) - 1)).to_bytes(size, "little") if size else b""


def read_juce_xml(blob: bytes) -> str:
    magic, length = struct.unpack_from("<II", blob, 0)
    if magic != JUCE_XML_MAGIC:
        raise ValueError("not JUCE binary XML (VST3 state)")
    return blob[8:8 + length].decode("utf-8").rstrip("\0")


def write_juce_xml(text: str) -> bytes:
    body = text.encode("utf-8")
    return struct.pack("<II", JUCE_XML_MAGIC, len(body)) + body + b"\0"


def juce_private_trailer(component: bytes) -> bytes:
    """JUCE の VST3 の包みが、プラグインの状態の後に足す部分 (バイパスなど)。なければ空。"""
    if not component.endswith(PRIVATE_ID):
        return b""
    (private_size,) = struct.unpack_from("<Q", component, len(component) - len(PRIVATE_ID) - 8)
    return component[-(8 + private_size + 8 + len(PRIVATE_ID)):]


def element(text: str, name: str):
    return re.search(r"<%s>([^<]*)</%s>" % (name, name), text)


def make_vst3(template: bytes, raw: bytes) -> bytes:
    text = read_juce_xml(template)
    match = element(text, "IComponent")
    if match is None:
        raise ValueError("the VST3 template has no IComponent")
    trailer = juce_private_trailer(juce_b64_decode(match.group(1)))
    text = text[:match.start(1)] + juce_b64_encode(raw + trailer) + text[match.end(1):]
    # 編集側の状態は外す (JUCE のホストは、コンポーネントの状態からパラメーターを読み直す)
    text = re.sub(r"<IEditController>[^<]*</IEditController>", "", text)
    out = write_juce_xml(text)
    back = juce_b64_decode(element(read_juce_xml(out), "IComponent").group(1))
    assert back[:len(raw)] == raw and back[len(raw):] == trailer, "VST3 round trip"
    return out


def make_au(template: bytes, raw: bytes) -> bytes:
    info = plistlib.loads(template)
    if "jucePluginState" not in info:
        raise ValueError("the AU template has no jucePluginState")
    info["jucePluginState"] = raw
    out = plistlib.dumps(info, fmt=plistlib.FMT_BINARY)
    assert plistlib.loads(out)["jucePluginState"] == raw, "AU round trip"
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--raw", required=True, type=pathlib.Path, help="folder of *.fxfitstate (FXFIT_WRITE_FIXTURES)")
    parser.add_argument("--vst3-template", required=True, type=pathlib.Path)
    parser.add_argument("--au-template", required=True, type=pathlib.Path)
    parser.add_argument("--out", required=True, type=pathlib.Path)
    args = parser.parse_args()

    raws = sorted(args.raw.glob("*.fxfitstate"))
    if not raws:
        print("no *.fxfitstate in", args.raw, file=sys.stderr)
        return 1
    vst3_template = args.vst3_template.read_bytes()
    au_template = args.au_template.read_bytes()
    for kind, make, template in (("vst3", make_vst3, vst3_template), ("au", make_au, au_template)):
        folder = args.out / kind
        folder.mkdir(parents=True, exist_ok=True)
        for raw_path in raws:
            data = make(template, raw_path.read_bytes())
            target = folder / (raw_path.stem + ".state")
            target.write_bytes(data)
            print("%s %8d bytes" % (target, len(data)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
