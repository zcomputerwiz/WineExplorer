#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""scripts/lab/protocol-check.py: additions at the end pass with the same number, anything else needs a higher one."""
import pathlib
import subprocess
import sys
import tempfile
import unittest

SCRIPTS = pathlib.Path(__file__).resolve().parent
CHECK = SCRIPTS / 'lab' / 'protocol-check.py'

DEF = '''/* requests */
@REQ(first)
    unsigned int   a;             /* a field */
@REPLY
    obj_handle_t   b;
@END


/* the second one */
@REQ(second)
    int            c;
@END
'''
MORE = '''

/* a new one */
@REQ(third)
    int            d;
@END
'''
LINK = '''/* a comment */
#ifndef __LINK_H
#define __LINK_H
#define WEX_SESSION0_MAGIC    0x30535857  /* "WXS0" */
#define WEX_SESSION0_VERSION  18  /* 17: one;
                                   * 18: two */
struct request
{
    unsigned int magic;
    union                     /* by type */
    {
        unsigned int machine; /* CHANNEL */
        unsigned int saved;
    };
};
#define WEX_SESSION0_CHANNEL  0
#define WEX_X_HELLO            1
#define WEX_X_OPEN            20
#define WEX_X_LAST_TYPE       20  /* checked at compile time */
#define WEX_X_REPLY           0x80000000
struct open_reply
{
    unsigned int       size;
};
#endif
'''
CALL = '#define WEX_X_PROTECT         21  /* the new call */\n'


def header(names, version):
    return 'enum request\n{\n' + ''.join('    REQ_%s,\n' % n for n in names) + \
           '    REQ_NB_REQUESTS\n};\n\n#define SERVER_PROTOCOL_VERSION %d\n' % version


class ProtocolCheck(unittest.TestCase):
    def run_check(self, kind, *texts):
        with tempfile.TemporaryDirectory() as folder:
            files = []
            for i, text in enumerate(texts):
                files.append(pathlib.Path(folder) / str(i))
                files[-1].write_bytes(text.encode())
            r = subprocess.run([sys.executable, str(CHECK), kind, *map(str, files)], capture_output=True, text=True)
        self.assertIn(r.returncode, (0, 1), r.stdout + r.stderr)
        return r.returncode == 0, r.stdout

    def server(self, new_def, names, version, old_version=7):
        return self.run_check('server', DEF, new_def, header(['first', 'second'], old_version), header(names, version))

    def link(self, new):
        return self.run_check('link', LINK, new)

    def change(self, old, new, text=LINK):
        self.assertEqual(text.count(old), 1, old)
        return text.replace(old, new)

    def added(self, text=LINK):
        return self.change('#define WEX_X_LAST_TYPE       20', CALL + '#define WEX_X_LAST_TYPE       21', text)

    # the server's protocol
    def test_server_unchanged(self):
        self.assertTrue(self.server(DEF, ['first', 'second'], 7)[0])

    def test_server_added_at_the_end(self):
        ok, out = self.server(DEF + MORE, ['first', 'second', 'third'], 7)
        self.assertTrue(ok, out)
        self.assertIn('additions only', out)

    def test_server_inserted(self):
        ok, out = self.server(DEF.replace('/* the second one */', MORE + '/* the second one */'), ['first', 'third', 'second'], 7)
        self.assertFalse(ok, out)

    def test_server_field_changed(self):
        for old, new in (('int            c;', 'unsigned int   c;'), ('    int            c;\n', '    int            c;\n    int            x;\n'),
                         ('    obj_handle_t   b;\n', '')):
            for more, names in (('', ['first', 'second']), (MORE, ['first', 'second', 'third'])):
                ok, out = self.server(self.change(old, new, DEF) + more, names, 7)
                self.assertFalse(ok, (old, out))

    def test_server_comments(self):
        ok, out = self.server(self.change('/* a field */', '/* a field: 1 one, 2 the other */', DEF) + MORE, ['first', 'second', 'third'], 7)
        self.assertTrue(ok, out)
        self.assertIn('NOTE a comment changed', out)
        self.assertIn('first, unsigned int a;', out)
        self.assertNotIn('NOTE', self.server(DEF + MORE, ['first', 'second', 'third'], 7)[1])
        # a field that had none gets one; the same words stand elsewhere too
        ok, out = self.server(self.change('    int            c;', '    int            c;    /* a field */', DEF), ['first', 'second'], 7)
        self.assertTrue(ok, out)
        self.assertIn('second, int c;', out)
        two = self.change('    int            c;', '    int            c;    /* a field */', DEF)
        ok, out = self.run_check('server', two, self.change('int            c;    /* a field */', 'int            c;    /* a field, 2 all */', two),
                                 header(['first', 'second'], 7), header(['first', 'second'], 7))
        self.assertTrue(ok, out)
        self.assertIn('second, int c; /* a field, 2 all */', out)
        self.assertNotIn('first, ', out)

    def padded(self, new_def, reply, old_reply='    obj_handle_t   b;\n    char __pad_12[4];\n', more=''):
        """the reply of "first" is 4 bytes, so that padding follows"""
        generated = 'struct first_reply\n{\n    struct reply_header __header;\n%s};\n'
        return self.run_check('server', DEF, new_def, header(['first', 'second'], 7) + generated % old_reply,
                              header(['first', 'second'], 7) + generated % reply + more)

    def test_server_field_in_the_padding(self):
        new = self.change('    obj_handle_t   b;\n', '    obj_handle_t   b;\n    int            x;   /* new */\n', DEF)
        reply = '    obj_handle_t   b;\n    int            x;\n'
        ok, out = self.padded(new, reply)
        self.assertTrue(ok, out)
        self.assertIn('NOTE the reply of first has a new last field', out)
        self.assertNotIn('comment', out)
        ok, out = self.padded(self.change('/* a field */', '/* a field, or 0 */', new), reply)
        self.assertTrue(ok, out)
        self.assertIn('NOTE a comment changed', out)
        # no padding was there; the field is too large; it is not the last one; something else changed as well; two fields
        self.assertFalse(self.padded(new, reply, '    obj_handle_t   b;\n')[0])
        self.assertFalse(self.padded(new.replace('int            x', 'mem_size_t     x'), reply.replace('int            x', 'mem_size_t     x'))[0])
        self.assertFalse(self.padded(self.change('    obj_handle_t   b;\n', '    int            x;\n    obj_handle_t   b;\n', DEF),
                                     '    int            x;\n    obj_handle_t   b;\n')[0])
        self.assertFalse(self.padded(new.replace('obj_handle_t   b', 'unsigned int   b'), reply.replace('obj_handle_t   b', 'unsigned int   b'))[0])
        self.assertFalse(self.padded(new.replace('@END', '    int            y;\n@END', 1), reply + '    int            y;\n')[0])
        # a field of a request is none of a reply: an older server would not see what the program asks for
        self.assertFalse(self.padded(self.change('    int            c;\n', '    int            c;\n    int            x;\n', DEF), reply)[0])

    def test_server_generated_list(self):
        """protocol.def looks right, the generated header is of something else"""
        self.assertFalse(self.server(DEF + MORE, ['first', 'third', 'second'], 7)[0])

    def test_server_number(self):
        changed = self.change('int            c;', 'unsigned int   c;', DEF)
        ok, out = self.server(changed, ['first', 'second'], 8)
        self.assertTrue(ok, out)
        self.assertIn('rose from 7 to 8', out)
        self.assertFalse(self.server(changed, ['first', 'second'], 6)[0])
        self.assertFalse(self.server(DEF, ['first', 'second'], 6)[0])

    # the link
    def test_link_unchanged_and_comments(self):
        self.assertTrue(self.link(LINK)[0])
        ok, out = self.link(self.change('* 18: two */', '* 18: two, said better;\n * and more */'))
        self.assertTrue(ok, out)

    def test_link_new_call(self):
        ok, out = self.link(self.change('#endif', 'struct protect_req\n{\n    int scope;\n};\n#endif', self.added()))
        self.assertTrue(ok, out)
        self.assertIn('additions only', out)

    def test_link_inserted(self):
        # a call in the middle; a number that is taken; one that the last type does not cover
        self.assertFalse(self.link(self.change('#define WEX_X_OPEN            20', CALL.replace('21', '20') + '#define WEX_X_OPEN            21',
                                               self.change('LAST_TYPE       20', 'LAST_TYPE       21')))[0])
        self.assertFalse(self.link(self.change('PROTECT         21', 'PROTECT          5', self.added()))[0])
        self.assertFalse(self.link(self.change('#define WEX_X_LAST_TYPE', CALL + '#define WEX_X_LAST_TYPE'))[0])

    def test_link_field_changed(self):
        for old, new in (('    unsigned int       size;', '    unsigned int       size;\n    unsigned int       more;'),
                         ('        unsigned int saved;', '        unsigned int saved;\n        unsigned int other;'),
                         ('    unsigned int magic;', '    unsigned short magic;'), ('    unsigned int       size;\n', '')):
            self.assertFalse(self.link(self.change(old, new))[0], old)
            self.assertFalse(self.link(self.change(old, new, self.added()))[0], old)

    def test_link_other_defines(self):
        self.assertFalse(self.link(self.change('#define WEX_SESSION0_CHANNEL  0', '#define WEX_SESSION0_CHANNEL  1'))[0])
        self.assertFalse(self.link(self.change('#define WEX_SESSION0_CHANNEL  0\n', ''))[0])
        self.assertFalse(self.link(self.change('#define WEX_X_HELLO', '#define WEX_SESSION0_NEW      1\n#define WEX_X_HELLO'))[0])
        self.assertFalse(self.link(self.change('LAST_TYPE       20', 'LAST_TYPE       19'))[0])

    def test_link_new_meaning(self):
        """a flag, a state or a kind for a message that exists, alone and beside a new call"""
        for text in ('#define WEX_LAUNCH_NEW         0x0004\n', '#define WEX_USER_HIVE_NEW      7\n', '#define WEX_PCALL_NEW 9\n',
                     '#define WEX_X_KIND_NEW         3\n', '#define WEX_X_FLAG_NEW         0x15\n', '#define SOMETHING\n'):
            for before in (LINK, self.added()):
                ok, out = self.link(self.change('#define WEX_X_HELLO', text + '#define WEX_X_HELLO', before))
                self.assertFalse(ok, (text, out))

    def test_link_number(self):
        changed = self.change('    unsigned int magic;', '    unsigned short magic;')
        self.assertTrue(self.link(self.change('VERSION  18', 'VERSION  19', changed))[0])
        self.assertFalse(self.link(self.change('VERSION  18', 'VERSION  17'))[0])

    def test_the_harness_uses_it(self):
        harness = (SCRIPTS / 'lab' / 'wex-harness.sh').read_text(encoding='utf-8')
        self.assertIn('scripts/lab/protocol-check.py', harness)
        self.assertIn('test_protocol_check', harness)


if __name__ == '__main__':
    unittest.main()
