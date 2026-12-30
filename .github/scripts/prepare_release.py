#!/usr/bin/env python3
"""merge_prs.py で取り込んだソースの版と更新の確認先をこのフォーク用に書き換え、リリースの説明文を作る。

  python3 prepare_release.py --work <取り込んだソース> --plan plan.json --releases releases.json --repo owner/name --notes notes.md

own-features.txt (このスクリプトの 1 つ上のフォルダ) に、上流へは出さずこのフォークの版にだけ入れている機能を 1 行に 1 つ書く。
Android 版の分は own-features-android.txt に書く。
Windows 版と Android 版は 1 つの Release に並べる。中身が前と同じ側は作らずに、前の Release のファイルを引き継ぐ。
Android 版の版は「上流の版.連番」(例 1.4.1.6)。--android が無い (署名の鍵を登録していない) ときは、APK はいつも引き継ぐ。
releases.json はこのフォークの Release の一覧 (GitHub API の形)。版は「上流の版.連番」(例 1.0.1.2) にする。
標準出力に、GitHub Actions の出力の形で書く:
  version・changed              Windows 版の版と、作り直すか
  android_version・android_changed  Android 版の版と、作り直すか
  tag・title                    Release のタグと題名 (Windows 版を作るときは windows-v…、Android 版だけのときは windows-v…-android-v…)
  zip_tag・zip_name・apk_tag・apk_name  引き継ぐファイルのあるタグと名前 (作り直す側は空)
どちらも変わっていなければ、ソースの書き換えはしない。
"""
import argparse
import json
import os
import re
import sys

UPSTREAM_REPO = 'shuntilettuce/Japanese-IME-for-HarmonyOS-next'
WIN = 'desktop/windows/'
GRADLE = 'android/app/build.gradle.kts'
APK_SHA = '@@APK_SHA256@@'   # 署名した後でないと分からないので、Release を出すときに入れる


def ver(s):
    return [int(v) for v in s.split('.')]


def newest_apk(releases):
    """いちばん新しい APK: (版, タグ, ファイル名, SHA-256, Release の説明)。無ければ None"""
    found = []
    for r in releases:
        for f in r.get('assets') or []:
            m = re.fullmatch(r'shunti-IME-android-(\d+(?:\.\d+)*)\.apk', f['name'])
            if m and not r.get('draft'):
                found.append((m[1], r['tag_name'], f['name'], (f.get('digest') or '').removeprefix('sha256:'), r.get('body') or ''))
    return max(found, key=lambda x: ver(x[0]), default=None)


def features(name):
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', name)
    if not os.path.exists(path):
        return []
    with open(path, encoding='utf-8') as f:
        return [l.strip() for l in f if l.strip()]


def edit_windows(edit, repo, base, number, version):
    """Windows 版のソースに、このフォークの版と更新の確認先を書き込む"""
    dotted, comma = re.escape(base), base.replace('.', ',')
    edit(WIN + 'settings_app.cpp', [(rf'VERSION\[\] = L"{dotted}"', f'VERSION[] = L"{version}"')])
    for rc in ('shunti_ime.rc', 'settings_app.rc', 'hand_app.rc'):
        edit(WIN + rc, [(rf'(?<= FILEVERSION ){comma},0', f'{comma},{number}'), (rf'(?<= PRODUCTVERSION ){comma},0', f'{comma},{number}'),
                        (rf'(?<="FileVersion", "){dotted}(?=")', version), (rf'(?<="ProductVersion", "){dotted}(?=")', version)])
    # 更新の確認先をこのフォークに (上流のままだと、更新したときに PR の入っていない版に置き換わる)
    edit(WIN + 'update.cpp', [(rf'(?<=/repos/){re.escape(UPSTREAM_REPO)}(?=/releases)', repo)])
    edit('desktop/core/release_info.cpp', [(rf'(?<=github\.com/){re.escape(UPSTREAM_REPO)}(?=/releases/tag/)', repo)])


def main():
    ap = argparse.ArgumentParser()
    for k in ('work', 'plan', 'releases', 'repo', 'notes'):
        ap.add_argument('--' + k, required=True)
    ap.add_argument('--force', action='store_true', help='中身が前と同じでも新しい版を出す')
    ap.add_argument('--android', action='store_true', help='Android 版も作る')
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
    version = f'{base}.{number}' if changed else newest[0]['tag_name'][len('windows-v'):]

    # Android 版
    gradle = open(os.path.join(a.work, GRADLE), encoding='utf-8').read()
    m = re.search(r'versionName = "(\d+(?:\.\d+)*)"', gradle)
    if not m:
        sys.exit('build.gradle.kts から版を読めない')
    old = newest_apk(releases)
    old_key = re.search(r'<!-- android-key: \w+ -->', old[4]) if old else None
    android_key = f'<!-- android-key: {plan["android_key"]} -->'
    android_changed = a.android and (a.force or not old_key or old_key[0] != android_key)
    if android_changed:
        # 番号が前より小さいと、使っている人が更新できない。前の Release や APK が消されていても戻らないように、
        # 残っているファイル名・タグ・題名・説明に出てくる番号と、ソースの forkBuild のどれよりも大きくする
        seen_in = '\n'.join([t for r in releases for t in (r['tag_name'], r.get('name') or '', r.get('body') or '', *[f['name'] for f in r.get('assets') or []])])
        used = [int(n) for n in re.findall(rf'(?:shunti-IME-android-|android-v|Android |Android 版 \(){re.escape(m[1])}\.(\d+)', seen_in)]
        floor = re.search(r'val forkBuild = (\d+)', gradle)
        if not floor:
            sys.exit('build.gradle.kts から forkBuild を読めない')
        android_number = 1 + max(used + [int(floor[1])])
        android_version = f'{m[1]}.{android_number}'
        apk = (android_version, '', f'shunti-IME-android-{android_version}.apk', APK_SHA)
    else:
        apk = old
        android_key = old_key[0] if old_key else ''

    out = {
        'version': version, 'changed': str(changed).lower(),
        'android_version': apk[0] if apk else '', 'android_changed': str(android_changed).lower(),
        # GitHub の一覧は、同じ日の Release をタグの名前の順 (後ろの文字ほど上) に並べる。android-v… だと、同じ日の windows-v… の下に入り、
        # 古い版が一番上に見えた。windows-v<今の版>-android-v… なら、その windows-v… のすぐ上に来る (アプリの更新の確認は、版の数字だけを読む)
        'tag': f'windows-v{version}' + ('' if changed or not android_changed else f'-android-v{android_version}'),
        'title': f'Windows {version}' + (f'・Android {apk[0]}' if apk else '') + ' (PR 取り込み版)',
        'zip_tag': '' if changed else newest[0]['tag_name'], 'zip_name': '' if changed else f'shunti-IME-windows-{version}.zip',
        'apk_tag': apk[1] if apk else '', 'apk_name': apk[2] if apk and not android_changed else '',
    }
    print('\n'.join(f'{k}={v}' for k, v in out.items()))
    if android_changed:
        edit(GRADLE, [(r'(?<=val forkBuild = )\d+', str(android_number))])
    if changed:
        edit_windows(edit, a.repo, base, number, version)
    if not changed and not android_changed:
        return

    up = f'https://github.com/{UPSTREAM_REPO}'
    sha = plan['upstream_sha']
    own = features('own-features.txt')
    plain = [t.replace('--', '-').replace('>', '') for t in own + [p['title'] for p in plan['included']]]
    shown = [f'上流の {base} ({sha[:7]}) まで取り込み'] + plain
    if len(shown) > 8:   # アプリの更新の画面に出るのは 8 行まで
        shown = shown[:7] + [f'ほか {len(shown) - 7} 件']
    lines = [f'<!-- 更新の確認', *[f'- {s}' for s in shown], '-->',
             f'[上流]({up}) の最新のソース ({base}、[`{sha[:7]}`]({up}/commit/{sha})) に、このリポジトリだけの機能と、上流へ提案中の変更を取り込んだ非公式の {"Windows 版と Android 版" if apk else "Windows 版"}です。',
             '', '## Windows 版だけの機能' if apk else '## この版だけの機能', '', *([f'- {t}' for t in own] or ['- なし']), '', '## 上流へ提案中の変更', '']
    lines += [f'- [{p["title"]}]({p["url"]})' for p in plan['included']] or ['- なし']
    if apk:
        i = lines.index('## 上流へ提案中の変更')
        lines[i:i] = [f'## Android 版 ({apk[0]}) だけの機能', '', *[f'- {t}' for t in features('own-features-android.txt')], '']
    lines += ['', '## 入れ方' + (' (Windows)' if apk else ''), '',
              f'`shunti-IME-windows-{version}.zip` を展開して `install.bat` を実行します。設定画面の更新の確認は、この非公式版の新しい版を探します。',
              '', '一部のモデルと表は、上流の Windows 版の zip に入っているものをそのまま使っています。', '']
    if apk:
        again = ' (1.4.1.5 までの版からは、署名の鍵が変わったので、一度消してから入れ直してください。ユーザー辞書は、先に書き出すか同期しておくと戻せます)' if ver(apk[0]) > [1, 4, 1, 5] else ''
        lines += ['## 入れ方 (Android)', '',
                  f'`{apk[2]}` をスマホで開いて入れ、アプリの「使い始める」の手順でキーボードを有効にします。前の版からは、そのまま上書きで入れられます{again}。Android 8.0 以降の、64 ビット (arm64) の端末で使えます。', '',
                  '上流の Android 版とは別のアプリとして入ります。上流版の設定・辞書・学習は引き継がれません。インターネットの権限は持っていません。', '',
                  *([f'SHA-256: `{apk[3]}`', ''] if apk[3] else [])]
    lines += [key, *([android_key] if android_key else []), '']
    with open(a.notes, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines))


if __name__ == '__main__':
    main()
