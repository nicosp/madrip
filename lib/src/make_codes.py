#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make madrip_code: lib/include/madrip/codes.h and lib/src/codes_names.h,
from lib/src/codes.txt, the codes' names in order, and the English each
has where it is used, which the sources say as gettext's tools read them:

    madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CUE_TRACK_ORDER,
                N_("%s, line %d: track %s out of order"), path, n, arg);

  make_codes.py [--check] SOURCE_DIR INCLUDE_DIR

--check: change nothing, but fail if the files are not as they would be
made, or a code is used with two messages, or not used, or not listed.
"""

import os
import re
import sys

# A code, then a message's literal: N_("..." "..." PRId64 "...").
USE = re.compile(r'\bMADRIP_([EM]_[A-Z0-9_]+)\b\s*,\s*(?:[a-z_>.-]+,\s*)?'
                 r'NN?_\(\s*((?:"(?:[^"\\]|\\.)*"\s*|PRI[a-zA-Z0-9]+\s*|,\s*)+)\)')
NAME = re.compile(r'\bMADRIP_([EM]_[A-Z0-9_]+)\b')


def literal(text):
    """The English of a C literal, PRId64 and such as gettext writes them."""
    out = ''
    for m in re.finditer(r'"((?:[^"\\]|\\.)*)"|(PRI[a-zA-Z0-9]+)|(,)', text):
        if m.group(3):
            break  # a plural's: its singular alone
        out += m.group(1) if m.group(1) is not None else '<%s>' % m.group(2)
    return out.replace('\\"', '"').replace('\\\\', '\\')


def read_codes(path):
    codes = []
    with open(path, encoding='utf-8') as f:
        for number, line in enumerate(f, 1):
            line = line.split('#', 1)[0].strip()
            if not line:
                continue
            if not re.fullmatch(r'[EM]_[A-Z0-9_]+', line):
                sys.exit(f'{path}:{number}: not a code: {line}')
            if line in codes:
                sys.exit(f'{path}:{number}: {line} twice')
            codes.append(line)
    return codes


def uses(src):
    found, named = {}, set()
    for name in sorted(os.listdir(src)):
        if not name.endswith('.c'):
            continue
        with open(os.path.join(src, name), encoding='utf-8') as f:
            text = f.read()
        named.update(NAME.findall(text))
        for m in USE.finditer(text):
            found.setdefault(m.group(1), set()).add(literal(m.group(2)))
    return found, named


def doc(text):
    return text.replace('*/', '* /').replace('\\', '\\\\')


def make(codes, found):
    h = ['/*', ' * This file is part of madrip.',
         ' * SPDX-License-Identifier: GPL-3.0-or-later', ' *',
         ' * Made by lib/src/make_codes.py from lib/src/codes.txt: do not',
         ' * edit it.', ' */', '', '/**', ' * @file codes.h',
         ' * What went wrong (MADRIP_E_), or what a rip says (MADRIP_M_), by',
         ' * code: in madrip_error.code and madrip_rip_message.code, the same',
         ' * in every language and every version.  Each is documented with',
         ' * its English text, which the message translates;',
         ' * madrip_code_name() gives its name for a log or a bug report.',
         ' * Later versions add codes at the end; none is renumbered.', ' */',
         '#ifndef MADRIP_CODES_H', '#define MADRIP_CODES_H', '',
         '/* clang-format off */', '',
         '#include <madrip/export.h>', '', '#ifdef __cplusplus',
         'extern "C" {', '#endif', '',
         '/** An error\'s or a message\'s code. */',
         'typedef enum madrip_code {',
         '    MADRIP_CODE_NONE = 0, /**< none: no error */']
    for i, code in enumerate(codes, 1):
        texts = sorted(found.get(code, ()))
        text = texts[0] if texts else ''
        h.append(f"    /** \"{doc(text)}\" */" if text else "    /** */")
        h.append(f'    MADRIP_{code} = {i},')
    h += ['} madrip_code;', '/* clang-format on */', '',
          '/** The name of @p code, for a log or a bug report:',
          ' * "cue-track-order" for MADRIP_E_CUE_TRACK_ORDER; NULL for one this',
          ' * libmadrip does not know. */',
          'MADRIP_API const char *madrip_code_name(madrip_code code);', '',
          '#ifdef __cplusplus', '}', '#endif', '', '#endif', '']
    n = ['/* Made by lib/src/make_codes.py from codes.txt: do not edit it.',
         ' * madrip_code_name()\'s names, by code. */',
         '/* clang-format off */',
         'static const char *const code_names[] = {', '    NULL,']
    for code in codes:
        n.append('    "%s",' % code[2:].lower().replace('_', '-'))
    n += ['};', '/* clang-format on */', '']
    return '\n'.join(h), '\n'.join(n)


def main():
    args = sys.argv[1:]
    check = args[:1] == ['--check']
    if check:
        args = args[1:]
    src, inc = args
    codes = read_codes(os.path.join(src, 'codes.txt'))
    found, named = uses(src)
    problems = []
    for code, texts in sorted(found.items()):
        if code not in codes:
            problems.append(f'MADRIP_{code} is not in codes.txt')
        if len(texts) > 1:
            problems.append(f'MADRIP_{code} has {len(texts)} messages: ' +
                            ' | '.join(sorted(texts)))
    by_text = {}
    for code, texts in found.items():
        for text in texts:
            by_text.setdefault(text, set()).add(code)
    for text, which in sorted(by_text.items()):
        if len(which) > 1:
            problems.append(f'"{text}" has {len(which)} codes: ' +
                            ', '.join(sorted(which)))
    for code in codes:
        if code not in named:
            problems.append(f'MADRIP_{code} is not used')
    header, names = make(codes, found)
    outs = {os.path.join(inc, 'codes.h'): header,
            os.path.join(src, 'codes_names.h'): names}
    if check:
        for path, text in outs.items():
            with open(path, encoding='utf-8') as f:
                if f.read() != text:
                    problems.append(f'{path} is not as make_codes.py makes it')
        if problems:
            sys.exit('\n'.join(problems))
        return
    for path, text in outs.items():
        with open(path, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
    if problems:
        print('\n'.join(problems), file=sys.stderr)


if __name__ == '__main__':
    main()
