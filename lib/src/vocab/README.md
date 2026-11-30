# MusicBrainz's vocabulary

`../vocab_data.h` holds the values madrip takes for the tags MusicBrainz
has a vocabulary for (see `madrip/vocab.h`): its genres, the countries
(madrip's own list: ISO 3166-1, MusicBrainz's XW for [Worldwide] and XE
for Europe, and the historical countries in `make_vocab.py`), and the
ISO 639-3 languages and ISO 15924 scripts it uses. They are kept
in the source, so that neither a build nor a rip needs the network.
Release statuses and types are few and change rarely: they are in
`../vocab.c` itself, from MusicBrainz's documentation
(<https://musicbrainz.org/doc/Release#Status>,
<https://musicbrainz.org/doc/Release_Group/Type>).

## Bringing them up to date

With Python 3 and iso-codes (`/usr/share/iso-codes/json`), from the top
of the source tree:

    python3 lib/src/vocab/make_vocab.py

fetches the genres from <https://musicbrainz.org/ws/2/genre/all?fmt=txt>
and takes the countries, languages and scripts from iso-codes, then
writes `lib/src/vocab_data.h`. A saved genre list can be given instead
of fetching it:

    python3 lib/src/vocab/make_vocab.py --genres genres.txt \
        --iso /usr/share/iso-codes/json

Then build and run the tests (`test_vocab`
checks the lists are sorted, which the lookups need), look over
`git diff --stat`, and commit the header with the script's output noted.
Values that MusicBrainz dropped stop being taken: a configuration
file's `[tags]` with one then fails, saying which.
