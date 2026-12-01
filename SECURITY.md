# Security

madrip reads much that it did not write: disc images and their cue
sheets, rip logs, ISO 9660 file systems, and the answers of MusicBrainz,
AccurateRip, the CUETools database and the Cover Art Archive. A file or
an answer made to crash madrip, or to make it write outside the
directory it was given, is a security problem.

## Reporting one

Please report it privately, through GitHub's
[private vulnerability reporting](https://github.com/nicosp/madrip/security/advisories/new),
not in a public issue. Say:

- what madrip does, and what it should do;
- how to make it happen: the command, and the input (a file, or what a
  server answered), attached or described;
- `madrip --version`, and the operating system.

You will get an answer within a week. Once it is fixed, the fix and an
advisory are published, crediting you if you wish.

## Versions

madrip has had no release yet: fixes go into `main`. Once there are
releases, the latest one is fixed.

## What is done already

The parsers of what madrip reads from outside are fuzzed
([tests/fuzz](tests/fuzz/README.md)), and the tests run under
AddressSanitizer and UndefinedBehaviorSanitizer.
