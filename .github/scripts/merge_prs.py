#!/usr/bin/env python3
"""上流の最新のソースに、このフォークから上流へ出している PR をすべて取り込む。

  python3 merge_prs.py --prs prs.json --work <空のフォルダ> --out plan.json [--rr-cache <フォルダ>]

prs.json は GitHub API の「PR の一覧」の形 (使うのは number・title・html_url・base.ref・head.ref・head.sha)。
結果は plan.json に書く。取り込めない PR があれば conflicts に入れ、終了コード 2 で終わる。
--own は、上流へは出さず、このリポジトリの版にだけ入れる変更のあるコミット (既定のブランチ)。上流の PR の後に取り込む。
--extra は、--own の代わりに最後に取り込むコミット (このリポジトリの PR を試すとき。PR をマージした後の既定のブランチ)。取り込めなければ止まる。
どちらも、Windows 版・Linux 版・Android 版の中身に関わらないファイル (README・サイトなど) が重なったら、上流の側を使う。
--rr-cache は git rerere の記録の置き場所。PR どうしのコンフリクトを一度直して記録しておくと、次から同じ直し方を使う。
"""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys

UPSTREAM = 'https://github.com/shuntilettuce/Japanese-IME-for-HarmonyOS-next'
# Windows 版の中身が変わったかどうかを見る場所 (ここが前と同じなら出し直さない)
PATHS = ['.github/scripts/rebrand.py', 'desktop', 'entry/src/main/cpp', 'entry/src/main/resources/rawfile', 'tools/ai_assets.json', 'tools/fetch_ai_assets.py']
IGNORE = ('desktop/linux/', 'desktop/tests/', 'desktop/tools/')
# Android 版の中身が変わったかどうかを見る場所
ANDROID_PATHS = ['android', 'entry/src/main/cpp', 'entry/src/main/resources/rawfile', 'desktop/core', 'desktop/windows/voice_heard_core.h',
                 'desktop/windows/voice_core.h', 'desktop/windows/voice_e1.h', 'tools/ai_assets.json', 'tools/fetch_ai_assets.py']
ANDROID_IGNORE = ('android/app/src/test/',)
# Linux 版の中身が変わったかどうかを見る場所
LINUX_PATHS = ['.github/scripts/rebrand.py', 'desktop/linux', 'desktop/core', 'desktop/data', 'desktop/layouts', 'desktop/windows/LICENSE.txt',
               'entry/src/main/cpp', 'entry/src/main/resources/rawfile', 'tools/ai_assets.json', 'tools/fetch_ai_assets.py']
LINUX_IGNORE = ('desktop/linux/tests/',)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--prs', required=True)
    ap.add_argument('--work', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--rr-cache')
    ap.add_argument('--own', help='このリポジトリの版にだけ入れる変更 (リポジトリの URL:コミット)')
    ap.add_argument('--extra', help='最後に取り込むコミット (リポジトリの URL:コミット)')
    a = ap.parse_args()
    work = os.path.abspath(a.work)

    def git(*args, check=True):
        r = subprocess.run(['git', '-C', work, *args], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding='utf-8')
        if check and r.returncode:
            sys.exit(f'git {" ".join(args)}\n{r.stdout}')
        return r

    def conflicted():
        return git('diff', '--name-only', '--diff-filter=U').stdout.split('\n')[:-1]

    def merging():
        return git('rev-parse', '-q', '--verify', 'MERGE_HEAD', check=False).returncode == 0

    def merge_commit(spec):
        """リポジトリの URL:コミット を取り込む。直せずに残ったファイルの一覧を返す (空なら取り込めた)"""
        repo, sha = spec.rsplit(':', 1)
        git('fetch', '-q', repo, sha)
        r = git('merge', '-q', '--no-edit', 'FETCH_HEAD', check=False)
        if r.returncode == 0:
            return []
        if not merging():
            sys.exit(f'{sha} の取り込みに失敗\n{r.stdout}')
        for f in conflicted():
            if not any(f == p or f.startswith(p + '/') for p in PATHS + LINUX_PATHS + ANDROID_PATHS):
                if git('cat-file', '-e', f'HEAD:{f}', check=False).returncode == 0:
                    git('checkout', 'HEAD', '--', f)
                else:
                    git('rm', '-q', '-f', '--', f)
        left = conflicted()
        if not left:
            git('commit', '-q', '--no-edit')
        return left

    prs = sorted(json.load(open(a.prs, encoding='utf-8')), key=lambda p: p['number'])
    os.makedirs(work, exist_ok=True)
    git('init', '-q')
    for k, v in {'user.name': 'windows-build', 'user.email': 'windows-build@users.noreply.github.com', 'core.autocrlf': 'false',
                 'rerere.enabled': 'true', 'rerere.autoupdate': 'true', 'merge.conflictStyle': 'merge'}.items():
        git('config', k, v)
    if git('remote', 'get-url', 'upstream', check=False).returncode:
        git('remote', 'add', 'upstream', UPSTREAM)
    if a.rr_cache and os.path.isdir(a.rr_cache):
        shutil.copytree(a.rr_cache, os.path.join(work, '.git', 'rr-cache'), dirs_exist_ok=True)

    # 既定のブランチと、PR の出し先のブランチ (feature/windows など) を取ってくる
    head = git('ls-remote', '--symref', 'upstream', 'HEAD').stdout
    default = next(l.split()[1][len('refs/heads/'):] for l in head.splitlines() if l.startswith('ref: '))
    bases = [default] + sorted({p['base']['ref'] for p in prs} - {default})
    git('fetch', '-q', 'upstream', *[f'+refs/heads/{b}:refs/remotes/upstream/{b}' for b in bases],
        *[f'+refs/pull/{p["number"]}/head:refs/prs/{p["number"]}' for p in prs])

    git('checkout', '-q', '--detach', f'refs/remotes/upstream/{default}')
    for b in bases[1:]:
        if git('merge', '-q', '--no-edit', f'refs/remotes/upstream/{b}', check=False).returncode:
            sys.exit(f'上流の {default} と {b} を合わせられない: {conflicted()}')
    base_sha = git('rev-parse', 'HEAD').stdout.strip()
    upstream_sha = git('rev-parse', f'refs/remotes/upstream/{default}').stdout.strip()

    included, conflicts = [], []
    for p in prs:
        ref = f'refs/prs/{p["number"]}'
        info = {'number': p['number'], 'title': p['title'], 'url': p['html_url'], 'base': p['base']['ref'],
                'branch': p['head']['ref'], 'sha': git('rev-parse', ref).stdout.strip()}
        r = git('merge', '-q', '--no-edit', ref, check=False)
        if r.returncode and not conflicted() and merging():
            r = git('commit', '-q', '--no-edit', check=False)   # rerere が前と同じ直し方で直せた
        if r.returncode == 0:
            included.append(info)
            continue
        info['files'] = conflicted()
        if not info['files']:
            sys.exit(f'PR {p["number"]} の取り込みに失敗\n{r.stdout}')
        git('merge', '--abort', check=False)
        # PR の出し先のブランチとだけ合わせてみて、PR 自体の遅れか、ほかの PR との重なりかを分ける
        alone = git('merge-tree', '--write-tree', f'refs/remotes/upstream/{p["base"]["ref"]}', ref, check=False).returncode
        info['kind'] = 'upstream' if alone else 'other_pr'
        conflicts.append(info)

    if a.own:
        left = merge_commit(a.own)
        if left:
            git('merge', '--abort')
            conflicts.append({'title': 'このリポジトリだけの変更', 'url': '', 'branch': '既定のブランチ', 'kind': 'own', 'files': left})
    if a.extra:
        left = merge_commit(a.extra)
        if left:
            sys.exit(f'試す PR を取り込めない: {left}')

    def content_key(paths, ignore):
        listing = [l for l in git('ls-tree', '-r', 'HEAD', '--', *paths).stdout.splitlines() if not l.split('\t', 1)[1].startswith(ignore)]
        return hashlib.sha256('\n'.join(listing).encode()).hexdigest()

    plan = {'upstream_branch': default, 'upstream_sha': upstream_sha, 'base_sha': base_sha, 'included': included, 'conflicts': conflicts,
            'content_key': content_key(PATHS, IGNORE), 'linux_key': content_key(LINUX_PATHS, LINUX_IGNORE),
            'android_key': content_key(ANDROID_PATHS, ANDROID_IGNORE)}
    with open(a.out, 'w', encoding='utf-8') as f:
        json.dump(plan, f, ensure_ascii=False, indent=2)
        f.write('\n')
    print(json.dumps(plan, ensure_ascii=False, indent=2))
    sys.exit(2 if conflicts else 0)


if __name__ == '__main__':
    main()
