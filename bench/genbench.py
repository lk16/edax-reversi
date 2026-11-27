#!/usr/bin/env python3
"""Generate an OBF benchmark set of early-midgame positions (12-30 discs).

The problem files shipped with edax all sit at 34-58 discs, i.e. the endgame
end of the board.  The workload we tune for searches positions with 12-30
discs, so we build our own set here: play pseudo-random games from the start
position and emit every position whose disc count hits one of the targets.

Usage: genbench.py OUTFILE [SEED] [GAMES]

Output lines are OBF without a solution field (`<board> <colour>;`), which
edax accepts for -solve; it simply has nothing to compare against, so a
-solve run over this file reports moves and scores but never "bad move".
"""
import random
import sys

DIRS = [(-1, -1), (-1, 0), (-1, 1), (0, -1), (0, 1), (1, -1), (1, 0), (1, 1)]


def initial():
    b = [['-'] * 8 for _ in range(8)]
    b[3][3] = b[4][4] = 'O'
    b[3][4] = b[4][3] = 'X'
    return b


def flips(b, r, c, me):
    """Squares flipped by playing `me` at (r, c); empty list means illegal."""
    if b[r][c] != '-':
        return []
    opp = 'O' if me == 'X' else 'X'
    out = []
    for dr, dc in DIRS:
        line = []
        rr, cc = r + dr, c + dc
        while 0 <= rr < 8 and 0 <= cc < 8 and b[rr][cc] == opp:
            line.append((rr, cc))
            rr += dr
            cc += dc
        if line and 0 <= rr < 8 and 0 <= cc < 8 and b[rr][cc] == me:
            out.extend(line)
    return out


def moves(b, me):
    out = []
    for r in range(8):
        for c in range(8):
            f = flips(b, r, c, me)
            if f:
                out.append((r, c, f))
    return out


def obf(b, me):
    return ''.join(b[r][c] for r in range(8) for c in range(8)) + ' ' + me + ';'


def main():
    out_path = sys.argv[1]
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 20261127
    games = int(sys.argv[3]) if len(sys.argv) > 3 else 40
    # One position per (game, disc count) target; spread targets over 12-30 so
    # the set covers the whole range the workload sees.
    targets = list(range(12, 31, 2))
    rng = random.Random(seed)

    seen = set()
    lines = []
    for g in range(games):
        want = targets[g % len(targets)]
        b, me = initial(), 'X'
        while True:
            ms = moves(b, me)
            if not ms:
                me = 'O' if me == 'X' else 'X'
                if not moves(b, me):
                    break
                continue
            discs = sum(1 for r in range(8) for c in range(8) if b[r][c] != '-')
            if discs == want:
                key = obf(b, me)
                if key not in seen:
                    seen.add(key)
                    lines.append(key)
                break
            r, c, f = rng.choice(ms)
            b[r][c] = me
            for fr, fc in f:
                b[fr][fc] = me
            me = 'O' if me == 'X' else 'X'

    with open(out_path, 'w') as fh:
        fh.write('\n'.join(lines) + '\n')
    print('%s: %d positions' % (out_path, len(lines)))


if __name__ == '__main__':
    main()
