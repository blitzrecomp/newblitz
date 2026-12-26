#!/usr/bin/env python3
"""Sum up an Instruments Time Profiler export: tools/perf/prof.py <time-profile.xml> [thread-name-part]
By thread; then, for the whole app or the threads whose name has the part, self time and inclusive time by function."""
import sys, collections, xml.etree.ElementTree as ET
root = ET.parse(sys.argv[1]).getroot(); want = sys.argv[2] if len(sys.argv) > 2 else None
ids = {}
def r(e):
    if e is None: return None
    if e.get('ref'): return ids.get(e.get('ref'))
    return e
for e in root.iter():
    if e.get('id'): ids[e.get('id')] = e
thr = collections.Counter(); own = collections.Counter(); inc = collections.Counter(); tot = 0
times = []
for row in root.iter('row'):
    t = r(row.find('thread')); w = r(row.find('weight')); b = r(row.find('tagged-backtrace')); st = r(row.find('sample-time'))
    if b is not None and b.find('backtrace') is not None: b = r(b.find('backtrace'))
    if st is not None: times.append(int(st.text))
    ms = int(w.text) / 1e6; name = t.get('fmt').split(' 0x')[0] if t is not None else '?'
    import re
    name = re.sub(r'^\[Game\].*', '[Game]', name); thr[name] += ms
    if want and want not in name: continue
    tot += ms; fr = [r(f) for f in b.findall('frame')] if b is not None else []
    names = [f.get('name') for f in fr if f is not None]
    if names: own[names[0]] += ms
    for n in set(names): inc[n] += ms
secs = (max(times) - min(times)) / 1e9
print(f'{secs:.1f} s, {sum(thr.values())/secs:.0f} ms/s on CPU')
for n, m in thr.most_common(22): print(f'  {m/secs:7.2f} ms/s  {n[:90]}')
print('-- self'); [print(f'  {m/secs:7.2f}  {n[:130]}') for n, m in own.most_common(45)]
print('-- inclusive'); [print(f'  {m/secs:7.2f}  {n[:130]}') for n, m in inc.most_common(75)]
