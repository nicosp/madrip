#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run a command with test_metadata.py's fake MusicBrainz, AccurateRip and
Cover Art Archive server up, its address in MADRIP_TEST_SERVER: for the
window's tests of what they fetch.

  with_servers.py DATA_DIR DISC.bin COMMAND [ARG...]
"""

import http.server
import importlib.util
import json
import os
import subprocess
import sys
import threading


def main():
    data, bin_path, command = sys.argv[1], sys.argv[2], sys.argv[3:]
    spec = importlib.util.spec_from_file_location(
        'test_metadata', os.path.join(os.path.dirname(__file__),
                                      'test_metadata.py'))
    tm = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(tm)
    with open(os.path.join(data, 'mb-discid.json'), encoding='utf-8') as f:
        exact = f.read()
    with open(os.path.join(data, 'mb-toc.json'), encoding='utf-8') as f:
        toc = f.read()
    json.loads(exact)
    json.loads(toc)
    with open(bin_path, 'rb') as f:
        disc = f.read()
        tm.Handler.data = {'exact': exact, 'toc': toc, 'dbar': tm.dbar(disc),
                           'bin': disc}
    with open(os.path.join(data, 'ctdb-meta.xml'), 'rb') as f:
        tm.Handler.data['ctdbmeta'] = f.read()
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), tm.Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    env = dict(os.environ)
    env['MADRIP_TEST_SERVER'] = f'http://127.0.0.1:{server.server_address[1]}'
    sys.exit(subprocess.run(command, env=env).returncode)


if __name__ == '__main__':
    main()
