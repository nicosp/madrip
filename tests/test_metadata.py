#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run test_metadata, and madrip, against a fake MusicBrainz on localhost:
test_metadata.py TEST_METADATA MADRIP DISC.cue LATIN1.cue DISC.bin DATADIR
                 WORKDIR [METAFLAC]

It also plays AccurateRip under /ar (knowing the test disc) and
/unknown-ar (knowing nothing), so that no test asks the real one.

The server answers /PATH/ws/2/discid/ID by PATH: "exact" and "toc" with
the fixtures, "unknown" 404, "busy" 503 once then the fixture, "error" 500,
"garbage" something that is not JSON.  It counts TCP connections, so that
the test can check the requests shared one."""

import http.server
import json
import os
import shutil
import struct
import subprocess
import sys
import threading
import urllib.parse

# Reference tools (flac, metaflac, ffmpeg) run without the test's library
# path: in a sanitizer build it points at instrumented libraries, which a
# tool linking the same ones (FFmpeg links libcdio) cannot load.
TOOL_ENV = {k: v for k, v in os.environ.items()
            if k not in ('LD_LIBRARY_PATH', 'DYLD_LIBRARY_PATH')}



TRACKS = [(0, 450), (450, 1050), (1500, 700)]


def dbar(disc):
    """The test disc's AccurateRip entry, as the database would have it."""
    words = struct.unpack('<%dI' % (len(disc) // 4), disc)
    out = struct.pack('<BIII', 3, 0, 0, 0)
    for n, (start, length) in enumerate(TRACKS):
        frames = length * 588
        lo_from = 2940 if n == 0 else 1
        hi_to = frames - 2940 if n == len(TRACKS) - 1 else frames
        lo = hi = 0
        for i in range(1, frames + 1):
            if lo_from <= i <= hi_to:
                p = words[start * 588 + i - 1] * i
                lo += p & 0xFFFFFFFF
                hi += p >> 32
        c450 = sum((i + 1) * words[(start + 450) * 588 + i]
                   for i in range(588)) & 0xFFFFFFFF
        out += struct.pack('<BII', 9, (lo + hi) & 0xFFFFFFFF, c450)
    return out


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'  # keep-alive
    connections = 0
    requests = []
    busy_seen = False
    data = None

    def setup(self):
        type(self).connections += 1
        super().setup()

    def log_message(self, *args):
        pass

    def reply(self, status, body, content_type='application/json'):
        body = body.encode() if isinstance(body, str) else body
        self.send_response(status)
        self.send_header('Content-Type', content_type)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        type(self).requests.append((url.path, url.query,
                                    self.headers.get('User-Agent'),
                                    self.headers.get('Accept')))
        parts = url.path.strip('/').split('/')
        if parts[:2] == ['ar', 'accuraterip']:
            if parts[-1] == 'DriveOffsets.bin':
                record = struct.pack('<h', 48) + \
                    b'Optiarc  - DVD RW AD-7740H'.ljust(33, b'\0') + \
                    struct.pack('<I', 255)
                return self.reply(200, record.ljust(69, b'\0') * 2,
                                  'application/octet-stream')
            if parts[-1].startswith('dBAR-003-'):
                return self.reply(200, self.data['dbar'],
                                  'application/octet-stream')
            return self.reply(404, 'not found', 'text/plain')
        if parts[:2] == ['unknown-ar', 'accuraterip']:
            return self.reply(404, 'not found', 'text/plain')
        if len(parts) != 5 or parts[1:4] != ['ws', '2', 'discid']:
            return self.reply(400, '{}')
        kind, discid = parts[0], parts[4]
        if kind == 'busy' and not type(self).busy_seen:
            type(self).busy_seen = True
            return self.reply(503, '{"error": "slow down"}')
        if kind in ('exact', 'busy'):
            return self.reply(200, self.data['exact'].replace('@DISCID@',
                                                              discid))
        if kind == 'toc':
            return self.reply(200, self.data['toc'])
        if kind == 'unknown':
            return self.reply(404, '{"error": "Not Found"}')
        if kind == 'error':
            return self.reply(500, 'oops', 'text/plain')
        if kind == 'garbage':
            return self.reply(200, '<html>not json')
        return self.reply(400, '{}')


def main():
    test, madrip, cue, latin1, bin_path, data, work = sys.argv[1:8]
    metaflac = sys.argv[8] if len(sys.argv) > 8 and sys.argv[8] else None
    with open(os.path.join(data, 'mb-discid.json'), encoding='utf-8') as f:
        exact = f.read()
    with open(os.path.join(data, 'mb-toc.json'), encoding='utf-8') as f:
        toc = f.read()
    json.loads(exact)
    json.loads(toc)
    with open(bin_path, 'rb') as f:
        Handler.data = {'exact': exact, 'toc': toc, 'dbar': dbar(f.read())}

    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base = f'http://127.0.0.1:{server.server_address[1]}'

    # The library.
    p = subprocess.run([test, cue, latin1, base], capture_output=True,
                       text=True)
    if p.returncode != 0:
        sys.exit(f'test_metadata failed:\n{p.stderr}')
    lib_requests = list(Handler.requests)
    offset_requests = [r for r in lib_requests if r[0].endswith('/ar/'
                       'accuraterip/DriveOffsets.bin')]
    assert len(offset_requests) == 1, offset_requests  # the second, cached
    # Every request but the one cancelled before it was sent, on one
    # connection (the cancelled one may open its own).
    assert Handler.connections <= 2, \
        f'{Handler.connections} connections for {len(lib_requests)} requests'
    for path, query, agent, accept in lib_requests:
        if '/accuraterip/' in path:
            continue
        assert agent == 'madrip-test/1.0', agent
        assert accept == 'application/json', accept
        q = urllib.parse.parse_qs(query)
        assert q['fmt'] == ['json'], q
        assert q['toc'] == ['1 3 2350 150 600 1650'], q
        assert q['cdstubs'] == ['no'], q
        assert 'recordings' in q['inc'][0], q
        assert path.endswith('/KG.NY06lnFMeS7Ks1mw0UPzgJX4-'), path

    # madrip lookup and rip, with the metadata.
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    server_option = f'musicbrainz:server={base}/exact'
    p = subprocess.run([madrip, 'lookup', '-d', cue, '-M', server_option,
                        '-M', 'musicbrainz:interval=0'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    out = p.stdout
    assert 'MusicBrainz disc ID: KG.NY06lnFMeS7Ks1mw0UPzgJX4-' in out, out
    assert '3 releases found' in out, out
    assert '1. [musicbrainz, disc ID] The Testers & Ms. Guest' in out, out
    assert '3. [cdtext, disc ID] The Testers' in out, out

    ar = ['--accuraterip-server', f'{base}/ar']
    p = subprocess.run([madrip, 'rip', '-d', cue, '-o', work, *ar,
                        '-n', '%tracknumber%[ - %title%]',
                        '-M', server_option, '-M', 'musicbrainz:interval=0',
                        '-T', 'COMMENT=from -T'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    assert p.stderr.count('AccurateRip: accurate, confidence 9 (v2) + 0 '
                          '(v1) of 9') == 3, p.stderr
    assert 'AccurateRip: 3 of 3 tracks accurate' in p.stderr, p.stderr
    names = sorted(os.listdir(work))
    assert names == ['01 - First Track.flac', '02 - Second Track.flac',
                     '03 - Third_ Track_.flac'], names
    if metaflac:
        tags = subprocess.run(
            [metaflac, '--export-tags-to=-',
             os.path.join(work, '01 - First Track.flac')],
            capture_output=True, check=True, text=True,
            encoding='utf-8', env=TOOL_ENV).stdout.splitlines()
        for want in ('TITLE=First Track', 'ALBUM=Noise Café',
                     'ARTIST=A. Singer feat. Ms. Guest',
                     'MUSICBRAINZ_DISCID=KG.NY06lnFMeS7Ks1mw0UPzgJX4-',
                     'TRACKTOTAL=3', 'COMMENT=from -T',
                     # The disc's own ISRC wins over MusicBrainz's.
                     'ISRC=GBAYE2600001'):
            assert want in tags, (want, tags)
        assert 'ISRC=GBAYE2600099' not in tags, tags

    # A close TOC alone is not used without --release.
    out2 = os.path.join(work, 'close')
    p = subprocess.run([madrip, 'rip', '-d', cue, '-o', out2, '-t', '1',
                        '-n', '%tracknumber%[ - %title%]',
                        '--accuraterip-server', f'{base}/unknown-ar',
                        '-m', 'musicbrainz',
                        '-M', f'musicbrainz:server={base}/toc',
                        '-M', 'musicbrainz:interval=0'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    assert 'only close ones' in p.stderr, p.stderr
    assert 'AccurateRip does not know this disc yet' in p.stderr, p.stderr
    assert os.listdir(out2) == ['01.flac'], os.listdir(out2)
    p = subprocess.run([madrip, 'rip', '-q', '-d', cue, '-o', out2, '-t', '1',
                        '-n', '%tracknumber%[ - %title%]',
                        '--accuraterip-server', f'{base}/unknown-ar',
                        '-m', 'musicbrainz', '--release', '1',
                        '-M', f'musicbrainz:server={base}/toc',
                        '-M', 'musicbrainz:interval=0'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    assert '01 - One.flac' in os.listdir(out2), os.listdir(out2)

    # A provider that fails does not stop the rip.
    out3 = os.path.join(work, 'failing')
    p = subprocess.run([madrip, 'rip', '-d', cue, '-o', out3, '-t', '2',
                        '-n', '%tracknumber%[ - %title%]',
                        '--accuraterip-server', f'{base}/unknown-ar',
                        '-M', f'musicbrainz:server={base}/error',
                        '-M', 'musicbrainz:interval=0'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    assert 'going on without it' in p.stderr, p.stderr
    # CD-Text, the next provider, gave the names.
    assert os.listdir(out3) == ['02 - Second.flac'], os.listdir(out3)

    # Usage errors.
    for args in (['-m', 'nope'], ['--release', '9'],
                 ['-M', 'musicbrainz:colour=red'], ['-M', 'bad']):
        p = subprocess.run([madrip, 'rip', '-d', cue, '-o', out3,
                            '--accuraterip-server', f'{base}/unknown-ar',
                            '-M', f'musicbrainz:server={base}/exact',
                            '-M', 'musicbrainz:interval=0', *args],
                           capture_output=True, text=True)
        assert p.returncode == 2, (args, p.returncode, p.stderr)

    server.shutdown()
    shutil.rmtree(work)


if __name__ == '__main__':
    main()
