#!/usr/bin/env python3
"""inside.py: Droidmony Tools (harmony/), which the app fetches from the repository when the user wants it.

HUAWEI's tools are needed to compile it and GitHub does not have them. So harmony/build.sh compiles it on a Mac into tools/inside.zip: the parts of the package, without a version, and as the file's comment the sources they were made from (git's tree of harmony/).
The same sources give the same file, on any computer with the same DevEco Studio.

  keep HAP         what was compiled becomes tools/inside.zip
  tell             tells the app which one belongs to it: the commit it is in, and its checksum
  known            are the parts those of harmony/ as it is here?
"""
import hashlib, io, json, os, subprocess, sys, tempfile, zipfile

os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
PARTS = 'tools/inside.zip'; CI = os.environ.get('GITHUB_ACTIONS')
def end(s): sys.exit(('::error::' if CI else '') + s)
def git(*a, **e): return subprocess.run(['git', *a], check=True, capture_output=True, text=True, env={**os.environ, **e}).stdout.strip()

def tree():
    with tempfile.TemporaryDirectory() as d: # an index of its own: also what is not committed yet counts
        e = {'GIT_INDEX_FILE': os.path.join(d, 'index')}; git('add', 'harmony', **e); return git('write-tree', '--prefix=harmony/', **e)

def stale():
    t = tree()
    with zipfile.ZipFile(PARTS) as z: return None if z.comment.decode() == t else f'{PARTS} is not made from harmony/ as it is here ({t}): run sh harmony/build.sh (docs/building.md)'

def write(entries, comment=''): # always the same bytes for the same content
    b = io.BytesIO()
    with zipfile.ZipFile(b, 'w', zipfile.ZIP_STORED) as z:
        z.comment = comment.encode()
        for n, x in entries: z.writestr(zipfile.ZipInfo(n, (2026, 1, 1, 0, 0, 0)), x)
    return b.getvalue()

def read(b):
    with zipfile.ZipFile(io.BytesIO(b)) as z: return [(i.filename, z.read(i)) for i in z.infolist()]

def put(path, b):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + '.new', 'wb') as f: f.write(b)
    os.replace(path + '.new', path)

def tell(): # assets/tools.json, for shared/src/jvmMain/kotlin/Tools.kt
    if os.path.exists('build/assets/harmony.hap'): os.remove('build/assets/harmony.hap') # from when it was in the app
    s = stale(); b = open(PARTS, 'rb').read(); at = git('log', '-1', '--format=%H', '--', PARTS)
    if s: print(('::warning::' if CI else '') + s, file=sys.stderr)
    if subprocess.run(['git', 'diff', '--quiet', 'HEAD', '--', PARTS]).returncode: print(f'{PARTS} is not committed yet: this app will not find it on GitHub', file=sys.stderr)
    put('build/assets/tools.json', json.dumps({'at': at, 'sum': hashlib.sha256(b).hexdigest(), 'size': len(b)}).encode()); print(f'Droidmony Tools: {at[:7]}, {len(b)} bytes')

c, *a = sys.argv[1:] or ['']
if c == 'keep': put(PARTS, write(read(open(a[0], 'rb').read()), tree()))
elif c == 'tell': tell()
elif c == 'known':
    s = stale()
    if s: end(s)
else: sys.exit(__doc__)
