# SPDX-License-Identifier: GPL-3.0-or-later
"""docs/library.md's first program: taken out of the page, or run.

example.py extract LIBRARY.md OUT.c: the page's C code block after the
comment that names this file, as it is, into OUT.c.
example.py run PROGRAM DISC.cue WORK: the program built from it, run on
the test image into WORK (emptied first), offline; it must rip every
track and say so."""

import os
import shutil
import subprocess
import sys


def extract(page, out):
    with open(page, encoding='utf-8') as f:
        text = f.read()
    mark = text.index('tests/meson.build builds and runs this program')
    start = text.index('```c\n', mark) + len('```c\n')
    end = text.index('```\n', start)
    with open(out, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text[start:end])


def run(program, cue, work):
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    p = subprocess.run([program, cue, work, '--offline'], capture_output=True,
                       text=True, encoding='utf-8')
    assert p.returncode == 0, (p.returncode, p.stdout, p.stderr)
    out = p.stdout
    for n in (1, 2, 3):
        assert f'track {n}: ' in out, out
    assert '0 of 3 tracks verified; a good rip' in out, out
    assert 'not asked, offline' in out, out
    flacs = [n for _, _, names in os.walk(work) for n in names
             if n.endswith('.flac')]
    assert len(flacs) == 3, flacs


if __name__ == '__main__':
    if sys.argv[1] == 'extract':
        extract(sys.argv[2], sys.argv[3])
    else:
        run(sys.argv[2], sys.argv[3], sys.argv[4])
