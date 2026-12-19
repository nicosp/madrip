#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make madrip_code: lib/include/madrip/codes.h and lib/src/codes_names.h,
from lib/src/codes.txt, the codes' names in order, and the English each
has where it is used, which the sources say as gettext's tools read them:

    madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CUE_TRACK_ORDER,
                N_("%s, line %d: track %s out of order"), path, n, arg);

  make_codes.py [--check] [--app LIB_SOURCE_DIR] SOURCE_DIR INCLUDE_DIR

--check: change nothing, but fail if the files are not as they would be
made, or a code is used with two messages, or not used, or not listed.

--app: libmadrip-app's codes instead, madrip_app_code, from 1001 on so
that they are never libmadrip's: app/src/codes.txt to
app/include/madrip-app/codes.h and app/src/codes_names.h.  Its sources
may use a libmadrip code too, with libmadrip's English, which is
checked against LIB_SOURCE_DIR's.
"""

import os
import re
import sys

# A code, then a message's literal: N_("..." "..." PRId64 "...").
USE = re.compile(r'\bMADRIP_((?:APP_)?[EM]_[A-Z0-9_]+)\b\s*,\s*'
                 r'(?:[a-z_>.-]+,\s*)?'
                 r'NN?_\(\s*((?:"(?:[^"\\]|\\.)*"\s*|PRI[a-zA-Z0-9]+\s*|,\s*)+)\)')
NAME = re.compile(r'\bMADRIP_((?:APP_)?[EM]_[A-Z0-9_]+)\b')

# What each library's codes are called, and where they go.
LIB = {'prefix': 'MADRIP_', 'first': 1, 'enum': 'madrip_code',
       'header': 'madrip/codes.h', 'guard': 'MADRIP_CODES_H',
       'export': '#include <madrip/export.h>', 'api': 'MADRIP_API',
       'made': 'lib/src/make_codes.py from lib/src/codes.txt'}
APP = {'prefix': 'MADRIP_APP_', 'first': 1001, 'enum': 'madrip_app_code',
       'header': 'madrip-app/codes.h', 'guard': 'MADRIP_APP_CODES_H',
       'export': '#include <madrip-app/export.h>', 'api': 'MADRIP_APP_API',
       'made': 'lib/src/make_codes.py --app from app/src/codes.txt'}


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


def uses(src, app=False):
    """The codes @src's sources use, with their messages: libmadrip's
    as E_X, libmadrip-app's (@app) as APP_E_X."""
    found, named = {}, set()
    for name in sorted(os.listdir(src)):
        if not name.endswith('.c'):
            continue
        with open(os.path.join(src, name), encoding='utf-8') as f:
            text = f.read()
        named.update(NAME.findall(text))
        for m in USE.finditer(text):
            if m.group(1).startswith('APP_') and not app:
                continue
            found.setdefault(m.group(1), set()).add(literal(m.group(2)))
    return found, named


def doc(text):
    return text.replace('*/', '* /').replace('\\', '\\\\')


def make(codes, found, lib=LIB):
    app = lib is APP
    p = lib['prefix']
    h = ['/*', ' * This file is part of madrip.',
         ' * SPDX-License-Identifier: GPL-3.0-or-later', ' *',
         f" * Made by {lib['made']}:", ' * do not edit it.', ' */', '',
         '/**', ' * @file codes.h']
    if app:
        h += [' * What went wrong in libmadrip-app (MADRIP_APP_E_), by code: in',
              ' * madrip_error.code, the same in every language and every',
              ' * version, and never one of libmadrip\'s (from 1001 on).  An',
              ' * error libmadrip-app shares with libmadrip has libmadrip\'s',
              ' * code, MADRIP_E_NO_MEMORY for one.  Each is documented with its',
              ' * English text, which the message translates;',
              ' * madrip_app_code_name() gives its name for a log or a bug',
              ' * report.  Later versions add codes at the end; none is',
              ' * renumbered.', ' */']
    else:
        h += [' * What went wrong (MADRIP_E_), or what a rip says (MADRIP_M_), by',
              ' * code: in madrip_error.code and madrip_rip_message.code, the same',
              ' * in every language and every version.  Each is documented with',
              ' * its English text, which the message translates;',
              ' * madrip_code_name() gives its name for a log or a bug report.',
              ' * Later versions add codes at the end; none is renumbered.', ' */']
    h += [f"#ifndef {lib['guard']}", f"#define {lib['guard']}", '',
          '/* clang-format off */', '', lib['export']]
    if app:
        h.append('#include <madrip/codes.h>')
    h += ['', '#ifdef __cplusplus', 'extern "C" {', '#endif', '']
    if app:
        h += ['/** An error\'s code, of libmadrip-app\'s own; in',
              ' * madrip_error.code, a madrip_code, as libmadrip\'s are. */',
              f"typedef enum {lib['enum']} {{"]
    else:
        h += ['/** An error\'s or a message\'s code. */',
              f"typedef enum {lib['enum']} {{",
              '    MADRIP_CODE_NONE = 0, /**< none: no error */']
    for i, code in enumerate(codes, lib['first']):
        texts = sorted(found.get('APP_' + code if app else code, ()))
        text = texts[0] if texts else ''
        h.append(f"    /** \"{doc(text)}\" */" if text else "    /** */")
        h.append(f'    {p}{code} = {i},')
    h += [f"}} {lib['enum']};", '/* clang-format on */', '']
    if app:
        h += ['/** The name of @p code, for a log or a bug report, of',
              ' * libmadrip-app\'s codes and libmadrip\'s alike: "config-nul"',
              ' * for MADRIP_APP_E_CONFIG_NUL, madrip_code_name()\'s for one of',
              ' * libmadrip\'s; NULL for one neither knows. */',
              'MADRIP_APP_API const char *madrip_app_code_name(madrip_code code);']
    else:
        h += ['/** The name of @p code, for a log or a bug report:',
              ' * "cue-track-order" for MADRIP_E_CUE_TRACK_ORDER; NULL for one this',
              ' * libmadrip does not know. */',
              'MADRIP_API const char *madrip_code_name(madrip_code code);']
    h += ['', '#ifdef __cplusplus', '}', '#endif', '', '#endif', '']
    n = [f"/* Made by {lib['made']}: do not edit",
         ' * it.  The codes\' names, by code. */', '/* clang-format off */',
         'static const char *const code_names[] = {']
    if not app:
        n.append('    NULL,')
    for code in codes:
        n.append('    "%s",' % code[2:].lower().replace('_', '-'))
    n += ['};', '/* clang-format on */', '']
    return '\n'.join(h), '\n'.join(n)


def main():
    args = sys.argv[1:]
    check = args[:1] == ['--check']
    if check:
        args = args[1:]
    lib_src = None
    if args[:1] == ['--app']:
        lib_src, args = args[1], args[2:]
    src, inc = args
    lib = APP if lib_src else LIB
    codes = read_codes(os.path.join(src, 'codes.txt'))
    found, named = uses(src, app=bool(lib_src))
    problems = []
    lib_found = uses(lib_src)[0] if lib_src else {}
    lib_codes = (read_codes(os.path.join(lib_src, 'codes.txt'))
                 if lib_src else [])
    lib_names = {c[2:].lower().replace('_', '-') for c in lib_codes}
    for code in codes:
        if lib_src and code[2:].lower().replace('_', '-') in lib_names:
            problems.append(f'APP_{code}\'s name is a libmadrip code\'s')
    for code, texts in sorted(found.items()):
        own = code[4:] if code.startswith('APP_') else None
        if lib_src and own is None:
            # One of libmadrip's: with libmadrip's English.
            if code not in lib_codes:
                problems.append(f'MADRIP_{code} is not a libmadrip code')
            elif texts != lib_found.get(code, set()):
                problems.append(f'MADRIP_{code}: ' + ' | '.join(sorted(texts))
                                + ', where libmadrip has ' +
                                ' | '.join(sorted(lib_found.get(code, ()))))
            continue
        if (own or code) not in codes:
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
        if ('APP_' + code if lib_src else code) not in named:
            problems.append(f"{lib['prefix']}{code} is not used")
    header, names = make(codes, found, lib)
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
