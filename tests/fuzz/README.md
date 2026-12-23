# Fuzzing

madrip reads much it did not write: cue sheets and rip logs, audio files
and their tags, disc images' file systems, and the answers of MusicBrainz, AccurateRip and the CTDB.
Each parser has a fuzz target here, `fuzz_NAME.c`, for
[libFuzzer](https://llvm.org/docs/LibFuzzer.html):

| Target | What it reads |
|---|---|
| `cue` | cue sheets (madrip verify and repair) |
| `log` | madrip's rip logs (the TOC they keep) |
| `ctdb` | the CTDB's XML answers, entries' TOCs and syndromes |
| `accuraterip` | AccurateRip's dBAR files |
| `musicbrainz` | MusicBrainz's JSON answers |
| `ctdbmeta` | the CTDB's metadata answers (XML): Discogs's and freedb's releases |
| `template` | file name templates, formatted with some tags |
| `config` | configuration files |
| `audio` | a rip's files: WAV, AIFF, FLAC, ALAC and WavPack, their samples, settings and tags |
| `tagfile` | finished files given new tags: FLAC, MP4, ID3v2, Ogg, APEv2, WavPack |
| `iso` | ISO 9660 file systems, relocated as an Enhanced CD's are |

In every build, each target is also built with `driver.c` and run once
over its corpus, `corpus/NAME/` (the ISO target over the test images), as
a test: CI runs them, under the sanitizers too.  A crash the fuzzer
finds, once fixed, goes into the corpus.

To fuzz, with Clang:

```sh
CC=clang CXX=clang++ meson setup build-fuzz -Dfuzz=true \
    -Db_sanitize=address,undefined -Db_lundef=false -Dgui=disabled
ninja -C build-fuzz
mkdir -p work && cp tests/fuzz/corpus/cue/* work/
build-fuzz/tests/fuzz/fuzz_cue work -max_total_time=600 -max_len=65536
```

`-Dfuzz=true` instruments madrip's own code (`-fsanitize=fuzzer-no-link`)
and links the targets with libFuzzer's `main`.  For `iso`, start from the
test images (`build/tests/*.iso`) and allow larger inputs
(`-max_len=1048576`).
