#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make lib/src/vocab_data.h: the values MusicBrainz takes for the tags
that have a vocabulary of its, for madrip_tag_check().  Kept as made, so
that a build needs neither the network nor iso-codes: run this to bring
them up to date.

  make_vocab.py [--genres FILE] [--countries FILE] [--iso DIR] [OUT]

--genres: MusicBrainz's genres, one a line, as
  https://musicbrainz.org/ws/2/genre/all?fmt=txt gives them (fetched if
  not given).
--countries: a JSON object of MusicBrainz's country codes (fetched from
  its area search if not given; if it cannot be, ISO 3166-1, [Worldwide],
  Europe and the historical countries below, marked as unconfirmed).
--iso: iso-codes' JSON directory (/usr/share/iso-codes/json), for ISO
  3166-1 countries, ISO 639-3 languages and ISO 15924 scripts.
"""

import json
import os
import sys
import time
import urllib.request

AGENT = 'madrip-vocab/1.0 ( https://github.com/nicosp/madrip )'
MB = 'https://musicbrainz.org/ws/2'

# MusicBrainz's own, besides ISO 3166-1 (doc/Release/Country).
SPECIAL_COUNTRIES = {'XW': '[Worldwide]', 'XE': 'Europe'}
# Historical countries, as MusicBrainz is believed to code them; used
# only when its list cannot be had.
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


def mb_countries():
    codes = {}
    offset = 0
    while True:
        data = json.loads(get(f'{MB}/area?query=type%3ACountry&limit=100'
                              f'&offset={offset}&fmt=json'))
        for area in data.get('areas', []):
            for code in area.get('iso-3166-1-codes', []):
                codes[code] = area['name']
        offset += 100
        if offset >= data.get('count', 0):
            return codes
        time.sleep(1.1)  # MusicBrainz's rate limit


def c_strings(name, values):
    body = ',\n'.join(f'    "{v}"' for v in values)
    return (f'static const char *const {name}[] = {{\n{body},\n}};\n'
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
    note = 'from MusicBrainz'
    try:
        if 'countries' in opts:
            countries = json.load(open(opts['countries'], encoding='utf-8'))
        else:
            countries = mb_countries()
    except Exception as e:  # its API refusing, say
        print(f'make_vocab.py: MusicBrainz\'s countries: {e}; ISO 3166-1 and '
              'the historical ones madrip believes it has', file=sys.stderr)
        countries = {c['alpha_2']: c['name']
                     for c in iso_json('iso_3166-1.json', '3166-1')}
        countries.update(HISTORICAL)
        note = ('ISO 3166-1, and historical countries NOT CONFIRMED against '
                'MusicBrainz\'s list')
    countries.update(SPECIAL_COUNTRIES)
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
