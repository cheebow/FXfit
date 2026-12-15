#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""stretch_eval matrix の CSV を、報告用の表 (Markdown) にまとめる。  summarize.py <matrix.csv>
   聴取用の WAV の一覧 (TSV):  summarize.py --index <聴取用のフォルダー>"""
import sys

FIXED = ['material', 'lib', 'ratio', 'semitones', 'ok', 'targetFrames', 'outFrames', 'lengthDiff', 'tailSilenceMs',
         'soundEndErrMs', 'peakLevel', 'peakPosErrMs', 'peakToEndMs']


def load(path):
    rows = []
    with open(path) as f:
        next(f)
        for line in f:
            parts = line.rstrip('\n').split(',')
            r = dict(zip(FIXED, parts[:len(FIXED)]))
            r['note'] = ''
            for p in parts[len(FIXED):]:
                if '=' in p:
                    k, v = p.split('=', 1)
                    r[k] = v
                elif p:
                    r['note'] += p
            rows.append(r)
    return rows


def table(title, rows, cols):
    print('\n### ' + title + '\n')
    print('| ' + ' | '.join(cols) + ' |')
    print('|' + '---|' * len(cols))
    for r in rows:
        print('| ' + ' | '.join(r.get(c, '') for c in cols) + ' |')


def main():
    rows = load(sys.argv[1])
    pick = lambda f: [r for r in rows if f(r)]
    plain = lambda r: r['semitones'] == '+0'
    table('正弦波 440 Hz (ステレオで同じ): 倍率', pick(lambda r: r['material'] == 'sine440' and plain(r)),
          ['lib', 'ratio', 'lengthDiff', 'freq', 'cents', 'sineSNRdB', 'LminusR_dB', 'tailSilenceMs'])
    table('左 440 Hz・右 660 Hz: 倍率 (漏れ)', pick(lambda r: r['material'] == 'stereo440_660' and plain(r)),
          ['lib', 'ratio', 'cents', 'sineSNRdB', 'leakL_dB', 'leakR_dB'])
    table('クリック (250 ms ごと): 倍率', pick(lambda r: r['material'] == 'clicks' and plain(r)),
          ['lib', 'ratio', 'clickOnsetErrMeanMs', 'clickOnsetErrMaxMs', 'clickWidthMs', 'preEchoDb', 'clickLevel'])
    table('ノイズ (左右無相関): 倍率', pick(lambda r: r['material'] == 'noise' and plain(r)),
          ['lib', 'ratio', 'levelChange_dB', 'LRcorr', 'tailSilenceMs'])
    for m, t in [('riser', 'Riser (最後が最大で切れる)'), ('revcym', 'Reverse Cymbal (最後が最大で切れる)'),
                 ('impact', 'Impact (10 ms の位置の打撃)'), ('impact_rev', 'Impact の Reverse (打撃が最後)'),
                 ('riser_hit', 'Riser + 打撃、END = ピーク + 1 ms (Detect Peak と同じ)')]:
        table(t + ': 倍率', pick(lambda r, m=m: r['material'] == m and plain(r)),
              ['lib', 'ratio', 'lengthDiff', 'tailSilenceMs', 'soundEndErrMs', 'peakLevel', 'peakPosErrMs', 'peakToEndMs'])
    table('ピッチ (長さ 1 倍)', pick(lambda r: r['ratio'] == '1.00' and not plain(r)),
          ['material', 'lib', 'semitones', 'cents', 'sineSNRdB', 'leakL_dB', 'clickOnsetErrMeanMs', 'clickWidthMs', 'peakLevel', 'peakPosErrMs', 'peakToEndMs'])
    table('倍率とピッチの組み合わせ', pick(lambda r: r['ratio'] != '1.00' and not plain(r)),
          ['material', 'lib', 'ratio', 'semitones', 'cents', 'sineSNRdB', 'clickOnsetErrMeanMs', 'clickWidthMs', 'peakLevel', 'peakPosErrMs', 'peakToEndMs'])
    table('短い素材', pick(lambda r: r['material'].startswith('short')),
          ['material', 'lib', 'ratio', 'ok', 'lengthDiff', 'tailSilenceMs', 'peakLevel', 'peakPosErrMs', 'note'])
    table('小さい block の Signalsmith (40 ms・10 ms)', pick(lambda r: r['lib'] == 'ss-small' and not r['material'].startswith('short')),
          ['material', 'ratio', 'cents', 'sineSNRdB', 'clickOnsetErrMeanMs', 'clickWidthMs', 'preEchoDb', 'peakLevel', 'peakPosErrMs', 'peakToEndMs'])


def index(folder):
    import os, struct
    print('file\tmaterial\tcondition\tlibrary\tseconds\tpeak_dBFS')
    for f in sorted(os.listdir(folder)):
        if not f.endswith('.wav'):
            continue
        data = open(os.path.join(folder, f), 'rb').read()[44:]
        values = struct.unpack('<%df' % (len(data) // 4), data)
        peak = max(abs(v) for v in values)
        parts = f[:-4].split('__')
        cond, lib = (parts[1], parts[2]) if len(parts) == 3 else ('original', '-')
        import math
        print('%s\t%s\t%s\t%s\t%.2f\t%.1f' % (f, parts[0], cond, lib, len(values) / 2 / 48000, 20 * math.log10(peak) if peak > 0 else -999))


if __name__ == '__main__':
    if sys.argv[1] == '--index':
        index(sys.argv[2])
    else:
        main()
