#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""madrip.1 against the program: test_man.py MADRIP MADRIP.1

Every option and command madrip --help names is in the man page, which
is of this version, and groff, where it is, has nothing to say of it."""

import re
import shutil
import subprocess
import sys


def main():
    madrip, page = sys.argv[1:3]
    with open(page, encoding='utf-8') as f:
        man = f.read()
    # As man writes them: \- for -, fonts and all.
    plain = re.sub(r'\\f[BIRP]', '', man).replace('\\-', '-')

    help_text = subprocess.run([madrip, '--help'], capture_output=True,
                               text=True, check=True).stdout
    options = set()
    section = help_text.split('Options:', 1)[1].split('\n\n', 1)[0]
    for line in section.splitlines():
        for o in re.findall(r'(?<![\w\[-])(--?(?:\[no-\])?[A-Za-z][\w-]*)',
                            line):
            if o.startswith('--[no-]'):
                options.update(('--' + o[7:], '--no-' + o[7:]))
            else:
                options.add(o)
    assert len(options) > 30, options
    missing = sorted(o for o in options
                     if not re.search(re.escape(o) + r'(?![\w-])', plain))
    assert not missing, f'not in {page}: {missing}'

    commands = re.findall(r'^  ([a-z][a-z-]+) ', help_text.split(
        'Options:')[0], re.M)
    assert len(commands) >= 7, commands
    for c in commands:
        # A command's heading: .B, .BI, .BR or \fB, then its name.
        assert re.search(r'^(?:\.BI? |\.BR |\\fB)' + re.escape(c) + r'\b',
                         man, re.M), f'{c} is not in {page}'


    version = subprocess.run([madrip, '--version'], capture_output=True,
                             text=True, check=True).stdout.split()[1]
    assert f'"madrip {version}"' in man, f'{page} is not of madrip {version}'

    groff = shutil.which('groff')
    if groff:
        lint = subprocess.run([groff, '-man', '-ww', '-z', page],
                              capture_output=True, text=True)
        assert not lint.stderr.strip(), lint.stderr


if __name__ == '__main__':
    main()
