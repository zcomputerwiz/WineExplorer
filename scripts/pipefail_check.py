#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Refuses "COMMAND | grep -q PATTERN" and the like where a shell script has pipefail and looks at the status.

grep -q ends at the first match. When COMMAND still has something to write then, it is ended by SIGPIPE (141), and with pipefail
the pipeline has failed although the line was there: "cmd | grep -q x || fail" fails now and then, and "! cmd | grep -q x || fail"
passes although x did appear. The same goes for every reader that stops early: grep -m, head, sed with q, awk with exit,
read, and a loop with break.

Write instead:  grep -q x <<<"$text"            where the text is at hand (an empty variable is one empty line there)
                cmd | grep x >/dev/null         reads to the end; so does  cmd | sed -n 1p  and  cmd | awk 'NR == 1'

A place that cannot go wrong stays with a reason, on one of its lines or in the comment line above:  # pipefail: one short line
Not refused: a status that nobody looks at (an argument, "local x=$(...)", "|| true"), and echo or printf of text that is all in
the script, which is written at once.

    pipefail_check.py [--all] [FILE...]    without files: every shell script of the repository. --all lists what is allowed too.
"""
import os
import re
import subprocess
import sys

RESERVED_OPEN = {'if': 'fi', 'while': 'done', 'until': 'done', 'for': 'done', 'select': 'done', 'case': 'esac', '{': '}'}
STARTERS = {'then', 'do', 'else', 'elif', 'if', 'while', 'until', '!', '{', 'time'}
EXCUSE = re.compile(r'#.*\bpipefail:\s*\S')


class Word:
    def __init__(self, text, line, subs):
        self.text, self.line, self.subs = text, line, subs


class Op:
    def __init__(self, text, line):
        self.text, self.line = text, line


class Lexer:
    """Splits shell text into words and operators; what is inside $( ), ` ` and <( ) is parsed as commands of its own."""

    def __init__(self, text, line=1):
        self.s, self.i, self.line = text, 0, line
        self.heredocs, self.bodies, self.comments = [], [], {}

    def error(self, what):
        raise SyntaxError('line %d: %s' % (self.line, what))

    def advance(self, end):
        self.line += self.s.count('\n', self.i, end)
        self.i = end

    def tokens(self, stop=None):
        out, cases, s = [], [], self.s
        while True:
            if cases and cases[-1] == 'pattern' and self.pattern(out, cases):
                continue
            if self.i >= len(s):
                if stop:
                    self.error('no closing ' + stop)
                return out
            c = s[self.i]
            if c in ' \t':
                self.i += 1
            elif s.startswith('\\\n', self.i):
                self.advance(self.i + 2)
            elif c == '\n':
                out.append(Op('\n', self.line))
                self.advance(self.i + 1)
                self.read_heredocs()
            elif c == '#':
                end = s.find('\n', self.i)
                end = len(s) if end < 0 else end
                self.comments[self.line] = s[self.i:end]
                self.i = end
            elif c == stop:
                self.i += 1
                return out
            elif c in '|&;()<>' and s[self.i:self.i + 2] not in ('<(', '>('):
                self.operator(out, cases)
            else:
                self.command_word(out, cases)

    @staticmethod
    def at_start(out):
        if not out:
            return True
        last = out[-1]
        if isinstance(last, Op):
            return not last.text.startswith(('<', '>', '&>'))
        return last.text in STARTERS and Lexer.at_start(out[:-1])

    def pattern(self, out, cases):
        """behind "in" and ";;" of a case: the patterns up to their parenthesis, or esac"""
        m = re.compile(r'(?:\s|#[^\n]*(?=\n))*').match(self.s, self.i)
        self.advance(m.end())
        if re.compile(r'esac\b').match(self.s, self.i):
            cases[-1] = 'end'
            return False
        if self.s.startswith('(', self.i):
            self.i += 1
        while self.i < len(self.s) and self.s[self.i] != ')':
            if self.s[self.i] in ' \t\n|&<>;':
                self.advance(self.i + 1)
            else:
                self.word()
        self.i += 1
        cases[-1] = 'body'
        out.append(Op('case)', self.line))
        return True

    def operator(self, out, cases):
        s = self.s
        if s.startswith('((', self.i) and self.at_start(out):
            line = self.line
            self.balanced('(', ')')
            out.append(Word('((', line, []))
            return
        m = re.compile(r'<<<|<<-?|&>>?|[<>]&|>>|>\||<>|;;&|;&|;;|&&|\|\||\|&|[|&;()<>]').match(s, self.i)
        text = m.group()
        line = self.line
        self.i = m.end()
        if text in ('<<', '<<-'):
            while self.s[self.i] in ' \t':
                self.i += 1
            word = self.word()
            quoted = bool(re.search(r'[\'"\\]', word.text))
            self.heredocs.append((re.sub(r'[\'"\\]', '', word.text), text == '<<-', quoted, out))
            out.append(Op('<<', line))
            out.append(Word(word.text, line, []))
            return
        if text in (';;', ';&', ';;&') and cases:
            cases[-1] = 'pattern'
        out.append(Op(text, line))

    def read_heredocs(self):
        waiting, self.heredocs = self.heredocs, []
        for delimiter, tabs, quoted, out in waiting:
            start, first, lines = self.i, self.line, []
            while True:
                if self.i >= len(self.s):
                    self.error('here-document %s does not end' % delimiter)
                end = self.s.find('\n', self.i)
                end = len(self.s) if end < 0 else end
                text = self.s[self.i:end]
                self.advance(min(end + 1, len(self.s)))
                if (text.lstrip('\t') if tabs else text) == delimiter:
                    break
                lines.append(text)
            self.bodies.append(('\n'.join(lines) + '\n', first, False))

    def balanced(self, opening, closing):
        depth = 0
        while self.i < len(self.s):
            c = self.s[self.i]
            if c == '\\':
                self.advance(self.i + 2)
                continue
            if c in '\'"`' or c == '$':
                self.word(one=True)
                continue
            depth += (c == opening) - (c == closing)
            self.advance(self.i + 1)
            if not depth:
                return
        self.error('no closing ' + closing)

    def command_word(self, out, cases):
        start = self.at_start(out)
        if start and re.compile(r'\[\[(?=\s)').match(self.s, self.i):
            word = Word('[[', self.line, [])
            self.i += 2
            while not re.compile(r'\s\]\](?=[\s;&|)]|$)').match(self.s, self.i):
                if self.i >= len(self.s):
                    self.error('no closing ]]')
                if self.s[self.i] in '\'"`$\\' or self.s[self.i:self.i + 2] in ('<(', '>('):
                    word.subs += self.word(one=True).subs
                else:
                    self.advance(self.i + 1)
            self.advance(self.i + 3)
            out.append(word)
            return
        word = self.word()
        if start and word.text == 'case':
            cases.append('word')
        elif cases and cases[-1] == 'word' and word.text == 'in':
            cases[-1] = 'pattern'
        elif cases and word.text == 'esac' and (start or cases[-1] == 'end'):
            cases.pop()
        out.append(word)

    def word(self, one=False):
        """a word up to a blank or an operator; with one only the quoted or expanded part that starts here"""
        s, begin, line, subs = self.s, self.i, self.line, []
        while self.i < len(s):
            c = s[self.i]
            if c == '\\':
                self.advance(self.i + 2)
            elif c == "'":
                end = s.find("'", self.i + 1)
                if end < 0:
                    self.error("no closing '")
                self.nested(s[self.i + 1:end], self.line)
                self.advance(end + 1)
            elif s.startswith("$'", self.i):
                self.advance(re.compile(r"\$'(?:[^'\\]|\\.)*'", re.S).match(s, self.i).end())
            elif c == '"' or s.startswith('$"', self.i):
                self.advance(self.i + (2 if c == '$' else 1))
                self.double_quoted(subs)
            elif c in '$`' or s[self.i:self.i + 2] in ('<(', '>('):
                self.expansion(subs)
            elif c == '(' and self.i > begin and s[self.i - 1] == '=':
                self.i += 1
                for item in self.tokens(')'):           # an array
                    if isinstance(item, Word):
                        subs += item.subs
            elif c == '(' and self.i > begin and s[self.i - 1] in '?*+@!':
                self.balanced('(', ')')
            elif c in ' \t\n|&;()<>':
                break
            else:
                self.i += 1
            if one:
                break
        return Word(s[begin:self.i], line, subs)

    def nested(self, text, line):
        if '\n' in text:
            self.bodies.append((text, line, re.search(r'\bbash\s[^\n;|&]*-\w*c\s*$', self.s[max(0, self.i - 200):self.i]) is not None
                                and re.search(r'pipefail[^\n]*$', self.s[max(0, self.i - 200):self.i]) is not None))

    def double_quoted(self, subs):
        while self.i < len(self.s):
            c = self.s[self.i]
            if c == '"':
                self.i += 1
                return
            if c == '\\':
                self.advance(self.i + 2)
            elif c in '$`':
                self.expansion(subs)
            else:
                self.advance(self.i + 1)
        self.error('no closing "')

    def expansion(self, subs):
        s = self.s
        if s.startswith('$((', self.i):
            mark = self.i, self.line
            try:
                self.i += 1
                self.balanced('(', ')')
                if s[self.i - 2] == ')':
                    return
            except SyntaxError:
                pass
            self.i, self.line = mark
        if s.startswith('$(', self.i) or s[self.i:self.i + 2] in ('<(', '>('):
            kind = s[self.i]
            self.i += 2
            subs.append((kind, self.tokens(')')))
        elif s.startswith('${', self.i):
            self.i += 2
            while self.i < len(s) and s[self.i] != '}':
                c = s[self.i]
                if c == '\\':
                    self.advance(self.i + 2)
                elif c == '"':
                    self.i += 1
                    self.double_quoted(subs)
                elif c in '$`':
                    self.expansion(subs)
                else:
                    self.advance(self.i + 1)
            self.i += 1
        elif s[self.i] == '`':
            end = re.compile(r'`((?:[^`\\]|\\.)*)`', re.S).match(s, self.i)
            if not end:
                self.error('no closing `')
            inner = Lexer(re.sub(r'\\([`$\\])', r'\1', end.group(1)), self.line)
            subs.append(('$', inner.tokens()))
            self.bodies += inner.bodies
            self.advance(end.end())
        else:
            self.i += 1


class Command:
    """one stage of a pipeline: its words, and for a compound command the lists inside (kind, statements)"""

    def __init__(self, line):
        self.line, self.words, self.lists, self.kind = line, [], [], None


class Statement:
    """a pipeline, with the operator before and behind it"""

    def __init__(self, before):
        self.before, self.after, self.negated, self.stages = before, '', False, []


class Parser:
    def __init__(self, tokens):
        self.t, self.i = tokens, 0

    def peek(self):
        return self.t[self.i] if self.i < len(self.t) else None

    def is_word(self, *texts):
        t = self.peek()
        return isinstance(t, Word) and t.text in texts

    def statements(self, *closers):
        """up to one of the closing words (at the start of a command) or operators, which stays"""
        out, before = [], ''
        while True:
            t = self.peek()
            if t is None:
                return out
            if isinstance(t, Op) and t.text != '(':
                if t.text in closers:
                    return out
                self.i += 1
                before = t.text if t.text in ('&&', '||') else before if t.text == '\n' else ''
                continue
            if isinstance(t, Word) and t.text in closers:
                return out
            statement = Statement(before)
            begin = self.i
            self.pipeline(statement)
            if self.i == begin:         # nothing that can start a command: go on behind it
                self.i += 1
            t = self.peek()
            statement.after = t.text if isinstance(t, Op) else ''
            before = ''
            out.append(statement)

    def pipeline(self, statement):
        while self.is_word('!', 'time'):
            statement.negated |= self.peek().text == '!'
            self.i += 1
        while True:
            statement.stages.append(self.command())
            t = self.peek()
            if not (isinstance(t, Op) and t.text in ('|', '|&')):
                return
            self.i += 1
            while isinstance(self.peek(), Op) and self.peek().text == '\n':
                self.i += 1

    def close(self, command, kind, *closers):
        command.lists.append((kind, self.statements(*closers)))

    def command(self):
        t = self.peek()
        command = Command(t.line if t else 0)
        if isinstance(t, Op) and t.text == '(':
            self.i += 1
            command.kind = '('
            self.close(command, 'body', ')')
            self.i += 1
        elif self.is_word('{'):
            self.i += 1
            command.kind = '{'
            self.close(command, 'body', '}')
            self.i += 1
        elif self.is_word('if'):
            command.kind = 'if'
            while self.is_word('if', 'elif'):
                self.i += 1
                self.close(command, 'condition', 'then')
                self.i += 1
                self.close(command, 'body', 'elif', 'else', 'fi')
            if self.is_word('else'):
                self.i += 1
                self.close(command, 'body', 'fi')
            self.i += 1
        elif self.is_word('while', 'until', 'for', 'select'):
            command.kind = t.text
            self.i += 1
            if t.text in ('while', 'until'):
                self.close(command, 'condition', 'do')
            else:
                while self.peek() and not self.is_word('do'):
                    if isinstance(self.peek(), Word):
                        command.words.append(self.peek())
                    self.i += 1
            self.i += 1
            self.close(command, 'loop', 'done')
            self.i += 1
        elif self.is_word('case'):
            command.kind = 'case'
            while self.peek() and not (isinstance(self.peek(), Op) and self.peek().text == 'case)') and not self.is_word('esac'):
                if isinstance(self.peek(), Word):
                    command.words.append(self.peek())
                self.i += 1
            while isinstance(self.peek(), Op):
                self.i += 1
                self.close(command, 'body', 'esac', 'case)')
            self.i += 1
        elif self.function(command):
            return command
        self.simple(command)
        return command

    def function(self, command):
        t, i = self.t, self.i
        if self.is_word('function'):
            self.i += 2
        elif i + 2 < len(t) and isinstance(t[i], Word) and all(isinstance(x, Op) and x.text == y for x, y in zip(t[i + 1:i + 3], '()')):
            self.i += 1
        else:
            return False
        while isinstance(self.peek(), Op) and self.peek().text in ('(', ')', '\n'):
            if self.peek().text == '(' and not (i + 2 < len(t) and self.i + 1 < len(t) and isinstance(t[self.i + 1], Op) and t[self.i + 1].text == ')'):
                break
            self.i += 1
        command.kind = 'function'
        command.lists.append(('function', [self.one()]))
        return True

    def one(self):
        statement = Statement('')
        statement.stages.append(self.command())
        return statement

    def simple(self, command):
        while True:
            t = self.peek()
            if t is None:
                return
            if isinstance(t, Op):
                if not t.text.startswith(('<', '>', '&>')):
                    return
                self.i += 1
                if isinstance(self.peek(), Word):       # the file, or the text of a here-string: its substitutions count
                    target = self.peek()
                    command.words.append(Word(t.text, t.line, target.subs))
                    self.i += 1
                continue
            command.words.append(t)
            self.i += 1


ASSIGNMENT = re.compile(r'\w+(\[[^]]*\])?\+?=')
RUNNERS = {'command', 'sudo', 'nice', 'ionice', 'timeout', 'env', 'busybox', 'exec', 'builtin', 'stdbuf'}


def plain(command):
    """the words of a simple command without redirections, assignments and runners in front"""
    words = [w.text for w in command.words if not re.match(r'\d*(<|>|&>)', w.text)]
    while words:
        name = words[0]
        if ASSIGNMENT.match(name) or name in RUNNERS or (name.startswith('"${') and '[@]}"' in name) or name.isdigit():
            words = words[1:]
        elif len(words) > 1 and name.startswith('-'):
            words = words[1:]
        else:
            break
    return words


def reader(command):
    """what makes this stage stop reading before the end, or None"""
    if command.kind in ('{', '('):
        first = command.lists[0][1][:1]
        return reader(first[0].stages[0]) if first and len(command.lists[0][1]) == 1 or first and plain(first[0].stages[0])[:1] == ['read'] else None
    if command.kind in ('while', 'until', 'for'):
        return 'a loop that ends early' if leaves(command.lists[-1][1]) else None
    if command.kind:
        return None
    words = plain(command)
    if not words:
        return None
    name, args = os.path.basename(words[0]), words[1:]
    if name in ('grep', 'egrep', 'fgrep', 'zgrep', 'rg'):
        for n, arg in enumerate(args):
            if arg == '--':
                break
            if args[n - 1:n] == ['-e']:
                continue
            if re.match(r'--(quiet|silent|max-count)', arg):
                return name + ' ' + arg.split('=')[0]
            m = re.match(r'-([A-Za-z]*?)([qm])', arg)
            if m and not re.search('[efABCD]', m.group(1)):
                return name + ' -' + m.group(2)
    elif name == 'head':
        if not re.search(r'(^| )(-n *|-c *|--lines=|--bytes=)-\d', ' '.join(args)):
            return 'head'
    elif name == 'sed':
        for arg in args:
            if not re.match(r'-[a-zA-Z]*$|--', arg) and re.search(r'''(^|["';{}\s\d$/,!])[qQ]\s*\d*\s*([;}"'\n]|$)''', arg):
                return 'sed with q'
    elif name in ('awk', 'gawk', 'mawk'):
        for arg in args:
            if re.search(r'\bexit\b', re.sub(r'\bEND\s*\{.*', '', arg, flags=re.S)):
                return 'awk with exit'
    elif name == 'read':
        return 'read'
    return None


def leaves(statements):
    for statement in statements:
        for command in statement.stages:
            if not command.kind and command.words and command.words[0].text in ('break', 'return', 'exit'):
                return True
            if command.kind in ('if', 'case', '{') and any(leaves(inner) for _, inner in command.lists):
                return True
    return False


def complains(statement):
    """whether this says that something is wrong"""
    first = statement.stages[0]
    if first.kind == '{':
        return any(complains(inner) for inner in first.lists[0][1])
    words = plain(first)
    return bool(words) and (words[0] in ('fail', 'die', 'notok', 'fatal', 'bad', 'plfail', 'exit') and words[1:2] != ['0'] or
                            words[0] == 'return' and words[1:2] not in ([], ['0']) or
                            words[0] == 'echo' and re.search('FAIL|rror', ' '.join(words[1:])) is not None)


def literal(command):
    """echo or printf of text that is all in the script"""
    words = plain(command)
    return bool(words) and words[0] in ('echo', 'printf') and not command.kind and \
        not any('`' in w or re.search(r'\$[\w{(@*#?!-]', re.sub(r"'[^']*'", '', w)) for w in words[1:])


class Script:
    def __init__(self, name, text, line=1, pipefail=False, errexit=False):
        self.name = name
        lexer = Lexer(text, line)
        tokens = lexer.tokens()
        self.comments, self.found = lexer.comments, []
        self.lines = text.split('\n')
        self.first = line
        self.pipefail = pipefail or sets(text, 'pipefail', 'o')
        self.errexit = errexit or sets(text, 'errexit', 'e')
        if self.pipefail:
            self.walk(Parser(tokens).statements(), 'script', True)
        # what a script writes into another one or gives to a shell of its own is a script with settings of its own
        for body, start, inherited in lexer.bodies:
            if inherited or 'pipefail' in body:
                try:
                    self.found += Script(name, body, start, inherited).found
                except SyntaxError:
                    pass                # text that is no script

    def excused(self, first, last):
        lines = range(first, last + 1)
        above = first - 1
        text = [self.comments[n] for n in lines if n in self.comments]
        while above in self.comments and self.lines[above - self.first].lstrip().startswith('#'):
            text.append(self.comments[above])
            above -= 1
        return any(EXCUSE.search(t) for t in text)

    def walk(self, statements, kind, used, after_condition=None):
        """used: whether somebody looks at the status of this list, which is that of its last statement"""
        for n, statement in enumerate(statements):
            last = n == len(statements) - 1
            following = statements[n + 1] if not last else None
            asked = following is not None and any(re.search(r'\$\?|PIPESTATUS', w.text) for c in following.stages for w in c.words)
            if statement.after == '||' and following is not None and len(following.stages) == 1 and plain(following.stages[0]) in (['true'], [':']):
                status = False
            elif statement.negated or statement.after in ('&&', '||') or asked:
                status = True
            elif last:                  # the status of a script is that of its last command
                status = used or kind in ('condition', 'function')
            else:
                status = self.errexit and kind != 'substitution'
            # "cmd | grep -q x && fail", "if cmd | grep -q x; then fail": x must not be there, as with "!"
            then = following if statement.after == '&&' else None
            if kind == 'condition' and last and after_condition:
                then = after_condition[0]
            wrong = statement.negated or then is not None and not then.negated and complains(then)
            self.pipeline(statement, status, wrong)
            for command in statement.stages:
                self.inside(command, status)

    def inside(self, command, status):
        for n, (kind, inner) in enumerate(command.lists):
            self.walk(inner, kind, status, command.lists[n + 1][1] if kind == 'condition' and command.kind == 'if' else None)
        words = [w for w in command.words if not re.match(r'\d*(<|>|&>)', w.text)]
        assignments = not command.kind and bool(words) and all(ASSIGNMENT.match(w.text) for w in words)
        for word in command.words:
            for n, (kind, tokens) in enumerate(word.subs):
                self.walk(Parser(tokens).statements(), 'substitution', assignments and kind == '$' and status)

    def pipeline(self, statement, status, wrong):
        for n, command in enumerate(statement.stages[1:], 1):
            why = reader(command)
            if not why:
                continue
            first = statement.stages[0].line
            last = max([command.line] + [w.line for w in command.words])
            allowed = None
            if not status:
                allowed = 'nobody looks at the status'
            elif all(literal(c) for c in statement.stages[:n]):
                allowed = 'text of the script'
            elif self.excused(first, last):
                allowed = 'a reason is given'
            self.found.append((first, last, why, wrong, allowed,
                               ' '.join(plain(statement.stages[0])[:3])[:60]))
            break


def sets(text, option, letter):
    """whether the script sets the option; a line "set +o" does not take it back, since this does not follow the program"""
    return bool(re.search(r'^[^#\n]*\bset\s+(-\w+\s+)*-(\w*%s\w*\b|\w*o\s+%s)' % (letter if letter == 'e' else 'o\\s+pipefail', option), text, re.M)) or \
        bool(letter == 'o' and re.search(r'^[^#\n]*\bset\s[^\n]*\bpipefail\b', text, re.M)) or \
        bool(letter == 'e' and re.search(r'^#!.*sh\s+-\w*e', text))


SOURCE = re.compile(r'(?:^|[;&|({]|\bthen|\bdo)\s*(?:\.|source)\s+([^\n;]+)', re.M)


def sourced(files):
    """{script: whether errexit goes with it} for those that one with pipefail reads in: they run under its settings"""
    by_name, result = {}, {}
    for name in files:
        by_name.setdefault(os.path.basename(name), []).append(name)
    queue = [(n, sets(files[n], 'errexit', 'e')) for n in files if sets(files[n], 'pipefail', 'o')]
    while queue:
        name, errexit = queue.pop()
        read_in = {n for m in SOURCE.finditer(files[name]) for n in re.findall(r'[\w.-]+\.(?:sh|bash)\b', m.group(1))}
        if re.search(r'\$\{?wex_lib', files[name]):
            read_in.add('wex-common.sh')
        for other in [o for r in read_in for o in by_name.get(r, [])]:
            if other not in result or errexit and not result[other]:
                result[other] = errexit
                queue.append((other, errexit))
    return result


def repository(root):
    try:
        names = subprocess.run(['git', '-C', root, 'ls-files', '-z'], capture_output=True, check=True).stdout.decode().split('\0')
    except (OSError, subprocess.CalledProcessError):
        names = [os.path.relpath(os.path.join(folder, name), root) for folder, _, some in os.walk(root) for name in some]
    files = {}
    for name in names:
        name = name.replace(os.sep, '/')
        path = os.path.join(root, name)
        if name.split('/')[0] in ('wine', 'wexcomp', '.git') or not os.path.isfile(path) or os.path.islink(path):
            continue
        with open(path, 'rb') as f:
            head = f.read(100)
            if not (name.endswith(('.sh', '.bash')) or re.match(rb'#!.*\b(ba|da)?sh\b', head)):
                continue
            files[name] = (head + f.read()).decode('utf-8', 'replace').replace('\r\n', '\n')
    return files


def check(files):
    """(name, first line, last line, reader, negated, why it is allowed or None, first words) of every such place"""
    under, out = sourced(files), []
    for name in sorted(files):
        if name in under or 'pipefail' in files[name]:
            try:
                script = Script(name, files[name], pipefail=name in under, errexit=under.get(name, False))
            except SyntaxError as error:
                out.append((name, 0, 0, 'cannot be read: %s' % error, False, None, ''))
                continue
            out += [(name,) + place for place in script.found]
    return out


def main(args):
    everything = '--all' in args
    names = [a for a in args if a != '--all']
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    files = repository(root)
    if names:
        wanted = {os.path.relpath(os.path.abspath(n), root).replace(os.sep, '/') for n in names}
        for name in wanted - set(files):
            with open(os.path.join(root, name), encoding='utf-8', errors='replace') as f:
                files[name] = f.read()
    bad = 0
    for name, first, last, why, negated, allowed, words in check(files):
        if names and name not in wanted:
            continue
        if allowed and not everything:
            continue
        bad += not allowed
        print('%s:%d: %s%s behind a pipe, with pipefail%s' % (name, first, words + ' ... ' if words else '', why,
              ' (allowed: %s)' % allowed if allowed else ', and NEGATED: it passes when it should not' if negated else ''))
    if bad:
        print('%d place(s): the reader stops at its first match, the writer then ends with SIGPIPE, and the pipeline has failed. '
              'See the top of scripts/pipefail_check.py for what to write instead.' % bad)
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
