#!/usr/bin/env python3
"""our-mtimes.py SRC PATCHES STATE: dates for the files this repository changes.

sync-source.sh gives every source file one old date, so that ninja takes a restored out/ as up
to date. A file of ours that changed since then would be missed. STATE remembers each one's
hash and date: unchanged keeps its date, changed (or no longer patched) gets the present one.
"""
import hashlib, json, os, sys, time

src, patches, state = sys.argv[1:]
OLD = 946684800
files = set()
for top in ("device/apple/n41", "vendor/n41-mesa"):
    for d, _, names in os.walk(os.path.join(src, top)):
        files |= {os.path.relpath(os.path.join(d, n), src) for n in names}
for d, _, names in os.walk(patches):
    for n in names:
        if n.endswith(".patch"):
            for line in open(os.path.join(d, n), errors="replace"):
                if line.startswith("+++ b/"):
                    files.add(os.path.join(os.path.relpath(d, patches), line[6:].split("\t")[0].strip()))
old = json.load(open(state)) if os.path.exists(state) else None
new, now = {}, int(time.time())
for f in sorted(files | set(old or {})):
    p = os.path.join(src, f)
    if not os.path.isfile(p):
        continue
    h = hashlib.sha256(open(p, "rb").read()).hexdigest()
    if old is None:
        t = OLD                      # nothing was built before
    elif f in old and old[f][0] == h:
        t = old[f][1]
    else:
        t = now
        print("changed since the last build:", f)
    os.utime(p, (t, t))
    new[f] = [h, t]
json.dump(new, open(state, "w"), indent=0)
