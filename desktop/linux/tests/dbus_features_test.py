"""
Linux 版の設定・ショートカットキー・辞書の同期・位置・クリップボード・バックアップの試験。dbus_test.py と同じく、画面を通さずにキーを送る。

  dbus-run-session -- python3 desktop/linux/tests/dbus_features_test.py [組の名前…]

組は options・keys・sync・near・clip・backup。名前を付けなければ全部。別々の dbus-run-session なら、同時に動かせる。
clip だけは X の画面と xclip が要る (無ければ飛ばす): xvfb-run -a dbus-run-session -- python3 … clip
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

import dbus
import dbus.service

import fcitx_case
from fcitx_case import ALT, CTRL, SHIFT, Fcitx, expect


def test_options():
    f = Fcitx('[MoreSettings]\nHalfSymbols=!?\nDateTop=1月7日(木)\nLiveShort=3 字までかなのまま\nOftenSentences=True\nProofRanuki=True\n'
              'NearPlaces=True\nNearFrom=横浜駅\n')
    f.press('koukai ')
    expect('意味: 候補の下に出る', ': ' in f.ui.get('down', ''), True)
    f.clear()
    f.press('!')
    expect('半角で入れる記号', f.pre, '!')
    f.clear()
    f.press('12/25 ')
    f.press(' ')
    expect('日付の先頭の形', re.sub('[日月火水木金土]\\)', '?)', next((c for c in f.cands if re.search('[0-9]月', c)), '')), '12月25日(?)')
    f.clear()
    f.press('mirerunode ')
    f.press(' ')
    expect('ら抜きの直しを出す', '見られるので' in f.cands, True)
    f.clear()
    f.press('yokoha')
    expect('手で決めた場所の近くの駅', f.ui.get('near'), ['横浜駅'])
    f.clear()
    for _ in range(3):
        f.press('shiryouwookurimasu \n')
    f.clear()
    f.press('shiryou')
    expect('何度も打つ文', '資料を送ります' in f.cands, True)
    f.clear()
    # 間違っていそうな文節から: オフなら先頭の文節の候補が出る
    f.press('kyouhaiitenkidesune  ')
    first = f.cands[:]
    f.clear()
    f.ctl.SetConfig('fcitx://config/addon/shunti/more', dbus.Dictionary({'DoubtfulFirst': 'False', 'NearPlaces': 'False', 'TypoLevel': '直さない'}, signature='sv'))
    f.press('kyouhaiitenkidesune  ')
    expect('くわしい設定の画面から変えた値が効く', f.cands != first and f.cands != [], True)
    saved = open(f.conf_file, encoding='utf-8').read()
    expect('設定のファイルに残る', 'DoubtfulFirst=False' in saved and 'HalfSymbols=!?' in saved, True)
    f.clear()
    f.press('yokoha')
    expect('オフにすると近くの駅を出さない', (f.pre != '', f.ui.get('near')), (True, []))
    f.clear()
    f.ctl.SetConfig('fcitx://config/addon/shunti/more', dbus.Dictionary({'LiveShort': '短くても変換する'}, signature='sv'))
    f.close()
    f = Fcitx('LiveDisplay=True\n[MoreSettings]\nLiveShort=3 字までかなのまま\n')
    f.press('neko')
    expect('短い言葉はかなのまま', f.pre, 'ねこ')
    f.close()


def test_keys():
    f = Fcitx()
    f.press('arigatou')
    f.press('i', CTRL)
    expect('Ctrl+I でカタカナ', f.pre, 'アリガトウ')
    f.press('m', CTRL)
    expect('Ctrl+M で確定', ''.join(f.commits), 'アリガトウ')
    f.clear()
    f.press('u', CTRL)
    expect('打っていないときは受け持たない', (f.pre, f.commits), ('', []))
    f.press('kyouhaiitenkidesune ')
    whole = f.pre
    f.press('n', CTRL)
    expect('Ctrl+N で部分確定', len(f.commits) == 1 and 0 < len(f.commits[0]) < len(whole) and f.commits[0] + f.pre == whole, True)
    f.clear()

    f.press('kaigi \n')
    got = ''.join(f.commits)
    f.surrounding('明日の' + got)
    f.press(['bs'], CTRL)
    expect('確定の取り消し: 消して変換中に戻す', (f.deleted, f.pre != ''), ([(-len(got), len(got))], True))
    f.commits.clear()
    f.press(['esc'])
    f.press(['esc'])
    f.clear()
    f.caps()
    f.press('kaigi \n')
    f.surrounding('ほかの文')
    f.press(['bs'], CTRL)
    expect('左の文が違えば取り消さない', (f.deleted, f.pre), ([], ''))
    f.clear()

    f.surrounding('あいう konnichiha', 14, 4)
    f.ctl.SetConfig('fcitx://config/addon/shunti/keys', dbus.Dictionary({'RomajiReconvert': dbus.Dictionary({'0': 'Control+Alt+R'}, signature='sv'),
                                                                        'SpaceHalf': dbus.Dictionary({'0': 'Control+Alt+H'}, signature='sv'),
                                                                        'ClearAll': dbus.Dictionary({'0': 'Control+Alt+X'}, signature='sv')}, signature='sv'))
    f.press('r', CTRL | ALT)
    expect('変えたキーで、選んだローマ字を日本語に', f.pre, 'こんにちは')
    f.clear()
    f.caps()
    f.press('h', CTRL | ALT)
    expect('半角のスペース', f.commits, [' '])
    f.clear()
    f.press('kyouhaiitenki ')
    f.press('x', CTRL | ALT)
    expect('入力を全部消す', (f.pre, f.commits), ('', []))
    f.press(['F10'], CTRL | SHIFT)
    expect('学習を一時的にオフ', ('PrivateMode=True' in open(f.conf_file, encoding='utf-8').read(), '学習' in f.ui.get('up', '')), (True, True))
    f.pump(2.3)
    expect('知らせは消える', f.ui.get('up', ''), '')
    desc = str(f.ctl.GetConfig('fcitx://config/addon/shunti')[1])
    expect('別の画面の項目は、初めの画面に並べない', ('OpenKeys' in desc, 'NearFrom' in desc, 'KeySettings' in desc), (True, False, False))
    f.close()


def test_sync():
    folder = tempfile.mkdtemp(prefix='shunti-drive-')
    shared = os.path.join(folder, 'sync.json')
    conf = json.dumps({'file': shared, 'auto_words': False})
    a = Fcitx(files={'userdict.json': '[{"r":"ぞりちゃん","w":"ゾリ茶ん","p":"person","g":""}]', 'dict_sync.json': conf})
    a.press('a')
    a.clear()
    # 同期ファイルはまだ無い: 自動では作らず、無いことだけを残す
    status = lambda f: json.load(open(os.path.join(f.user, 'dict_sync_status.json'))) if os.path.exists(os.path.join(f.user, 'dict_sync_status.json')) else {}
    expect('同期ファイルが無いことを残す', a.wait_for(lambda: status(a).get('code') == 2, 8), True)
    a.stop()
    open(shared, 'w').close()   # 空のファイルは、新しい同期ファイルとして使う
    a.start(fcitx_case.DISABLE)
    a.press('a')
    a.clear()
    expect('辞書の語が同期ファイルに入る', a.wait_for(lambda: 'ゾリ茶ん' in open(shared, encoding='utf-8').read(), 15), True)
    a.close()
    b = Fcitx(files={'dict_sync.json': conf})
    b.press('a')
    b.clear()
    words = lambda: open(os.path.join(b.user, 'userdict.json'), encoding='utf-8').read() if os.path.exists(os.path.join(b.user, 'userdict.json')) else ''
    expect('もう 1 台の辞書に入る', b.wait_for(lambda: 'ゾリ茶ん' in words(), 15), True)
    b.press('zorichannhakawaii ')
    expect('同期した語で変換する', 'ゾリ茶ん' in ''.join(b.commits) + b.pre, True)
    b.close()
    shutil.rmtree(folder, ignore_errors=True)


GEO = 'org.freedesktop.GeoClue2'
PROPS = 'org.freedesktop.DBus.Properties'


class Manager(dbus.service.Object):
    @dbus.service.method(GEO + '.Manager', out_signature='o')
    def GetClient(self):
        return dbus.ObjectPath('/org/freedesktop/GeoClue2/Client/1')


class Location(dbus.service.Object):
    @dbus.service.method(PROPS, in_signature='ss', out_signature='v')
    def Get(self, iface, name):
        return {'Latitude': 35.466, 'Longitude': 139.622}[name]   # 横浜駅


class Client(dbus.service.Object):
    log = []

    @dbus.service.method(PROPS, in_signature='ssv')
    def Set(self, iface, name, value):
        self.log.append((str(name), str(value)))

    @dbus.service.method(GEO + '.Client')
    def Start(self):
        self.log.append('start')
        self.LocationUpdated('/', '/org/freedesktop/GeoClue2/Client/1/Location/0')

    @dbus.service.method(GEO + '.Client')
    def Stop(self):
        self.log.append('stop')

    @dbus.service.signal(GEO + '.Client', signature='oo')
    def LocationUpdated(self, old, new):
        pass


def test_near():
    """位置情報の仕組み (GeoClue) の代わりを、この中で動かす"""
    bus = dbus.SessionBus()
    name = dbus.service.BusName(GEO, bus)
    Manager(name, '/org/freedesktop/GeoClue2/Manager')
    Client(name, '/org/freedesktop/GeoClue2/Client/1')
    Location(name, '/org/freedesktop/GeoClue2/Client/1/Location/0')
    env = {'DBUS_SYSTEM_BUS_ADDRESS': os.environ['DBUS_SESSION_BUS_ADDRESS']}
    f = Fcitx(env=env)
    f.press('yokoha')
    expect('初めはオフで、場所を調べない', (Client.log, f.ui.get('near')), ([], []))
    f.clear()
    f.ctl.SetConfig('fcitx://config/addon/shunti/more', dbus.Dictionary({'NearPlaces': 'True'}, signature='sv'))
    f.press('a')
    expect('打つと場所を調べ、分かったら止める', f.wait_for(lambda: 'stop' in Client.log, 5), True)
    expect('おおまかな場所だけを頼む', ('RequestedAccuracyLevel', '5') in Client.log and ('DesktopId', 'shunti-ime-dict') in Client.log, True)
    f.clear()
    f.press('yokoha')
    expect('調べた場所の近くの駅', f.ui.get('near'), ['横浜駅'])
    f.clear()
    expect('続けて打っても、調べ直さない', Client.log.count('start'), 1)
    found = [n for n in os.listdir(f.user) if b'35.4' in open(os.path.join(f.user, n), 'rb').read()]
    expect('場所をファイルに残さない', found, [])
    f.close()


def test_clip():
    if not os.environ.get('DISPLAY') or not shutil.which('xclip'):
        print('skip clip (X の画面と xclip が要る)')
        return
    f = Fcitx('ClipRewrite=True\n', disable='wayland,waylandim,xim,ibusfrontend,fcitx4frontend,classicui,kimpanel')
    f.press('a')
    f.clear()

    def copy(text):
        subprocess.run(['xclip', '-selection', 'clipboard'], input=text.encode(), check=True)

    def paste():
        return subprocess.run(['xclip', '-selection', 'clipboard', '-o'], capture_output=True).stdout.decode()

    copy('https://example.com/page?id=3&utm_source=x&fbclid=abc')
    want = 'https://example.com/page?id=3'
    f.wait_for(lambda: paste() == want, 6)
    expect('コピーした URL の追跡用の部分を消す', paste(), want)
    f.press('v', CTRL | ALT)
    f.press('1')
    expect('履歴には書き換えた後の文だけが残る', (f.commits, 'utm_' in open(os.path.join(f.user, 'clips.json')).read()), ([want], False))
    f.clear()
    copy('ふつうの文')
    f.pump(2.5)
    expect('ふつうの文は変えない', paste(), 'ふつうの文')
    f.ctl.SetConfig('fcitx://config/addon/shunti', dbus.Dictionary({'ClipRewrite': 'False'}, signature='sv'))
    copy('https://example.com/?utm_source=x')
    f.pump(2.5)
    expect('オフなら変えない', paste(), 'https://example.com/?utm_source=x')
    f.close()


def test_fields():
    """分野別の追加辞書: 初めは VTuber だけオフ。設定の画面から変えると、次の変換から効く"""
    f = Fcitx()
    def cands(keys):
        f.clear()
        f.press(keys + ' ')
        f.press(' ')
        return f.cands[:]
    expect('医学の語が出る', '体性感覚野' in cands('taiseikankakuya'), True)
    expect('有名人の名前が出る', '園田勇' in cands('sonodaisamu'), True)
    expect('VTuber は初めは出ない', '木天蓼りんじ' in cands('matatabirinji'), False)
    f.clear()
    f.ctl.SetConfig('fcitx://config/addon/shunti/fields', dbus.Dictionary({'field_med': 'False', 'field_vtuber': 'True'}, signature='sv'))
    expect('VTuber をオンにすると出る', '木天蓼りんじ' in cands('matatabirinji'), True)
    expect('医学をオフにすると消える', '体性感覚野' in cands('taiseikankakuya'), False)
    f.clear()
    saved = open(f.conf_file, encoding='utf-8').read()
    expect('設定のファイルに残る', 'field_med=False' in saved and 'field_vtuber=True' in saved and 'field_hist=True' in saved, True)
    f.close()


def test_backup():
    f = Fcitx('PageSize=7\n[MoreSettings]\nHalfSymbols=!?\n[KeySettings/UndoCommit]\n0=Control+Alt+U\n',
              files={'userdict.json': '[{"r":"ぞりちゃん","w":"ゾリ茶ん","p":"person","g":""}]'})
    out = os.path.join(f.data, 'backup.json')
    tool = lambda *a: subprocess.run(['shunti-ime-dict', *a], env=f.env).returncode
    expect('書き出す', tool('--export', out), 0)
    files = json.load(open(out, encoding='utf-8'))['files']
    expect('設定と辞書が入る', 'PageSize=7' in files.get('shunti.conf', '') and 'ゾリ茶ん' in files.get('userdict.json', ''), True)
    expect('途中で写した設定を残さない', os.path.exists(os.path.join(f.user, 'shunti.conf')), False)
    f.ctl.SetConfig('fcitx://config/addon/shunti', dbus.Dictionary({'PageSize': '5'}, signature='sv'))
    os.remove(os.path.join(f.user, 'userdict.json'))
    expect('読み込む', tool('--import', out), 0)
    f.pump(0.5)
    now = f.ctl.GetConfig('fcitx://config/addon/shunti')[0]
    expect('動いている Fcitx5 の設定も戻る', str(now['PageSize']), '7')
    f.press('zorichann ')
    expect('辞書も戻る', 'ゾリ茶ん' in f.pre, True)
    f.clear()
    with open(out, 'w', encoding='utf-8') as o:
        o.write('{"shunti_backup": 1, "parts": ["dict"], "files": {"userdict.json": "[]"}}')
    expect('Windows 版などの、設定の無いファイルも読む', tool('--import', out), 0)
    expect('入っていない設定はそのまま', 'PageSize=7' in open(f.conf_file, encoding='utf-8').read(), True)
    with open(out, 'w', encoding='utf-8') as o:
        o.write('{"a": 1}')
    expect('違うファイルは読まない', tool('--import', out), 1)
    f.close()


if __name__ == '__main__':
    groups = {'options': test_options, 'keys': test_keys, 'sync': test_sync, 'near': test_near, 'clip': test_clip, 'backup': test_backup, 'fields': test_fields}
    for n in sys.argv[1:] or groups:
        groups[n]()
    sys.exit(fcitx_case.finish())
