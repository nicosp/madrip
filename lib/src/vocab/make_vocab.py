#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make lib/src/vocab_data.h: the values MusicBrainz takes for the tags
that have a vocabulary of its, for madrip_vocab_check().  Kept as made, so
that a build needs neither the network nor iso-codes: run this to bring
them up to date.

  make_vocab.py [--genres FILE] [--iso DIR] [OUT]

--genres: MusicBrainz's genres, one a line, as
  https://musicbrainz.org/ws/2/genre/all?fmt=txt gives them (fetched if
  not given).
Countries are madrip's own list, not fetched: ISO 3166-1, MusicBrainz's
[Worldwide] (XW) and Europe (XE), and the historical countries below.
--iso: iso-codes' JSON directory (/usr/share/iso-codes/json), for ISO
  3166-1 countries, ISO 639-3 languages and ISO 15924 scripts.
"""

import json
import os
import sys
import urllib.request

AGENT = 'madrip-vocab/1.0 ( https://github.com/nicosp/madrip )'
MB = 'https://musicbrainz.org/ws/2'

# MusicBrainz's own, besides ISO 3166-1 (doc/Release/Country).
SPECIAL_COUNTRIES = {'XW': '[Worldwide]', 'XE': 'Europe'}
# Historical countries, as MusicBrainz codes them.
HISTORICAL = {'AN': 'Netherlands Antilles', 'CS': 'Serbia and Montenegro',
              'SU': 'Soviet Union', 'XC': 'Czechoslovakia',
              'XG': 'East Germany', 'YU': 'Yugoslavia'}


def get(url):
    req = urllib.request.Request(url, headers={'User-Agent': AGENT})
    with urllib.request.urlopen(req, timeout=30) as r:
        return r.read().decode('utf-8')


def genres(path):
    text = open(path, encoding='utf-8').read() if path else \
        get(MB + '/genre/all?fmt=txt')
    return sorted({g.strip() for g in text.splitlines() if g.strip()})


def c_strings(name, values):
    # As clang-format lays it out (.clang-format, 80 columns): codes of one
    # width as many to a line as fit, other strings one to a line.
    items = [f'"{v}",' for v in values]
    per_line = 1
    if len({len(i) for i in items}) == 1:
        per_line = max(1, (80 - 4 + 1) // (len(items[0]) + 1))
    body = '\n'.join('    ' + ' '.join(items[i:i + per_line])
                     for i in range(0, len(items), per_line))
    return (f'static const char *const {name}[] = {{\n{body}\n}};\n'
            f'#define {name.upper()}_COUNT {len(values)}\n')


def main():
    args = sys.argv[1:]
    opts = {}
    while args and args[0].startswith('--'):
        opts[args[0][2:]] = args[1]
        args = args[2:]
    out = args[0] if args else os.path.join(os.path.dirname(__file__), '..',
                                            'vocab_data.h')
    iso = opts.get('iso', '/usr/share/iso-codes/json')

    def iso_json(name, key):
        with open(os.path.join(iso, name), encoding='utf-8') as f:
            return json.load(f)[key]

    gs = genres(opts.get('genres'))
    countries = {c['alpha_2']: c['name']
                 for c in iso_json('iso_3166-1.json', '3166-1')}
    countries.update(HISTORICAL)
    countries.update(SPECIAL_COUNTRIES)
    note = "ISO 3166-1, MusicBrainz's XW and XE, and historical ones"
    languages = sorted(c['alpha_3'] for c in iso_json('iso_639-3.json',
                                                      '639-3'))
    scripts = sorted(c['alpha_4'] for c in iso_json('iso_15924.json',
                                                    '15924'))
    for g in gs:
        assert '"' not in g and '\\' not in g, g

    with open(out, 'w', encoding='utf-8', newline='\n') as f:
        f.write('/* Made by vocab/make_vocab.py: do not edit.\n'
                f' * Genres: MusicBrainz\'s ({len(gs)}).\n'
                f' * Countries: {note} ({len(countries)}).\n'
                f' * Languages: ISO 639-3 ({len(languages)}); scripts: '
                f'ISO 15924 ({len(scripts)}). */\n\n')
        f.write(c_strings('mb_genres', gs) + '\n')
        f.write(c_strings('mb_countries', sorted(countries)) + '\n')
        f.write(c_strings('iso_languages', languages) + '\n')
        f.write(c_strings('iso_scripts', scripts))


if __name__ == '__main__':
    main()
