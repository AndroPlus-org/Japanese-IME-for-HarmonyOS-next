#!/usr/bin/env python3
"""merge_prs.py で取り込んだソースの版と更新の確認先をこのフォーク用に書き換え、リリースの説明文を作る。

  python3 prepare_release.py --work <取り込んだソース> --plan plan.json --releases releases.json --repo owner/name --notes notes.md

own-features.txt (このスクリプトの 1 つ上のフォルダ) に、上流へは出さずこのフォークの版にだけ入れている機能を 1 行に 1 つ書く。
Android 版の分は own-features-android.txt に書く。行の形は「[分野] 名前: 説明」。分野は CATEGORIES から選ぶ (無い行は「その他」に入る)。
説明文は、変わったこと・ダウンロード・機能の名前の表だけを初めから見せ、長い説明は折りたたむ。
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

from rebrand import rebrand

UPSTREAM_REPO = 'shuntilettuce/Japanese-IME-for-HarmonyOS-next'
WIN = 'desktop/windows/'
GRADLE = 'android/app/build.gradle.kts'
CATEGORIES = ['変換', '予測と候補', '間違いの直し', 'キー操作', '画面と設定', '連携']   # 機能の表に並べる順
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
    """機能の一覧: (分野, 名前, 説明) を、書いてある順に"""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', name)
    if not os.path.exists(path):
        return []
    with open(path, encoding='utf-8') as f:
        found = [re.fullmatch(r'(?:\[([^\]]+)\] *)?(.+?)(?:: (.+))?', l.strip()) for l in f if l.strip()]
    return [(m[1] or 'その他', m[2], m[3] or '') for m in found]


def line(name, text):
    return f'**{name}**: {text}' if text else f'**{name}**'


def brief(text):
    """説明の 1 文目だけ。終わりのかっこ書きも除く"""
    depth, start = 0, len(text)
    for i, c in enumerate(text):
        if c == '(':
            depth += 1
            start = i if depth == 1 else start
        elif c == ')':
            depth -= 1
        elif c == '。' and depth == 0:
            text = text[:i]
            break
    return text[:start].rstrip() if text.endswith(')') and start < len(text) else text


def old_features(body):
    """前の Release の説明から、機能の名前と説明を読む: {'Windows': {名前: 説明}, 'Android': {…}} (名前を太字にする前の形も読める)"""
    found, now = {'Windows': {}, 'Android': {}}, None
    for l in body.splitlines():
        if l.startswith('#'):
            m = re.match(r'#+ (Windows|Android) 版.*だけの機能', l)
            now = m and found[m[1]]
        elif now is not None and l.startswith('- '):
            name, _, text = l[2:].replace('**', '').partition(': ')
            now[name] = text
    return found


def compared(releases):
    """変わったことを比べる相手の Release: (Release, すぐ前のものか)。無ければ (None, True)

    直しだけの Release が続くと、その前に追加した機能が目立たなくなる。すぐ前が直しだけなら、機能が最後に変わった Release の 1 つ前と比べて、その分も一緒に載せる
    """
    mine = sorted((r for r in releases if '<!-- build-key: ' in (r.get('body') or '') and not r.get('draft')),
                  key=lambda r: r.get('published_at') or '', reverse=True)
    has = [old_features(r['body']) for r in mine]
    for i in range(len(mine) - 1):
        if has[i] != has[i + 1]:
            return (mine[i + 1], False) if i else (mine[0], True)
    return (mine[0] if mine else None), True


def feature_table(own):
    """分野ごとに、機能の名前だけを並べた表"""
    cats = [c for fs in own.values() for c, _, _ in fs]
    order = [c for c in CATEGORIES if c in cats] + sorted(set(cats) - set(CATEGORIES))
    def cell(fs, c):
        return '<br>'.join(n.replace('|', '\\|') for k, n, _ in fs if k == c) or '-'
    return ['| | ' + ' | '.join(own) + ' |', '|---' * (len(own) + 1) + '|',
            *['| ' + ' | '.join([f'**{c}**', *[cell(fs, c) for fs in own.values()]]) + ' |' for c in order]]


def news(own, included, sha, base, old):
    """前の Release から変わったこと。1 つ目は全体の分、2 つ目は機能の分 (対象の版, 種類, 名前, 説明)"""
    whole = [] if f'`{sha[:7]}`' in old else [f'上流の {base} (`{sha[:7]}`) まで取り込み']
    whole += [f'上流へ提案中の変更を追加: {p["title"]}' for p in included if p['url'] + ')' not in old]
    before, found = old_features(old), []
    for side, fs in own.items():
        for _, name, text in fs:
            if before[side].get(name) == text:
                continue
            kind = '変更' if name in before[side] else '追加'
            text = brief(text) if kind == '追加' else text   # 変更は、変わった所が 2 文目やかっこ書きのこともあるので全文
            same = next((f for f in found if f[1:] == [kind, name, text]), None)
            if same:
                same[0] += '・' + side   # Windows 版と Android 版で同じ文なら 1 行にまとめる
            else:
                found.append([side, kind, name, text])
    return whole, sorted(found, key=lambda f: f[1] != '追加')


def folded(title, lines):
    return ['<details>', f'<summary>{title}</summary>', '', *lines, '', '</details>', '']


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
        'title': f'SPlus IME: Windows {version}' + (f'・Android {apk[0]}' if apk else '') + ' (PR 取り込み)',
        'zip_tag': '' if changed else newest[0]['tag_name'], 'zip_name': '' if changed else f'shunti-IME-windows-{version}.zip',
        'apk_tag': apk[1] if apk else '', 'apk_name': apk[2] if apk and not android_changed else '',
    }
    print('\n'.join(f'{k}={v}' for k, v in out.items()))
    if android_changed:
        edit(GRADLE, [(r'(?<=val forkBuild = )\d+', str(android_number))])
    if changed:
        edit_windows(edit, a.repo, base, number, version)
        rebrand(a.work)
    if not changed and not android_changed:
        return

    up = f'https://github.com/{UPSTREAM_REPO}'
    sha = plan['upstream_sha']
    own = {'Windows': features('own-features.txt')}
    if apk:
        own['Android'] = features('own-features-android.txt')
    last, just_before = compared(releases)
    whole, changes = news(own, plan['included'], sha, base, last['body']) if last else ([], [])

    # アプリの更新の画面に出る分 (Windows 版だけが読む)。新しいものから先に、8 行まで
    fresh = [(kind, name) for side, kind, name, _ in changes if 'Windows' in side]
    plain = [f'{kind}: {name}: {text}' for side, kind, name, text in changes if 'Windows' in side]
    plain += [f'{name}: {text}' for _, name, text in own['Windows'] if name not in [n for _, n in fresh]]
    plain = [t.replace('--', '-').replace('>', '') for t in plain + [p['title'] for p in plan['included']]]
    shown = [f'上流の {base} ({sha[:7]}) まで取り込み'] + plain
    if len(shown) > 8:
        shown = shown[:7] + [f'ほか {len(shown) - 7} 件']

    def link(name):
        return f'[{name}](https://github.com/{a.repo}/releases/download/{out["tag"]}/{name})'

    def row(side, name, new, how):
        return f'| **{side}** | {link(name)} | {"新しいバージョン" if new else "前のバージョンと同じ"} | {how} |'

    lines = ['<!-- 更新の確認', *[f'- {s}' for s in shown], '-->']
    if last:
        since = '前のバージョン' if just_before else (last.get('name') or last['tag_name']).split(' (')[0] + ' '
        lines += [f'## {since}から変わったこと', '', *[f'- {kind} ({side}) {line(name, text)}' for side, kind, name, text in changes],
                  *[f'- {t}' for t in whole],
                  *([] if whole or changes else ['- 細かい直しだけです (機能の追加はありません)']), '']
    lines += ['## ダウンロード', '', '| | ファイル | 中身 | 入れ方 |', '|---|---|---|---|',
              row('Windows', f'shunti-IME-windows-{version}.zip', changed, '展開して `install.bat` を実行')]
    if apk:
        lines += [row('Android', apk[2], android_changed, 'スマホで開いて入れる (Android 8.0 以降、64 ビット)')]
    lines += ['', '## このフォークだけの機能', '',
              f'SPlus IME は、フォーク元の [shunti IME]({up}) の {base} ([`{sha[:7]}`]({up}/commit/{sha})) に、次の機能を足した非公式のソフトです。', '',
              '[開発を応援する](https://github.com/sponsors/AndroPlus-org) ・ [androplus.jp](https://androplus.jp)', '', *feature_table(own), '']
    described = []
    for side, fs in own.items():
        described += [f'### {side} 版だけの機能', '', *([f'- {line(n, t)}' for _, n, t in fs] or ['- なし']), '']
    lines += folded('それぞれの機能の説明', described[:-1])
    if plan['included']:
        lines += folded(f'上流へ提案中の変更 ({len(plan["included"])} 件)', [f'- [{p["title"]}]({p["url"]})' for p in plan['included']])
    how = ['### Windows', '', '- 設定画面の更新の確認は、このフォークの新しいバージョンを探します。',
           '- フォーク元の Windows 版と一緒には入れられません。入れると置き換わり、設定・辞書・学習は引き継がれます。',
           '- 一部のモデルと表は、上流の Windows 版の zip に入っているものをそのまま使っています。']
    if apk:
        how += ['', '### Android', '', '- 入れた後に、アプリの「使い始める」の手順でキーボードを有効にします。', '- 前のバージョンからは、そのまま上書きで入れられます。',
                *(['- 1.4.1.5 までのバージョンからは、署名の鍵が変わったので、一度消してから入れ直してください。ユーザー辞書は、先に書き出すか同期しておくと戻せます。'] if ver(apk[0]) > [1, 4, 1, 5] else []),
                '- 上流の Android 版とは別のアプリとして入ります。そちらの設定・辞書・学習は引き継がれません。', '- インターネットの権限は持っていません。',
                *([f'- APK の SHA-256: `{apk[3]}`'] if apk[3] else [])]
    lines += folded('入れるときの注意', how)
    lines += [key, *([android_key] if android_key else []), '']
    with open(a.notes, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines))


if __name__ == '__main__':
    main()
