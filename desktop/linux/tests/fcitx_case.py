"""Linux 版の試験で使う部品: 使い捨ての設定と学習で fcitx5 を起動し、DBus の入力欄にキーを送る (dbus-run-session の中で使う)"""
import os
import shutil
import subprocess
import tempfile
import time

import dbus
import dbus.mainloop.glib
from gi.repository import GLib

dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)

PREEDIT, FORMATTED, SURROUNDING, CLIENT_PANEL = 1 << 1, 1 << 4, 1 << 6, 1 << 39
SHIFT, CTRL, ALT = 1, 1 << 2, 1 << 3
SYM = {' ': 0x20, '\n': 0xFF0D, 'down': 0xFF54, 'up': 0xFF52, 'left': 0xFF51, 'right': 0xFF53, 'esc': 0xFF1B, 'bs': 0xFF08,
       'pgdn': 0xFF56, 'henkan': 0xFF23, 'tab': 0xFF09, 'F7': 0xFFC4, 'F10': 0xFFC7}
PROFILE = ('[Groups/0]\nName=Default\nDefault Layout=us\nDefaultIM=shunti\n\n'
           '[Groups/0/Items/0]\nName=keyboard-us\nLayout=\n\n[Groups/0/Items/1]\nName=shunti\nLayout=\n\n'
           '[GroupOrder]\n0=Default\n')
DISABLE = 'wayland,waylandim,xcb,xim,ibusfrontend,fcitx4frontend,clipboard'


def make_profile(conf):
    """fcitx5 の設定のフォルダに、shunti IME を入れた一覧を置く (無いと shunti IME に切り替わらない)"""
    os.makedirs(os.path.join(conf, 'fcitx5', 'conf'), exist_ok=True)
    with open(os.path.join(conf, 'fcitx5', 'profile'), 'w', encoding='utf-8') as f:
        f.write(PROFILE)


class Fcitx:
    def __init__(self, conf='', files=None, disable=DISABLE, env=None):
        self.data = tempfile.mkdtemp(prefix='shunti-test-')
        self.conf = tempfile.mkdtemp(prefix='shunti-conf-')
        self.user = os.path.join(self.data, 'shunti-ime')
        os.makedirs(self.user)
        make_profile(self.conf)
        self.conf_file = os.path.join(self.conf, 'fcitx5', 'conf', 'shunti.conf')
        with open(self.conf_file, 'w', encoding='utf-8') as f:
            f.write(conf)
        for name, text in (files or {}).items():
            with open(os.path.join(self.user, name), 'w', encoding='utf-8') as f:
                f.write(text)
        self.env = dict(os.environ, XDG_DATA_HOME=self.data, XDG_CONFIG_HOME=self.conf, **(env or {}))
        self.bus = dbus.SessionBus()
        self.commits, self.deleted, self.ui = [], [], {}
        self.start(disable)

    def start(self, disable):
        self.proc = subprocess.Popen(['fcitx5', '--replace', '--disable=' + disable], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=self.env)
        for _ in range(80):
            if self.bus.name_has_owner('org.fcitx.Fcitx5'):
                break
            time.sleep(0.25)
        time.sleep(1)
        im = dbus.Interface(self.bus.get_object('org.fcitx.Fcitx5', '/org/freedesktop/portal/inputmethod'), 'org.fcitx.Fcitx.InputMethod1')
        path, _ = im.CreateInputContext([('program', 'shunti-test')])
        name = 'org.fcitx.Fcitx.InputContext1'
        self.ic = dbus.Interface(self.bus.get_object('org.fcitx.Fcitx5', path), name)
        self.ctl = dbus.Interface(self.bus.get_object('org.fcitx.Fcitx5', '/controller'), 'org.fcitx.Fcitx.Controller1')
        on = lambda f, sig: self.bus.add_signal_receiver(f, sig, name, path=path)
        on(lambda s: self.commits.append(str(s)), 'CommitString')
        on(lambda p, c: self.ui.update(pre=''.join(str(t) for t, _ in p)), 'UpdateFormattedPreedit')
        on(lambda o, n: self.deleted.append((int(o), int(n))), 'DeleteSurroundingText')
        on(self.on_ui, 'UpdateClientSideUI')
        self.caps()
        self.ic.FocusIn()
        self.ctl.SetCurrentIM('shunti')
        self.pump(1)

    def on_ui(self, pre, cur, up, down, cands, index, *_):
        self.ui['near'] = [str(c).split('  ')[0] for _, c in cands if str(c).endswith('  近く')]
        self.ui.update(cands=[str(c).split('  ')[0] for _, c in cands], index=int(index),   # 候補の後ろの「全角」などの表示は除く
                       up=''.join(str(a) for a, _ in up), down=''.join(str(a) for a, _ in down))

    def caps(self, more=0):
        self.ic.SetCapability(dbus.UInt64(PREEDIT | FORMATTED | CLIENT_PANEL | more))

    def pump(self, sec=0.3):
        end = time.time() + sec
        while time.time() < end:
            GLib.MainContext.default().iteration(False)
            time.sleep(0.004)

    def press(self, keys, state=0, wait=0.45):
        for k in keys:
            self.ic.ProcessKeyEvent(dbus.UInt32(SYM.get(k) or ord(k)), dbus.UInt32(0), dbus.UInt32(state), False, dbus.UInt32(0))
            self.pump(0.04)
        self.pump(wait)

    def clear(self):
        """打ちかけを捨てて、受け取った物の控えを空にする"""
        self.press(['esc'] * 3, wait=0.2)
        self.commits.clear()
        self.deleted.clear()
        self.ui.clear()

    def surrounding(self, text, cursor=None, anchor=None):
        self.caps(SURROUNDING)
        cursor = len(text) if cursor is None else cursor
        self.ic.SetSurroundingText(text, dbus.UInt32(cursor), dbus.UInt32(cursor if anchor is None else anchor))
        self.pump(0.2)

    @property
    def pre(self):
        return self.ui.get('pre', '')

    @property
    def cands(self):
        return self.ui.get('cands', [])

    def wait_for(self, f, sec):
        end = time.time() + sec
        while time.time() < end and not f():
            self.pump(0.2)
        return f()

    def stop(self):
        self.proc.terminate()
        self.proc.wait()

    def close(self):
        self.stop()
        shutil.rmtree(self.data, ignore_errors=True)
        shutil.rmtree(self.conf, ignore_errors=True)


failures = 0


def expect(name, got, want=True):
    global failures
    if got == want:
        print(f'ok   {name}' + ('' if want is True else f': {got}'), flush=True)
    else:
        print(f'FAIL {name}: got [{got}] want [{want}]', flush=True)
        failures += 1


def finish():
    print('\n%d FAILED' % failures if failures else '\nall ok')
    return 1 if failures else 0
