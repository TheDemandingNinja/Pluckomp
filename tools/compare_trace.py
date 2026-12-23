"""Compare traces of the measurement mode (runtime/measure.c, PLUCKOMP_MEASURE), usually one per frame rate.

    python tools/compare_trace.py REFERENCE OTHER...           # the jump onto Oatchi, one column per trace
    python tools/compare_trace.py --actors REFERENCE OTHER...  # where each traced actor is, against the reference
    python tools/compare_trace.py --jumps TRACE...             # every jump

A jump runs from the state's enter to its exit (main+0x89c1c18). Distances are in Unreal units (cm), times in seconds
of game time. "vertical pull" is the change of the vertical velocity between the first and the last update by the
time between them: -980 when the jump falls as the solver assumes. The state ends by putting the jumper on Oatchi's
back in one frame, wherever it is: "short before the snap" is the horizontal distance to the target actor's origin one
update before that, "snap" how far that frame moves the jumper, and "distance covered" leaves it out. "on Oatchi" counts
the jumps after which the jumper rides him; one that fails is tried again, so more jumps than jumpers means failures.
"""
import argparse
import bisect
import csv
import math
import statistics as st
from collections import defaultdict

RIDING = ('89c1d18', '891b2d0')   # vtables of the riding states: a Pikmin's, the captain's
NUM = ('time', 'x', 'y', 'z', 'vx', 'vy', 'vz', 'tx', 'ty', 'tz')


def load(path):
    rows = []
    with open(path, newline='') as f:
        for r in csv.DictReader(f):
            if r['tz'] is None:
                continue   # the last line of a run that ended while writing
            for k in NUM:
                r[k] = float(r[k])
            r['ticks'], r['result'] = int(r['ticks']), int(r['result'])
            rows.append(r)
    return rows


def flat(a, b):
    return math.hypot(a['x'] - b['x'], a['y'] - b['y'])


def jumps(rows):
    ai = defaultdict(list)
    for r in rows:
        if r['kind'] == 'ai':
            ai[r['actor']].append(r)
    times = {a: [r['time'] for r in v] for a, v in ai.items()}
    out, now = [], {}
    for r in rows:
        k, a = r['kind'], r['actor']
        if k == 'jump-enter':
            now[a] = [r]
        elif k in ('jump-update', 'jump-contact') and a in now:
            now[a].append(r)
        elif k == 'jump-exit' and a in now:
            e = now.pop(a)
            up = [x for x in e if x['kind'] == 'jump-update']
            first, dt = e[0], r['time'] - e[0]['time']
            j = {'start': first['time'], 'actor': a, 'duration': dt, 'updates': len(up),
                 'distance to go': math.hypot(first['tx'] - first['x'], first['ty'] - first['y']),
                 'distance covered': flat(up[-2], first) if len(up) > 1 else 0.0,
                 'height gained': max(x['z'] for x in e + [r]) - first['z'],
                 'contacts': sum(x['kind'] == 'jump-contact' for x in e),
                 'short before the snap': None, 'snap': None,
                 'target speed': 0.0, 'vertical pull': None, 'before': None, 'after': None}
            if dt > 0:
                j['target speed'] = math.hypot(r['tx'] - first['tx'], r['ty'] - first['ty']) / dt
            if len(up) > 1:
                p = up[-2]
                j['short before the snap'] = math.hypot(p['tx'] - p['x'], p['ty'] - p['y'])
                j['snap'] = math.dist((p['x'], p['y'], p['z']), (up[-1]['x'], up[-1]['y'], up[-1]['z']))
            fly = up[1:-1]
            if len(fly) > 2:
                j['vertical pull'] = (fly[-1]['vz'] - fly[0]['vz']) / (fly[-1]['time'] - fly[0]['time'])
            if a in ai:
                i = bisect.bisect_left(times[a], first['time']) - 1
                j['before'] = ai[a][i]['state'] if i >= 0 else None
                i = bisect.bisect_right(times[a], r['time'])
                after = [x['state'] for x in ai[a][i:bisect.bisect_right(times[a], r['time'] + 0.1)]]
                j['after'] = next((s for s in after if s in RIDING), after[-1] if after else None)
            out.append(j)
    return out


def spread(v):
    return f'{st.mean(v):8.2f} +-{st.pstdev(v):6.2f}' if v else '       -        '


def table(names, sets):
    print(f'{"":24}' + ''.join(f'{n[-20:]:>22}' for n in names))
    print(f'{"jumps":24}' + ''.join(f'{len(s):22d}' for s in sets))
    print(f'{"on Oatchi":24}' + ''.join(f'{sum(j["after"] in RIDING for j in s):22d}' for s in sets))
    for k in ('duration', 'updates', 'distance to go', 'distance covered', 'height gained', 'vertical pull',
              'short before the snap', 'snap', 'contacts', 'target speed'):
        print(f'{k:24}' + ''.join(f'{spread([j[k] for j in s if j[k] is not None]):>22}' for s in sets))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--jumps', action='store_true', help='list every jump')
    p.add_argument('--actors', action='store_true', help='compare positions over time')
    p.add_argument('--from', dest='t0', type=float, default=0, help='only jumps that start from this time on')
    p.add_argument('--to', dest='t1', type=float, default=1e9, help='and before this one')
    p.add_argument('traces', nargs='+')
    a = p.parse_args()
    data = [load(t) for t in a.traces]
    if a.actors:
        # Actors have no name that lasts from run to run, so only classes with one actor are compared
        def tracks(rows):
            t = defaultdict(lambda: defaultdict(list))
            for r in rows:
                if r['kind'] == 'ai' and a.t0 <= r['time'] < a.t1:
                    t[r['class']][r['actor']].append(r)
            return {c: next(iter(v.values())) for c, v in t.items() if len(v) == 1}
        ref = tracks(data[0])
        for path, rows in zip(a.traces[1:], data[1:]):
            other = tracks(rows)
            for c in sorted(ref.keys() & other.keys()):
                ts = [r['time'] for r in other[c]]
                d = []
                for r in ref[c]:
                    i = bisect.bisect_left(ts, r['time'] - 1e-4)
                    if i < len(ts) and abs(ts[i] - r['time']) < 0.002:
                        o = other[c][i]
                        d.append((math.dist((r['x'], r['y'], r['z']), (o['x'], o['y'], o['z'])), r['time']))
                if d:
                    print(f'{path}: {c}: apart {st.mean(x for x, _ in d):.2f} on average, {max(d)[0]:.2f} at most '
                          f'(at {max(d)[1]:.2f} s), over {len(d)} samples')
        return
    sets = [[j for j in jumps(rows) if a.t0 <= j['start'] < a.t1] for rows in data]
    if a.jumps:
        for n, s in zip(a.traces, sets):
            print(n)
            for j in s:
                print('  ' + ', '.join(f'{k} {v:.2f}' if isinstance(v, float) else f'{k} {v}' for k, v in j.items()))
        return
    table([t.replace('\\', '/').removesuffix('/trace.csv') for t in a.traces], sets)


if __name__ == '__main__':
    main()
