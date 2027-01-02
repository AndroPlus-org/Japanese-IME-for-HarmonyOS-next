#!/usr/bin/env python3
"""分野の決まっていない新しいカテゴリが Verbivium に増えたら、GitHub の Issue で知らせる (1 つのカテゴリにつき 1 回だけ)

  python3 -I report.py <build.py の作業用のフォルダ> [--dry-run]

build.py が書いた _new_tags.json を読む。環境変数 GITHUB_REPOSITORY と GH_TOKEN を使う (--dry-run は文を出すだけ)
"""
import json
import os
import re
import subprocess
import sys
import urllib.parse


def gh(*args, data=None):
    return json.loads(subprocess.run(['gh', 'api', *args], input=data, stdout=subprocess.PIPE, text=True, check=True).stdout)


def mark(slug):
    return f'<!-- verbivium-tag: {urllib.parse.quote(slug, safe="")} -->'


def plain(s):
    """だれでも付けられる名前なので、飾りや @ の呼び出しにならない形にする"""
    return re.sub(r'[`\s]+', ' ', s).strip()[:40]


def issue(tags):
    rows = [f'- `{plain(t["name"])}` ({t["words"]:,} 語) {mark(t["slug"])}' for t in tags]
    return {'title': 'Verbivium に新しいカテゴリがあります: ' + '、'.join(plain(t['name']) for t in tags[:5]) + (' ほか' if len(tags) > 5 else ''),
            'body': '\n'.join(['分野別の追加辞書の元のデータに、まだ使うかどうかを決めていないカテゴリが増えました。今は入れていません。', '', *rows, '',
                               '- 使うとき: `tools/field_words/build.py` の `FIELDS` に足す。新しい分野にするなら、設定の画面にも足す (`desktop/core/field_words.h`・`FieldWords.kt`・`more_config.h`)。ふだんの文の変換が悪くならないかも確かめる',
                               '- 使わないとき: `tools/field_words/build.py` の `UNUSED` に足す', '',
                               'この Issue を閉じても、同じカテゴリについて新しい Issue は作りません。'])}


def main():
    with open(os.path.join(sys.argv[1], '_new_tags.json'), encoding='utf-8') as f:
        tags = [t for t in json.load(f) if t['words']]   # まだ語の無いカテゴリは、語が入ってから知らせる
    if '--dry-run' in sys.argv:
        print(json.dumps(issue(tags), ensure_ascii=False, indent=1) if tags else '新しいカテゴリは無い')
        return
    if not tags:
        print('新しいカテゴリは無い')
        return
    repo = os.environ['GITHUB_REPOSITORY']
    told = ''.join(x['body'] or '' for x in gh(f'repos/{repo}/issues?state=all&creator=github-actions%5Bbot%5D&per_page=100'))
    tags = [t for t in tags if mark(t['slug']) not in told]
    print(gh(f'repos/{repo}/issues', '--input', '-', data=json.dumps(issue(tags)))['html_url'] if tags else '新しいカテゴリは、もう知らせてある')


if __name__ == '__main__':
    main()
