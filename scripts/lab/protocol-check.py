#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Did a changed protocol get a new number, or does it need none? (wex-harness.sh, step static)

    protocol-check.py server OLD_DEF NEW_DEF OLD_HEADER NEW_HEADER    server/protocol.def, include/wine/server_protocol.h
    protocol-check.py link OLD_HEADER NEW_HEADER                      include/wine/wex_session0.h

Prints which way it passed, or what is wrong; exit 0 when it passes, 1 when not, 2 when the files make no sense.

Two branches that each raised the same number merge without a conflict, and an old server would then run with new clients
unnoticed (batches 1262 to 1264), so a changed file needs a higher number. A raised number has a price: after an update the
sessions of the logged on users end. So the number may stay when everything that existed is as it was and the rest is new:
 - server: without comments, the old protocol.def is the beginning of the new one, and the old list of requests the beginning
   of the new list. An older server answers a request that it does not know with STATUS_NOT_IMPLEMENTED.
   One thing may be new in what existed: a last field of a reply in the place of its padding. The size stays, an older
   program ignores the field, and an older server sends 0 there, since every reply starts as zeros. So 0 has to mean "as
   before"; the check names the field, and whoever adds it has to see to that.
 - link: without comments, every old define, structure and declaration is still there, unchanged and in its order, except
   WEX_X_LAST_TYPE, which rises; the only new define that passes is a WEX_X_ call above the old last one and not above the
   new. An older server answers an unknown call with STATUS_NOT_SUPPORTED. Every other new define (a flag, a state, a kind)
   can be a new meaning in a message that exists, which an older side ignores or misreads: it needs a new number. A
   harmless constant raises the number too, or goes into another header.
The callers must take these answers for "not now"; no program can check that.

The comparison is with the batch's BASE. Two branches that both append and have not shipped are safe only because the second
one is compared with the first one merged; the place of a request or call is final once it has shipped.

Not seen, neither here nor by a comparison of the files: a change of what crosses the link but is declared elsewhere, such as
the description of a token; and a new value with a new meaning in a field that exists, unless a comment tells it. A changed
comment is therefore named, and it is for the reader to say whether an older side takes the new value as it should.
"""
import re
import sys


def number(text, name):
    m = re.search(r'^#define\s+%s\s+(\d+)\b' % name, text, re.M)
    if not m:
        print('no %s in the header' % name)
        sys.exit(2)
    return int(m.group(1))


def requests(header):
    m = re.search(r'^enum request\n\{(.*?)\n\};', header, re.M | re.S)
    if not m:
        print('no list of requests in the header')
        sys.exit(2)
    names = re.findall(r'\w+', m.group(1))
    return names[:-1] if names and names[-1] == 'REQ_NB_REQUESTS' else names


def units(text):
    """the header without comments: its preprocessor lines and its declarations, a structure being one of them"""
    text = re.sub(r'/\*.*?\*/', ' ', text, flags=re.S)
    text = re.sub(r'//[^\n]*', ' ', text).replace('\\\n', ' ')
    out, part = [], ''
    for line in text.split('\n'):
        line = ' '.join(line.split())
        if not line:
            continue
        if line.startswith('#') and not part:
            out.append(line)
            continue
        part = (part + ' ' + line).strip()
        if part.count('{') == part.count('}') and part.endswith((';', '}', ')')):
            out.append(part)
            part = ''
    if part:
        out.append(part)
    return out


def define(unit):
    m = re.match(r'#define (\w+)(?: (.*))?$', unit)
    return (m.group(1), m.group(2) or '') if m else (None, None)


def definitions(text):
    """protocol.def's lines without the empty ones, each with its comment: the one beside it and those above it"""
    out, code, comments = [], '', []
    for piece in re.findall(r'/\*.*?\*/|//[^\n]*|\n|[^/\n]+|/', text + '\n', re.S):
        if piece.startswith(('/*', '//')):
            comments.append(' '.join(piece.split()))
        elif piece != '\n':
            code += piece
        elif code.strip():
            out.append((' '.join(code.split()), ' '.join(comments)))
            code, comments = '', []
    return out


def structure(header, name):
    """the fields of a generated structure, or None"""
    m = re.search(r'^struct %s\n\{\n(.*?)^\};' % re.escape(name), header, re.M | re.S)
    return [' '.join(l.split()) for l in m.group(1).split('\n') if l.strip()] if m else None


def fills_the_padding(request, old_header, new_header):
    """the last 4 bytes of the reply were padding, and are the new field now; nothing else is different"""
    old, new = (structure(h, request + '_reply') for h in (old_header, new_header))
    return bool(old and new and len(old) == len(new) and old[:-1] == new[:-1] and re.fullmatch(r'char __pad_\d+\[4\];', old[-1])
                and re.fullmatch(r'(int|unsigned int|obj_handle_t|data_size_t|user_handle_t|mod_handle_t|process_id_t|thread_id_t) \w+;', new[-1]))


def server_added_only(old_def, new_def, old_header, new_header):
    """what is wrong with keeping the number, or None"""
    old, new = definitions(old_def), definitions(new_def)
    i, request, part, filled, notes = 0, '', '', [], []
    for line, comment in new:
        if i == len(old):
            break
        if line == old[i][0]:
            if comment != old[i][1]:
                notes.append((line if line.startswith('@REQ') else '%s, %s' % (request, line), comment))
            i += 1
            m = re.match(r'@REQ\((\w+)\)', line)
            if m:
                request, part = m.group(1), 'request'
            elif line.startswith('@'):
                part = {'@REPLY': 'reply'}.get(line, '')
        elif part == 'reply' and old[i][0] == '@END' and request not in filled and fills_the_padding(request, old_header, new_header):
            filled.append(request)
            print('NOTE the reply of %s has a new last field where padding was: %s An older server sends 0 there: 0 has to mean "as before"'
                  % (request, line))
        else:
            break
    if i < len(old):
        return 'something that existed was changed, moved or removed, or a request was added before the end: ' + old[i][0][:100]
    for where, comment in notes:
        print('NOTE a comment changed: if the field has a new value with a new meaning, look at what an older side does with it: %s %s'
              % (where, comment[:160]))
    old, new = requests(old_header), requests(new_header)
    if new[:len(old)] != old:
        return 'the numbers of existing requests changed (the generated list)'
    return None


def link_added_only(old, new):
    old, new = units(old), units(new)
    last = 'WEX_X_LAST_TYPE'
    values = [next((define(u)[1] for u in units_ if define(u)[0] == last), None) for units_ in (old, new)]
    if not all(v and v.isdigit() for v in values):
        return 'no number for ' + last
    old_last, new_last = map(int, values)
    if new_last < old_last:
        return '%s fell from %d to %d' % (last, old_last, new_last)
    old = [u for u in old if define(u)[0] != last]
    new = [u for u in new if define(u)[0] != last]
    names = {define(u)[0] for u in old} - {None}
    added, i = [], 0
    for unit in new:
        if i < len(old) and unit == old[i]:
            i += 1
        else:
            added.append(unit)
    if i < len(old):
        return 'changed, moved or removed: ' + old[i][:100]
    for unit in added:
        name, value = define(unit)
        if name is None:
            if unit.startswith('#'):
                return 'a new condition or directive: ' + unit[:100]
            continue
        if name in names:
            return 'defined again: ' + unit[:100]
        if not (name.startswith('WEX_X_') and value.isdigit() and old_last < int(value) <= new_last):
            return 'a new define that is no call above the last one (%d): %s' % (old_last, unit[:100])
    return None


def main(args):
    if len(args) == 5 and args[0] == 'server':
        what, name = 'server/protocol.def', 'SERVER_PROTOCOL_VERSION'
        texts = [open(f, encoding='utf-8', newline='').read() for f in args[1:]]
        same, old, new = texts[0] == texts[1], number(texts[2], name), number(texts[3], name)
        wrong = lambda: server_added_only(*texts)
    elif len(args) == 3 and args[0] == 'link':
        what, name = 'include/wine/wex_session0.h', 'WEX_SESSION0_VERSION'
        texts = [open(f, encoding='utf-8', newline='').read() for f in args[1:]]
        same, old, new = texts[0] == texts[1], number(texts[0], name), number(texts[1], name)
        wrong = lambda: link_added_only(*texts)
    else:
        print(__doc__)
        return 2
    if new < old:
        print('%s: %s fell from %d to %d' % (what, name, old, new))
        return 1
    if same:
        print('%s: unchanged, %s %d' % (what, name, new))
        return 0
    if new > old:
        print('%s changed: %s rose from %d to %d' % (what, name, old, new))
        return 0
    why = wrong()
    if why:
        print('%s changed and %s is still %d: %s' % (what, name, new, why))
        return 1
    print('%s: additions only, %s stays %d (servers from before answer "not known")' % (what, name, new))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
