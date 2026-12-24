#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Executable examples for the B343 proposal; not used by OOBE."""

import re
import unicodedata
import unittest


LOGIN_LIMIT = 32
LATIN_EXCEPTIONS = str.maketrans({'æ': 'ae', 'ø': 'o', 'ł': 'l', 'œ': 'oe'})


def propose_login(display_name, occupied=()):
    folded = unicodedata.normalize('NFKD', display_name.casefold().translate(LATIN_EXCEPTIONS))
    base = re.sub('[^a-z0-9_-]', '', folded).lstrip('-_')
    if not base:
        base = 'user'
    elif base[0].isdigit():
        base = 'user-' + base

    taken = {'administrator', *(name.casefold() for name in occupied)}
    for number in range(1, len(taken) + 2):
        suffix = '' if number == 1 else f'-{number}'
        candidate = base[:LOGIN_LIMIT - len(suffix)] + suffix
        if candidate not in taken:
            return candidate


class OobeAccountNameProposalTests(unittest.TestCase):
    def test_examples(self):
        examples = [
            ('Jörg Müller', 'jorgmuller'), ('Ærø', 'aero'), ('Łódź', 'lodz'),
            ('Иван', 'user'), ('محمد', 'user'), ('名前', 'user'), ('😀', 'user'),
            ("O'Neil Smith", 'oneilsmith'), ('-Ada', 'ada'), ('123', 'user-123'),
        ]
        for display, login in examples:
            with self.subTest(display=display):
                self.assertEqual(propose_login(display), login)
                self.assertEqual(propose_login(unicodedata.normalize('NFD', display)), login)

    def test_existing_and_reserved_names_are_not_reused(self):
        self.assertEqual(propose_login('Jörg Müller', ['JORGMULLER', 'jorgmuller-2']), 'jorgmuller-3')
        self.assertEqual(propose_login('名前', ['user']), 'user-2')
        self.assertEqual(propose_login('Administrator'), 'administrator-2')

    def test_length_limit_includes_collision_suffix(self):
        name = 'A' * LOGIN_LIMIT
        login = 'a' * LOGIN_LIMIT
        self.assertEqual(propose_login(name), login)
        self.assertEqual(propose_login(name + 'b'), login)
        self.assertEqual(propose_login(name, [login]), 'a' * (LOGIN_LIMIT - 2) + '-2')


if __name__ == '__main__':
    unittest.main()
