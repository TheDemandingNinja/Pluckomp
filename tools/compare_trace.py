"""Compare traces of the measurement mode (runtime/measure.c, PLUCKOMP_MEASURE), usually one per frame rate.

    python tools/compare_trace.py REFERENCE OTHER...           # the jump onto Oatchi, one column per trace
    python tools/compare_trace.py --actors REFERENCE OTHER...  # where each traced actor is, against the reference
    python tools/compare_trace.py --jumps TRACE...             # every jump
    python tools/compare_trace.py --counters TRACE...          # how fast the game's frame counters run
    python tools/compare_trace.py --states 30A 30B OTHER...    # every AI state against two runs at 30 fps
    python tools/compare_trace.py --camera REFERENCE OTHER...  # the view, second by second
    python tools/compare_trace.py --sequences REFERENCE OTHER...   # how fast cutscenes run

A jump runs from the state's enter to its exit (main+0x89bfc18). Distances are in Unreal units (cm), times in seconds
of game time. "vertical pull" is the change of the vertical velocity between the first and the last update by the
time between them: -980 when the jump falls as the solver assumes. The state ends by putting the jumper on Oatchi's
back in one frame, wherever it is: "short before the snap" is the horizontal distance to the target actor's origin one
update before that, "snap" how far that frame moves the jumper, and "distance covered" leaves it out. "on Oatchi" counts
the jumps after which the jumper rides him; one that fails is tried again, so more jumps than jumpers means failures.

--counters shows the counters that step by the frame's pulse (recomp/patches.py), which should run alike at every rate:
"state ticks per s", over the states that lasted a second or more; "contact to airborne", from an actor's last frame on
the ground to the one in which the game takes it for airborne (3 frames counted); "enter to 6 ticks", the time a jump
onto Oatchi ignores contacts for.

--states finds what else depends on the rate. For each class and AI state (its vtable in main) it shows the visits, the
seconds all of them took, how long one lasts, and how fast the actor moves and climbs or falls in it, from positions
1/30 s apart. The first two traces are two runs at 30 fps. A "!" marks a value further from theirs than they are from
each other, than twice its standard error and than a tenth. Actors that go another way for once can cause one too:
repeat the run before looking for the code. --all lists the states without a mark as well.

--camera shows for each second how far the view is from the reference's at the same time, at most: its place, its
direction in degrees and its field of view. The other trace is read between its frames, so the rates need no common ones.

--sequences shows for each level sequence that ran how many seconds of it went by per second of game time (its play rate, so
1 for most), how long it ran and the most its place is off the reference's at the same time after its start.
"""
import argparse
import bisect
import csv
import math
import statistics as st
from collections import defaultdict

# Vtables of the riding states, a Pikmin's and the captain's. Written as main+0x... so that tools/port_addresses.py finds them.
RIDING = tuple(a.removeprefix('main+0x') for a in ('main+0x89bfd18', 'main+0x89192d0'))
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


AIRBORNE = 3         # frames without ground contact from which the game takes an actor for airborne
CONTACT_TICKS = 6    # updates for which the jump ignores contacts


def counters(rows):
    rate, air, window = [], [], []
    state, ground, enter = {}, {}, {}

    def ended(first, last):
        if last['time'] - first['time'] >= 1:
            rate.append((last['ticks'] - first['ticks']) / (last['time'] - first['time']))

    for r in rows:
        a = r['actor']
        if r['kind'] == 'ai':
            first, last = state.get(a, (None, None))
            if first and last['state'] == r['state'] and r['ticks'] >= last['ticks']:
                state[a] = first, r
            else:
                if first:
                    ended(first, last)
                state[a] = r, r
            if int(r['air']) == 0:
                ground[a] = r['time']
            elif int(r['air']) >= AIRBORNE and a in ground:
                air.append(r['time'] - ground.pop(a))
        elif r['kind'] == 'jump-enter':
            enter[a] = r['time']
        elif r['kind'] == 'jump-exit':
            enter.pop(a, None)
        elif r['kind'] == 'jump-update' and r['ticks'] >= CONTACT_TICKS and a in enter:
            window.append(r['time'] - enter.pop(a))
    for first, last in state.values():
        ended(first, last)
    return {'state ticks per s': rate, 'contact to airborne': air, 'enter to 6 ticks': window}


def counter_table(names, sets):
    print(f'{"":22}' + ''.join(f'{n[-30:]:>32}' for n in names))
    for k in sets[0]:
        print(f'{k:22}' + ''.join(f'{f"{st.mean(s[k]):.3f} ({min(s[k]):.3f}-{max(s[k]):.3f}) n={len(s[k])}" if s[k] else "-":>32}'
                                  for s in sets))


SAMPLE = 1 / 30      # s between the positions --states measures speeds from, whatever the rate


def visits(rows):
    """{(class, state): [(seconds, speed, vertical speed)]}, a visit cut off by the trace's start or end left out"""
    out, now, begun = defaultdict(list), {}, set()

    def ended(v, t):
        path, up, a = 0.0, 0.0, v[0]
        for r in v[1:]:
            if r['time'] - a['time'] > SAMPLE - 1e-4:
                path, up, a = path + flat(r, a), up + abs(r['z'] - a['z']), r
        span = a['time'] - v[0]['time']
        out[v[0]['class'], v[0]['state']].append((t - v[0]['time'], path / span if span else None, up / span if span else None))

    for r in rows:
        if r['kind'] != 'ai':
            continue
        v = now.get(r['actor'])
        if v and v[0]['state'] == r['state'] and r['ticks'] >= v[-1]['ticks']:
            v.append(r)
            continue
        if v and r['actor'] in begun:
            ended(v, r['time'])
        if v:
            begun.add(r['actor'])
        now[r['actor']] = [r]
    return out


def state_table(names, sets, everything):
    marks = 0
    print(f'{"":30}' + ''.join(f'{n[-34:]:>40}' for n in names))
    print(f'{"class, state":30}' + f'{"visits   total s  s each  speed  climb":>40}' * len(names))
    for key in sorted(set().union(*sets), key=lambda k: (k[0], -sum(x[0] for x in sets[0].get(k, [])))):
        cols, marked = [], False
        for s in sets:
            v, cell = s.get(key, []), []
            for i, floor in ((0, 1 / 30), (1, 5), (2, 5)):
                mine = [x[i] for x in v if x[i] is not None]
                ref = [[x[i] for x in t.get(key, []) if x[i] is not None] for t in sets[:2]]
                both, bad = ref[0] + ref[1], False
                if mine and ref[0] and ref[1] and s is not sets[0] and s is not sets[1]:
                    m = st.mean(both)
                    err = math.sqrt(st.pvariance(mine) / len(mine) + st.pvariance(both) / len(both))
                    bad = abs(st.mean(mine) - m) > max(2 * err, abs(st.mean(ref[0]) - st.mean(ref[1])), abs(m) / 10, floor)
                marked |= bad
                marks += bad
                cell.append((f'{st.mean(mine):.{2 if i == 0 else 0}f}' if mine else '-') + ('!' if bad else ' '))
            cols.append(f'{len(v):6d} {sum(x[0] for x in v):9.2f} {cell[0]:>8}{cell[1]:>7}{cell[2]:>7}')
        if marked or everything:
            print(f'{key[0][:20] + " " + key[1]:30}' + ''.join(f'{c:>40}' for c in cols))
    print(f'{marks} marked')


def view(rows):
    return [r for r in rows if r['kind'] == 'cam']


def turn(a, b):
    return (b - a + 180) % 360 - 180


def view_at(rows, times, t):
    """The view at time t, between the frames around it: place, angles, field of view"""
    i = min(max(bisect.bisect_left(times, t), 1), len(rows) - 1)
    a, b = rows[i - 1], rows[i]
    f = min(max((t - a['time']) / (b['time'] - a['time']), 0), 1)
    return ([a[k] + (b[k] - a[k]) * f for k in 'xyz'] + [a[k] + turn(a[k], b[k]) * f for k in ('vx', 'vy', 'vz')]
            + [(a['result'] + (b['result'] - a['result']) * f) / 1000])


def camera_table(names, sets):
    ref, rest = sets[0], sets[1:]
    print(f'{"second":8}' + ''.join(f'{n[-24:]:>28}' for n in names[1:]))
    print(f'{"":8}' + f'{"place  angle    fov":>28}' * len(rest))
    worst = [[defaultdict(float) for _ in range(3)] for _ in rest]
    for w, rows in zip(worst, rest):
        times = [r['time'] for r in rows]
        for r in ref:
            if len(rows) < 2 or r['time'] > times[-1]:
                break
            v, sec = view_at(rows, times, r['time']), int(r['time'])
            gap = (math.dist(v[:3], (r['x'], r['y'], r['z'])),
                   max(abs(turn(r['vx'], v[3])), abs(turn(r['vy'], v[4])) * math.cos(math.radians(r['vx'])), abs(turn(r['vz'], v[5]))),
                   abs(v[6] - r['result'] / 1000))
            for k, g in zip(w, gap):
                k[sec] = max(k[sec], g)
    for sec in sorted(set().union(*(w[0].keys() for w in worst))):
        print(f'{sec:<8}' + ''.join(f'{w[0][sec]:14.1f} {w[1][sec]:6.2f} {w[2][sec]:6.2f}' for w in worst))
    print(f'{"mean":8}' + ''.join(f'{st.mean(w[0].values()):14.1f} {st.mean(w[1].values()):6.2f} {st.mean(w[2].values()):6.2f}'
                                  if w[0] else f'{"-":>28}' for w in worst))


def sequences(rows):
    """[(class, [(seconds since its start, seconds of the sequence)])] in the order they began, still ones left out"""
    runs = defaultdict(list)
    for r in rows:
        if r['kind'] == 'seq':
            runs[r['class'], r['actor']].append((r['time'], r['x']))
    out = []
    for (cls, _), v in runs.items():
        i = next((i for i in range(1, len(v)) if v[i][1] != v[i - 1][1]), None)
        j = next((j for j in range(len(v) - 1, 0, -1) if v[j][1] != v[j - 1][1]), None)
        if i is not None and v[j][0] - v[i - 1][0] >= 0.5:
            out.append((v[i - 1][0], cls, [(t - v[i - 1][0], x) for t, x in v[i - 1:j + 1]]))
    return [(c, v) for _, c, v in sorted(out)]


def sequence_table(names, sets):
    for n, s in zip(names, sets):
        print(n)
        for i, (cls, v) in enumerate(s):
            off, r = '', sets[0][i][1] if i < len(sets[0]) else None
            if r and s is not sets[0] and len(r) > 1:
                ts, gaps = [t for t, _ in r], []
                for t, x in v:
                    k = bisect.bisect_left(ts, t)
                    if 0 < k < len(r):
                        (t0, x0), (t1, x1) = r[k - 1], r[k]
                        gaps.append(abs(x - x0 - (x1 - x0) * (t - t0) / (t1 - t0)))
                # a jump of the sequence is a large gap for one frame, so the median says more than the largest
                if gaps:
                    off = f', {st.median(gaps):.3f} s off in the middle, {max(gaps):.3f} at most'
            print(f'  {cls[:40]:40} {(v[-1][1] - v[0][1]) / v[-1][0]:7.4f} per s over {v[-1][0]:6.2f} s{off}')


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--jumps', action='store_true', help='list every jump')
    p.add_argument('--actors', action='store_true', help='compare positions over time')
    p.add_argument('--counters', action='store_true', help="how fast the game's frame counters run")
    p.add_argument('--states', action='store_true', help='compare every AI state with two runs at 30 fps')
    p.add_argument('--camera', action='store_true', help='compare the view over time')
    p.add_argument('--sequences', action='store_true', help='how fast cutscenes run')
    p.add_argument('--all', action='store_true', help='with --states, also the states that match')
    p.add_argument('--from', dest='t0', type=float, default=0, help='only jumps that start from this time on')
    p.add_argument('--to', dest='t1', type=float, default=1e9, help='and before this one')
    p.add_argument('traces', nargs='+')
    a = p.parse_args()
    data = [load(t) for t in a.traces]
    short = [t.replace('\\', '/').removesuffix('/trace.csv') for t in a.traces]
    if a.counters:
        counter_table(short, [counters([r for r in rows if a.t0 <= r['time'] < a.t1]) for rows in data])
        return
    if a.camera:
        camera_table(short, [view([r for r in rows if a.t0 <= r['time'] < a.t1]) for rows in data])
        return
    if a.sequences:
        sequence_table(short, [sequences(rows) for rows in data])
        return
    if a.states:
        if len(data) < 3:
            p.error('--states needs two traces at 30 fps and one or more others')
        state_table(short, [visits([r for r in rows if a.t0 <= r['time'] < a.t1]) for rows in data], a.all)
        return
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
    table(short, sets)


if __name__ == '__main__':
    main()
