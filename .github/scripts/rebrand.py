#!/usr/bin/env python3
"""Windows 版と Linux 版の画面に出る名前を、shunti IME から SPlus IME に書き換える。

  python3 rebrand.py <ソースのフォルダ>

公開するときに prepare_release.py が使う。元のソースの文言はそのままにしておくので、上流の更新とコンフリクトせず、上流で増えた文言の名前も変わる。
Android 版の名前は、ソースに直接書いてある。

次のものは変えない。変えると、前のバージョンの設定・学習を引き継げなかったり、更新できなかったりする:
  設定と学習の置き場所 (%APPDATA%\\shunti IME)、入れる先 (Program Files\\shunti IME)、レジストリの鍵、DLL・exe・zip のファイル名、
  Linux の置き場所 (~/.local/share/shunti-ime)、Fcitx5 の中の名前 (shunti)、パッケージの名前 (fcitx5-shunti)
「フォーク元の shunti IME」と書いた所も変えない。
"""
import glob
import os
import re
import sys

OLD, NEW = 'shunti IME', 'SPlus IME'
WIN = 'desktop/windows/'
LINUX = 'desktop/linux/'
NAME = re.compile(r'(?<!\\)(?<!フォーク元の )' + OLD)   # \ の後ろは置き場所
LITERAL = re.compile(r'"(?:[^"\\\n]|\\.)*"')
KEEP_PS = ('$Dest = ', '$RunName = ', '$OldShortcut = ')   # install.ps1 の、変えない行


def code(s):
    """C++ と .rc: 文字列の中だけ。/ L"shunti IME" はフォルダの名前なので変えない"""
    out = []
    for l in s.split('\n'):
        if not l.lstrip().startswith(('//', '#include')):
            l = LITERAL.sub(lambda m: m[0] if re.search(r'/ L?$', l[:m.start()]) else NAME.sub(NEW, m[0]), l)
            l = l.replace('L"shunti-IME-settings-%', 'L"SPlus-IME-settings-%').replace('L"shunti-IME-%', 'L"SPlus-IME-%')   # 設定を書き出すときの名前
        out.append(l)
    return '\n'.join(out)


def script(s):
    s, n = re.subn(rf"(?m)^(\$Shortcut = .*\\){OLD}(?= の設定\.lnk')", lambda m: m[1] + NEW, s)   # スタートメニューの名前
    if n != 1:
        sys.exit(f'{WIN}install.ps1: スタートメニューのショートカットの行が見つからない')
    return '\n'.join(l if l.startswith(KEEP_PS) else NAME.sub(NEW, l) for l in s.split('\n'))


def text(s):
    return NAME.sub(NEW, s)


def license_head(s):
    return s.replace(OLD + ' (Windows 版)', f'{NEW} (Windows 版)\nフォーク元の {OLD} (shuntilettuce) に機能を足した、AndroPlus の非公式のソフトです。', 1)


def rebrand(work):
    """書き換えたファイルの一覧を返す"""
    root = os.path.join(work, WIN)
    rules = {p: code for ext in ('cpp', 'h', 'rc') for p in glob.glob(os.path.join(root, '*.' + ext))}
    rules[os.path.join(work, 'desktop/core/store.cpp')] = code
    rules[os.path.join(root, 'install.ps1')] = script
    rules[os.path.join(root, 'LICENSE.txt')] = license_head
    for n in ('strings.json', 'README.txt'):
        rules[os.path.join(root, n)] = text
    linux = os.path.join(work, LINUX)
    rules.update({p: code for ext in ('cpp', 'h') for p in glob.glob(os.path.join(linux, 'src', '*.' + ext))})
    for n in ('shunti.conf', 'shunti-addon.conf.in', 'shunti-ime-dict.desktop', 'CMakeLists.txt', 'README.md'):
        rules[os.path.join(linux, n)] = text
    done = []
    for path, rule in sorted(rules.items()):
        with open(path, encoding='utf-8', newline='') as f:
            s = f.read()
        t = rule(s)
        if t != s:
            with open(path, 'w', encoding='utf-8', newline='') as f:
                f.write(t)
            done.append(os.path.relpath(path, work).replace(os.sep, '/'))
    # 名前の元になる所が変わっていなければ、上流の書き方が変わっている
    for n in [WIN + f for f in ('globals.h', 'strings.json', 'install.ps1', 'shunti_ime.rc', 'LICENSE.txt')] + [LINUX + f for f in ('shunti.conf', 'src/dict_app.cpp', 'README.md')]:
        if n not in done:
            sys.exit(f'{n}: 書き換える名前 ({OLD}) が見つからない')
    return done


if __name__ == '__main__':
    print('\n'.join(rebrand(sys.argv[1])))
