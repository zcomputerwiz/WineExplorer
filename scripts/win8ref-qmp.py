#!/usr/bin/env python3
# win8ref-qmp.py: drive a QEMU guest through its QMP unix socket with the Python standard library only.
# Used for the Windows 8 reference VM (docs/WIN8_REFERENCE_VM.md). Copyright (C) the WineExplorer authors.
# License: GPL-2.0-or-later.
#
#   win8ref-qmp.py SOCK status | shot FILE.ppm | key KEY[+KEY...] | type TEXT | click X Y [W H] | dblclick X Y [W H]
#                  | attach-iso FILE ID | attach-disk FILE ID | detach ID | powerdown | reset | quit
import json, socket, sys, time

SHIFTED = {'!': '1', '@': '2', '#': '3', '$': '4', '%': '5', '^': '6', '&': '7', '*': '8', '(': '9', ')': '0',
           '_': 'minus', '+': 'equal', '{': 'bracket_left', '}': 'bracket_right', '|': 'backslash', ':': 'semicolon',
           '"': 'apostrophe', '<': 'comma', '>': 'dot', '?': 'slash', '~': 'grave_accent'}
PLAIN = {' ': 'spc', '-': 'minus', '=': 'equal', '[': 'bracket_left', ']': 'bracket_right', '\\': 'backslash',
         ';': 'semicolon', "'": 'apostrophe', ',': 'comma', '.': 'dot', '/': 'slash', '`': 'grave_accent',
         '\n': 'ret', '\t': 'tab'}


class Qmp:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX)
        self.s.connect(path)
        self.f = self.s.makefile('rw')
        self.f.readline()                      # greeting
        self.cmd('qmp_capabilities')

    def cmd(self, name, **args):
        msg = {'execute': name}
        if args:
            msg['arguments'] = args
        self.f.write(json.dumps(msg) + '\n')
        self.f.flush()
        while True:
            line = self.f.readline()
            if not line:
                raise SystemExit('QMP socket closed')
            r = json.loads(line)
            if 'event' in r:
                continue
            if 'error' in r:
                raise SystemExit('QMP error: %s' % r['error'].get('desc', r['error']))
            return r.get('return')

    def keys(self, names):
        self.cmd('send-key', keys=[{'type': 'qcode', 'data': n} for n in names], **{'hold-time': 100})
        time.sleep(0.15)

    def type_text(self, text):
        for ch in text:
            if ch.isupper():
                self.keys(['shift', ch.lower()])
            elif ch in SHIFTED:
                self.keys(['shift', SHIFTED[ch]])
            elif ch in PLAIN:
                self.keys([PLAIN[ch]])
            else:
                self.keys([ch])

    def click(self, x, y, w, h, double=False):
        ax, ay = int(x * 32767 / w), int(y * 32767 / h)
        move = [{'type': 'abs', 'data': {'axis': 'x', 'value': ax}}, {'type': 'abs', 'data': {'axis': 'y', 'value': ay}}]
        self.cmd('input-send-event', events=move)
        for _ in range(2 if double else 1):
            self.cmd('input-send-event', events=[{'type': 'btn', 'data': {'down': True, 'button': 'left'}}])
            self.cmd('input-send-event', events=[{'type': 'btn', 'data': {'down': False, 'button': 'left'}}])
            time.sleep(0.08)

    def attach(self, path, ident, readonly, fmt):
        self.cmd('blockdev-add', **{'node-name': ident + '-f', 'driver': 'file', 'filename': path, 'read-only': readonly})
        self.cmd('blockdev-add', **{'node-name': ident, 'driver': fmt, 'file': ident + '-f', 'read-only': readonly})
        self.cmd('device_add', driver='usb-storage', id=ident + '-dev', drive=ident, removable=True)

    def detach(self, ident):
        self.cmd('device_del', id=ident + '-dev')
        time.sleep(1)
        self.cmd('blockdev-del', **{'node-name': ident})
        self.cmd('blockdev-del', **{'node-name': ident + '-f'})


def main(a):
    if len(a) < 3:
        raise SystemExit(__doc__ if __doc__ else 'usage: see header')
    q, c = Qmp(a[1]), a[2]
    if c == 'status':       print(q.cmd('query-status'))
    elif c == 'shot':       q.cmd('screendump', filename=a[3])
    elif c == 'key':        q.keys(a[3].split('+'))
    elif c == 'type':       q.type_text(a[3])
    elif c in ('click', 'dblclick'):
        w, h = (int(a[5]), int(a[6])) if len(a) > 6 else (1024, 768)
        q.click(int(a[3]), int(a[4]), w, h, c == 'dblclick')
    elif c == 'attach-iso':  q.attach(a[3], a[4], True, 'raw')
    elif c == 'attach-disk': q.attach(a[3], a[4], False, 'raw')
    elif c == 'detach':     q.detach(a[3])
    elif c == 'powerdown':  q.cmd('system_powerdown')
    elif c == 'reset':      q.cmd('system_reset')
    elif c == 'quit':       q.cmd('quit')
    else: raise SystemExit('unknown command ' + c)


if __name__ == '__main__':
    main(sys.argv)
