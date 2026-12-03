"""Analyse a blit log (ri_headless --blitlog/--displog): classify draw calls, map destinations to screen
positions, and summarise tile/sprite usage. Metadata only - no graphics are extracted here."""
import sys, collections
blits = [l.split() for l in open(sys.argv[1])]
disp = {int(p[0]): [int(x, 16) for x in p[1:]] for p in (l.split() for l in open(sys.argv[2]))}
LF = {0xca: 'cookie-cut (masked sprite)', 0xf0: 'copy A->D', 0xcc: 'copy B->D', 0xaa: 'copy C->D', 0x00: 'clear',
      0x0a: 'clear under mask', 0xfa: 'OR (A|C)', 0x3a: 'XOR-ish', 0xe2: 'B|A&C'}
kinds = collections.Counter(); sizes = collections.defaultdict(collections.Counter)
callers = collections.defaultdict(collections.Counter); sources = collections.defaultdict(set)
dest_regions = collections.Counter(); per_frame = collections.Counter()
bufs = collections.Counter(tuple(v) for v in disp.values())
screen_bases = sorted(set(v[0] for v in disp.values()))
for p in blits:
    fr = int(p[0]); pc = p[1]; con0 = int(p[2], 16); con1 = int(p[3], 16); w, h = int(p[4]), int(p[5])
    apt, bpt, cpt, dpt = (int(x, 16) for x in p[6:10]); amod, bmod, cmod, dmod = (int(x) for x in p[10:14])
    use = ''.join(c for c, bit in zip('ABCD', (0x800, 0x400, 0x200, 0x100)) if con0 & bit)
    lf = con0 & 0xff
    k = '%-24s %s' % (LF.get(lf, 'minterm %02x' % lf), use)
    kinds[k] += 1; per_frame[fr] += 1
    sizes[k][(w * 16, h, dmod)] += 1
    callers[k][pc] += 1
    src = apt if 'A' in use and lf != 0xca else bpt if 'B' in use else apt
    if 'A' in use or 'B' in use: sources[k].add(src)
    dest_regions[dpt >> 12] += 1
print('blits: %d over %d frames, %.1f per frame (max %d)' % (len(blits), len(per_frame), len(blits) / max(1, len(per_frame)), max(per_frame.values())))
print('\ndistinct bitplane pointer sets used by the display:', len(bufs))
for b, n in bufs.most_common(6): print('   BPL1..4 = %s  (%d frames)  plane stride %s' % (' '.join('%x' % x for x in b), n, ' '.join(str(b[i + 1] - b[i]) for i in range(3))))
print('\ndraw-call kinds:')
for k, n in kinds.most_common():
    print('  %6d  %s   callers: %s   distinct sources: %d' % (n, k, ' '.join('$%s' % c for c, _ in callers[k].most_common(4)), len(sources[k])))
    for (pw, ph, dm), m in sizes[k].most_common(5): print('            %4d x %-4d rows (dest modulo %4d)  x%d' % (pw, ph, dm, m))
print('\ndestination memory (4 KB pages, top):', ' '.join('$%x000:%d' % (pg, n) for pg, n in dest_regions.most_common(10)))
