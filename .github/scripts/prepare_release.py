#!/usr/bin/env python3
"""merge_prs.py で取り込んだソースの版と更新の確認先をこのフォーク用に書き換え、リリースの説明文を作る。

  python3 prepare_release.py --work <取り込んだソース> --plan plan.json --releases releases.json --repo owner/name --notes notes.md

own-features.txt (このスクリプトの 1 つ上のフォルダ) に、上流へは出さずこのフォークの版にだけ入れている機能を 1 行に 1 つ書く。
releases.json はこのフォークの Release の一覧 (GitHub API の形)。版は「上流の版.連番」(例 1.0.1.2) にする。
標準出力に、GitHub Actions の出力の形で version・changed を書く。前に出したものと中身が同じなら changed=false で、書き換えはしない。
"""
import argparse
import json
import os
import re
import sys

UPSTREAM_REPO = 'shuntilettuce/Japanese-IME-for-HarmonyOS-next'
WIN = 'desktop/windows/'


def main():
    ap = argparse.ArgumentParser()
    for k in ('work', 'plan', 'releases', 'repo', 'notes'):
        ap.add_argument('--' + k, required=True)
    ap.add_argument('--force', action='store_true', help='中身が前と同じでも新しい版を出す')
    a = ap.parse_args()
    plan = json.load(open(a.plan, encoding='utf-8'))
    releases = json.load(open(a.releases, encoding='utf-8'))

    def edit(path, pairs):
        """pairs の書き換えをする。1 か所も当たらなければ止める (上流の書き方が変わったのに気づかず出すのを防ぐ)"""
        full = os.path.join(a.work, path)
        with open(full, encoding='utf-8', newline='') as f:
            s = f.read()
        for pat, rep in pairs:
            s, n = re.subn(pat, lambda m: rep, s)
            if n == 0:
                sys.exit(f'{path}: 書き換える所が見つからない: {pat}')
        with open(full, 'w', encoding='utf-8', newline='') as f:
            f.write(s)

    # 画面の文言は番号で引く。別々の PR が同じ番号を使うと、git では重ならずに合わさって違う文言が出る (1.0.1.3 で起きた)
    seen = {}
    def unique(pairs):
        for k, v in pairs:
            if k in seen and seen[k] != v:
                sys.exit(f'strings.json の番号 {k} が重なっている: {seen[k]!r} と {v!r}')
            seen[k] = v
        return dict(pairs)
    json.loads(open(os.path.join(a.work, WIN + 'strings.json'), encoding='utf-8-sig').read(), object_pairs_hook=unique)
    for name in sorted(os.listdir(os.path.join(a.work, WIN))):
        if name.endswith(('.cpp', '.h')):
            text = open(os.path.join(a.work, WIN + name), encoding='utf-8-sig').read()
            lost = sorted({n for n in re.findall(r'\bT\((\d+)\)', text) if n not in seen}, key=int)
            if lost:
                sys.exit(f'{name}: strings.json に無い番号を使っている: {", ".join(lost)}')

    src = open(os.path.join(a.work, WIN + 'settings_app.cpp'), encoding='utf-8').read()
    m = re.search(r'VERSION\[\] = L"(\d+)\.(\d+)\.(\d+)"', src)
    if not m:
        sys.exit('settings_app.cpp から版を読めない')
    base = '.'.join(m.groups())
    key = f'<!-- build-key: {plan["content_key"]} -->'
    # タグは windows-v1.0.1.2 の形。アプリの更新の確認がこの形のタグと添付の名前を探す
    mine = [(r, re.fullmatch(r'windows-v([\d.]+)\.(\d+)', r['tag_name'])) for r in releases]
    mine = [(r, t) for r, t in mine if t]
    newest = max(mine, key=lambda x: [int(v) for v in x[0]['tag_name'][len('windows-v'):].split('.')], default=None)
    changed = a.force or newest is None or key not in (newest[0].get('body') or '')
    number = 1 + max([int(t[2]) for _, t in mine if t[1] == base], default=0)
    version = f'{base}.{number}'
    print(f'version={version}')
    print(f'changed={"true" if changed else "false"}')
    if not changed:
        return

    dotted, comma = re.escape(base), base.replace('.', ',')
    edit(WIN + 'settings_app.cpp', [(rf'VERSION\[\] = L"{dotted}"', f'VERSION[] = L"{version}"')])
    for rc in ('shunti_ime.rc', 'settings_app.rc', 'hand_app.rc'):
        edit(WIN + rc, [(rf'(?<= FILEVERSION ){comma},0', f'{comma},{number}'), (rf'(?<= PRODUCTVERSION ){comma},0', f'{comma},{number}'),
                        (rf'(?<="FileVersion", "){dotted}(?=")', version), (rf'(?<="ProductVersion", "){dotted}(?=")', version)])
    # 更新の確認先をこのフォークに (上流のままだと、更新したときに PR の入っていない版に置き換わる)
    edit(WIN + 'update.cpp', [(rf'(?<=/repos/){re.escape(UPSTREAM_REPO)}(?=/releases)', a.repo)])
    edit('desktop/core/release_info.cpp', [(rf'(?<=github\.com/){re.escape(UPSTREAM_REPO)}(?=/releases/tag/)', a.repo)])

    up = f'https://github.com/{UPSTREAM_REPO}'
    sha = plan['upstream_sha']
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'own-features.txt'), encoding='utf-8') as f:
        own = [l.strip() for l in f if l.strip()]
    plain = [t.replace('--', '-').replace('>', '') for t in own + [p['title'] for p in plan['included']]]
    shown = [f'上流の {base} ({sha[:7]}) まで取り込み'] + plain
    if len(shown) > 8:   # アプリの更新の画面に出るのは 8 行まで
        shown = shown[:7] + [f'ほか {len(shown) - 7} 件']
    lines = [f'<!-- 更新の確認', *[f'- {s}' for s in shown], '-->',
             f'[上流]({up}) の最新のソース ({base}、[`{sha[:7]}`]({up}/commit/{sha})) に、このリポジトリだけの機能と、上流へ提案中の変更を取り込んだ非公式の Windows 版です。',
             '', '## この版だけの機能', '', *([f'- {t}' for t in own] or ['- なし']), '', '## 上流へ提案中の変更', '']
    lines += [f'- [{p["title"]}]({p["url"]})' for p in plan['included']] or ['- なし']
    lines += ['', '## 入れ方', '',
              f'`shunti-IME-windows-{version}.zip` を展開して `install.bat` を実行します。設定画面の更新の確認は、この非公式版の新しい版を探します。',
              '', '一部のモデルと表は、上流の Windows 版の zip に入っているものをそのまま使っています。', '', key, '']
    with open(a.notes, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines))


if __name__ == '__main__':
    main()
