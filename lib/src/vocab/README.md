# MusicBrainz's vocabulary

`../vocab_data.h` holds the values madrip takes for the tags MusicBrainz
has a vocabulary for (see `madrip/vocab.h`): its genres and countries,
and the ISO 639-3 languages and ISO 15924 scripts it uses. They are kept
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
and the countries from MusicBrainz's area search, and writes
`lib/src/vocab_data.h`. MusicBrainz asks for at most one request a
second, which the script keeps to. When its countries cannot be fetched,
the script falls back to ISO 3166-1 with MusicBrainz's XW ([Worldwide])
and XE (Europe) and the historical countries it lists, and says so in the
header's first lines. Files can be given instead of fetching:

    python3 lib/src/vocab/make_vocab.py --genres genres.txt \
        --countries countries.json --iso /usr/share/iso-codes/json

`countries.json` is an object of codes to names, such as
`{"GB": "United Kingdom"}`. Then build and run the tests (`test_vocab`
checks the lists are sorted, which the lookups need), look over
`git diff --stat`, and commit the header with the script's output noted.
Values that MusicBrainz dropped stop being taken: a configuration
file's `[tags]` with one then fails, saying which.
