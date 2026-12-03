"""Minimal Amiga machine for tracing Rainbow Islands: chip RAM, stub custom chips, CIAs, HLE disk.
usage: amiga.py game_1000.bin Disk.1 OUTPREFIX [frames]"""
import sys, struct, collections, time
sys.path.insert(0, __file__.rsplit('/', 1)[0])
from cpu68k import CPU, CPUError
from hwscan import name as regname
from blitter import Blitter
from display import Display, DISPLAY_REGS

CHIP = 0x80000
FRAME = 141800          # PAL CPU cycles per frame
SCAN = FRAME // 313


class CIA:
    def __init__(self, nm):
        self.nm = nm
        self.pra = 0xff; self.prb = 0xff; self.ddra = 0; self.ddrb = 0
        self.ta = 0xffff; self.tb = 0xffff; self.la = 0xffff; self.lb = 0xffff
        self.cra = 0; self.crb = 0; self.icr = 0; self.mask = 0; self.sdr = 0; self.tod = 0

    def tick(self, e):        # e = elapsed E-clock ticks
        fired = False
        for t in 'ab':
            cr = self.cra if t == 'a' else self.crb
            if not cr & 1:
                continue
            v = getattr(self, 't' + t) - e
            if v < 0:
                self.icr |= 1 if t == 'a' else 2
                fired = True
                if cr & 8:      # one-shot
                    if t == 'a': self.cra &= ~1
                    else: self.crb &= ~1
                    v = getattr(self, 'l' + t)
                else:
                    v = v % (getattr(self, 'l' + t) + 1)    # continuous mode: reload from the latch and keep counting
            setattr(self, 't' + t, v)
        return fired and (self.icr & self.mask)

    def read(self, r):
        if r == 0: return self.pra
        if r == 1: return self.prb
        if r == 2: return self.ddra
        if r == 3: return self.ddrb
        if r == 4: return self.ta & 0xff
        if r == 5: return self.ta >> 8
        if r == 6: return self.tb & 0xff
        if r == 7: return self.tb >> 8
        if r in (8, 9, 10): return (self.tod >> (8 * (r - 8))) & 0xff
        if r == 12: return self.sdr
        if r == 13:
            v = self.icr | (0x80 if self.icr & self.mask else 0)
            self.icr = 0
            return v
        if r == 14: return self.cra
        if r == 15: return self.crb
        return 0

    def write(self, r, v):
        if r == 0: self.pra = (self.pra & ~self.ddra) | (v & self.ddra)
        elif r == 1: self.prb = v
        elif r == 2: self.ddra = v
        elif r == 3: self.ddrb = v
        elif r == 4: self.la = (self.la & 0xff00) | v
        elif r == 5:
            self.la = (self.la & 0xff) | (v << 8)
            if not self.cra & 1: self.ta = self.la
            if self.cra & 8: self.cra |= 1; self.ta = self.la
        elif r == 6: self.lb = (self.lb & 0xff00) | v
        elif r == 7:
            self.lb = (self.lb & 0xff) | (v << 8)
            if not self.crb & 1: self.tb = self.lb
            if self.crb & 8: self.crb |= 1; self.tb = self.lb
        elif r == 12: self.sdr = v
        elif r == 13:
            if v & 0x80: self.mask |= v & 0x7f
            else: self.mask &= ~v & 0x7f
        elif r == 14:
            if v & 0x10: self.ta = self.la
            self.cra = v & 0xef
        elif r == 15:
            if v & 0x10: self.tb = self.lb
            self.crb = v & 0xef


class Amiga:
    def __init__(self, image, disk, base=0x1000):
        self.mem = bytearray(CHIP)
        self.mem[base:base + len(image)] = image
        self.disk = disk
        self.base, self.end = base, base + len(image)
        self.custom = [0] * 0x100
        # state left by the main program's relocator at $E3A0 (INTENA=$C000, DMACON=$8200, colours cleared)
        self.intena = 0x4000; self.intreq = 0; self.dmacon = 0x0200; self.adkcon = 0
        self.ciaa = CIA('A'); self.ciab = CIA('B')
        self.ciaa.pra = 0xfc           # fire buttons released (bits 6,7 high), disk not ready etc.
        self.joy1 = 0; self.fire = False
        self.cpu = CPU(self)
        self.executed = bytearray(len(image))
        self.hw = collections.defaultdict(collections.Counter)    # reg -> Counter(pc)
        self.hwrw = collections.defaultdict(set)
        self.unmapped = collections.Counter()
        self.loads = []
        self.frame = 0
        self.last_e = 0
        self.kbq = []
        self.cop_pc = 0; self.cop_line = 0; self.cop_wait = -1; self.cop_halt = True; self.cop_count = 0
        self.in_copper = False
        self.copper_line = 0
        self.blitter = None
        self.display = None
        self.frame_start = 0
        self.render_cb = None

    # ----- bus -----
    def rb(self, a):
        a &= 0xffffff
        if a < CHIP: return self.mem[a]
        if 0xbfd000 <= a < 0xbff000: return self.cia_rw(a, None)
        if 0xdff000 <= a < 0xdff200:
            v = self.creg_read(a & 0x1fe)
            return (v >> 8) if not a & 1 else v & 0xff
        self.unmapped[('r', a & 0xfff000)] += 1
        return 0

    def rw(self, a):
        a &= 0xffffff
        if a < CHIP - 1: m = self.mem; return m[a] << 8 | m[a + 1]
        if 0xdff000 <= a < 0xdff200: return self.creg_read(a & 0x1fe)
        return self.rb(a) << 8 | self.rb(a + 1)

    def rl(self, a):
        a &= 0xffffff
        if a < CHIP - 3: m = self.mem; return m[a] << 24 | m[a + 1] << 16 | m[a + 2] << 8 | m[a + 3]
        return self.rw(a) << 16 | self.rw(a + 2)

    def wb(self, a, v):
        a &= 0xffffff
        if a < CHIP: self.mem[a] = v; return
        if 0xbfd000 <= a < 0xbff000: self.cia_rw(a, v); return
        if 0xdff000 <= a < 0xdff200:
            r = a & 0x1fe
            cur = self.custom[r >> 1]
            self.creg_write(r, (v << 8) | (cur & 0xff) if not a & 1 else (cur & 0xff00) | v); return
        self.unmapped[('w', a & 0xfff000)] += 1

    def ww(self, a, v):
        a &= 0xffffff
        if a < CHIP - 1: self.mem[a] = v >> 8; self.mem[a + 1] = v & 0xff; return
        if 0xdff000 <= a < 0xdff200: self.creg_write(a & 0x1fe, v); return
        self.wb(a, v >> 8); self.wb(a + 1, v & 0xff)

    def wl(self, a, v):
        a &= 0xffffff
        if a < CHIP - 3:
            m = self.mem; m[a] = v >> 24; m[a + 1] = (v >> 16) & 0xff; m[a + 2] = (v >> 8) & 0xff; m[a + 3] = v & 0xff; return
        self.ww(a, v >> 16); self.ww(a + 2, v & 0xffff)

    # ----- custom chips -----
    def log(self, addr, rw):
        n = regname(addr)
        pc = 'copper' if self.in_copper else self.cpu.pc_start
        self.hw[n][pc] += 1
        self.hwrw[n].add(rw)

    def creg_read(self, r):
        self.log(0xdff000 + r, 'r')
        c = self.cpu.cycles % FRAME
        line, hpos = divmod(c, SCAN)
        if r == 0x002: return (self.dmacon & 0x07ff) | 0x2000          # blitter idle, BZERO set
        if r == 0x004: return ((line >> 8) & 1) | 0x0000
        if r == 0x006: return ((line & 0xff) << 8) | ((hpos * 227 // SCAN) & 0xff)
        if r == 0x00a: return 0
        if r == 0x00c: return self.joy1
        if r == 0x010: return self.adkcon
        if r == 0x016: return 0xff00
        if r == 0x01c: return self.intena
        if r == 0x01e: return self.intreq
        return 0

    def creg_write(self, r, v):
        self.log(0xdff000 + r, 'w')
        self.custom[r >> 1] = v
        if r == 0x09a: self.intena = self.setclr(self.intena, v)
        elif r == 0x09c: self.intreq = self.setclr(self.intreq, v)
        elif r == 0x096: self.dmacon = self.setclr(self.dmacon, v)
        elif r == 0x09e: self.adkcon = self.setclr(self.adkcon, v)
        elif r == 0x058:                     # BLTSIZE: blit completes instantly
            if self.blitter: self.blitter.run(self.custom)
            self.intreq |= 0x40
        if self.display and r in DISPLAY_REGS:
            line = self.copper_line if self.in_copper else (self.cpu.cycles - self.frame_start) // SCAN
            self.display.write(line, r, v, self.dmacon)

    @staticmethod
    def setclr(cur, v):
        return (cur | (v & 0x7fff)) if v & 0x8000 else (cur & ~v & 0x7fff)

    def cia_rw(self, a, v):
        if a & 1:
            cia, r = self.ciaa, (a >> 8) & 15
            if 0xbfe001 > a or a >= 0xbff000: cia = None
        else:
            cia, r = self.ciab, (a >> 8) & 15
        if cia is None:
            return 0
        self.log(a & 0xffff0f if False else (0xbfe001 + (r << 8) if cia is self.ciaa else 0xbfd000 + (r << 8)), 'r' if v is None else 'w')
        if v is None:
            if cia is self.ciaa and r == 0:
                return (cia.pra & 0x3f) | (0 if self.fire else 0x80) | 0x40
            return cia.read(r)
        cia.write(r, v)

    # ----- interrupts / time -----
    def ipl(self):
        if not self.intena & 0x4000:
            return 0
        p = self.intena & self.intreq & 0x3fff
        if not p: return 0
        if p & 0x2000: return 6
        if p & 0x1800: return 5
        if p & 0x0780: return 4
        if p & 0x0070: return 3
        if p & 0x0008: return 2
        return 1

    def update_time(self):
        e = self.cpu.cycles // 10
        d = e - self.last_e
        if d > 0:
            self.last_e = e
            if self.ciaa.tick(d): self.intreq |= 0x0008
            if self.ciab.tick(d): self.intreq |= 0x2000

    # ----- copper: executed live, one instruction at a time, reading the list from memory as it goes -----
    def copper_restart(self):
        self.cop_pc = ((self.custom[0x80 >> 1] << 16) | self.custom[0x82 >> 1]) & 0x7fffe
        self.cop_line = 0; self.cop_wait = -1; self.cop_halt = False; self.cop_count = 0

    def copper_run(self):
        now = (self.cpu.cycles - self.frame_start) // SCAN
        while not self.cop_halt:
            if self.cop_wait >= 0:
                if now < self.cop_wait: return
                self.cop_line = self.cop_wait; self.cop_wait = -1
            if self.cop_count >= 3000 or self.cop_pc >= CHIP - 4:
                self.cop_halt = True; return
            self.cop_count += 1
            pc = self.cop_pc
            w1 = self.mem[pc] << 8 | self.mem[pc + 1]; w2 = self.mem[pc + 2] << 8 | self.mem[pc + 3]
            self.cop_pc = pc + 4
            if not w1 & 1:
                reg = w1 & 0x1fe
                if reg < 0x20 or (reg < 0x40 and not self.custom[0x2e >> 1] & 2):
                    self.cop_halt = True; return               # copper danger: real copper halts
                if reg == 0x08a:
                    self.cop_pc = ((self.custom[0x84 >> 1] << 16) | self.custom[0x86 >> 1]) & 0x7fffe; continue
                if reg == 0x088:
                    self.cop_pc = ((self.custom[0x80 >> 1] << 16) | self.custom[0x82 >> 1]) & 0x7fffe; continue
                self.in_copper = True
                self.copper_line = self.cop_line
                self.creg_write(reg, w2)
                self.in_copper = False
            else:
                if w1 == 0xffff and w2 == 0xfffe:
                    self.cop_halt = True; return
                if w2 & 1: continue                            # SKIP: treated as not skipping
                l = w1 >> 8
                if self.cop_line > 0xff: l |= 0x100
                if l < self.cop_line: continue                 # already past: no wait
                if l >= 312:
                    self.cop_halt = True; return
                self.cop_wait = l

    def vblank(self):
        if self.display and self.render_cb:
            self.render_cb(self)
        elif self.display:
            self.display.writes = []
        self.frame += 1
        self.frame_start = self.cpu.cycles
        self.copper_restart()
        self.intreq |= 0x0020
        self.ciaa.tod = (self.ciaa.tod + 1) & 0xffffff
        for ch in range(4):
            if self.dmacon & 0x200 and self.dmacon & (1 << ch):
                self.intreq |= 0x80 << ch
        if self.kbq and self.frame % 3 == 0:
            code = self.kbq.pop(0)
            self.ciaa.sdr = (~((code << 1) | (code >> 7))) & 0xff
            self.ciaa.icr |= 8
            if self.ciaa.mask & 8: self.intreq |= 0x0008

    # ----- HLE disk (same mapping as the WHDLoad slave, slave+$716) -----
    def hle_read(self, cpu):
        d = cpu.d
        cyl, side, first, last = d[4] & 0xffff, d[3] & 0xffff, d[5] & 0xffff, d[6] & 0xffff
        off = cyl * 0x2c00 + (0x1600 if side else 0) + (first - 1) * 0x200
        size = (last - (first - 1)) * 0x200
        dst = cpu.a[2]
        data = self.disk[off:off + size]
        self.mem[dst:dst + len(data)] = data
        self.loads.append((self.frame, cpu.pc_start, off, size, dst))
        cpu.d[0] = 0
        cpu.pc = cpu.pop()
        return True

    def hle_write(self, cpu):
        self.loads.append((self.frame, cpu.pc_start, 'write', 0, cpu.a[2]))
        cpu.d[0] = 0
        cpu.pc = cpu.pop()
        return True

    # ----- run -----
    def run(self, frames, script=None, maxinstr=None, verbose=True):
        cpu = self.cpu
        cpu.pc_hooks[0x2948] = self.hle_read
        cpu.pc_hooks[0x2a40] = self.hle_write
        ex = self.executed; b0, b1 = self.base, self.end
        next_vb = FRAME
        t0 = time.time()
        last_pcs = collections.deque(maxlen=64)
        while self.frame < frames:
            for _ in range(200):
                pc = cpu.pc
                if b0 <= pc < b1: ex[pc - b0] = 1
                last_pcs.append(pc)
                cpu.step()
            self.update_time()
            if cpu.cycles >= next_vb:
                next_vb += FRAME
                self.vblank()
                if script: script(self)
                if verbose and self.frame % 50 == 0:
                    print('frame %d  instr %d  pc $%x  sr %04x  %.1fs' % (self.frame, cpu.icount, cpu.pc, cpu.get_sr(), time.time() - t0), flush=True)
            self.copper_run()
            lvl = self.ipl()
            if lvl:
                cpu.interrupt(lvl)
            if maxinstr and cpu.icount > maxinstr:
                break
        return last_pcs


def main():
    import argparse, random
    ap = argparse.ArgumentParser()
    ap.add_argument('image'); ap.add_argument('disk'); ap.add_argument('out')
    ap.add_argument('--frames', type=int, default=300)
    ap.add_argument('--island', type=int, default=None, help='force island 0-6 when the island loader runs')
    ap.add_argument('--lives', action='store_true', help='infinite lives (WHDLoad trainer patch: NOP 4 bytes at $1DE66)')
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--blit', action='store_true', help='emulate the blitter (needed for real graphics)')
    ap.add_argument('--render', default=None, help='directory to write PNG frames into (implies --blit)')
    ap.add_argument('--render-every', type=int, default=50)
    ap.add_argument('--render-from', type=int, default=0)
    ap.add_argument('--record-input', default=None, help='write per-frame input log (for the native build)')
    o = ap.parse_args()
    img = bytearray(open(o.image, 'rb').read())
    if o.lives:
        img[0x1de66 - 0x1000:0x1de66 - 0x1000 + 4] = b'\x4e\x71\x4e\x71'
    disk = open(o.disk, 'rb').read()
    m = Amiga(bytes(img), disk)
    c = m.cpu
    c.pc = 0x2236; c.S = 1; c.IPL = 7
    c.a[5] = 0x1000; c.a[7] = 0x1000; c.usp = 0x7f000
    if o.blit or o.render:
        m.blitter = Blitter(m.mem)
    if o.render:
        import os
        from PIL import Image
        os.makedirs(o.render, exist_ok=True)
        m.display = Display(m.mem)
        def rcb(m):
            f = m.frame
            if f >= o.render_from and f % o.render_every == 0:
                Image.fromarray(m.display.render()).save(os.path.join(o.render, 'frame_%05d.png' % f))
            else:
                # keep register state current without drawing
                ev = sorted(m.display.writes, key=lambda e: e[0]); m.display.writes = []
                for _, r, v in ev:
                    if r == 0x096: m.display.dmacon = v
                    else: m.display.regs[r] = v
        m.render_cb = rcb
    if o.island is not None:
        def force(cpu):
            obj = m.rl(0x1000 + 946)
            m.ww(obj + 20, o.island)
            return False
        c.pc_hooks[0xc536] = force
    rnd = random.Random(o.seed)
    state = {'dir': 0}

    def script(m):
        f = m.frame
        if f in (150, 200, 250, 300):
            m.kbq += [0x50, 0x50 | 0x80]          # F1 down/up (1 player)
        if f in (160, 210, 260):
            m.kbq += [0x40, 0xc0]                  # space
        if f < 100:
            m.fire = False; return
        if f < 400:
            m.fire = (f % 40) in range(20, 26); return
        if f % 8 == 0:
            m.fire = not m.fire and rnd.random() < 0.7
        if f % 12 == 0:
            state['dir'] = rnd.choice([0x0300, 0x0003, 0x0100, 0x0100, 0, 0x0301, 0x0103])
        m.joy1 = state['dir']

    rec = open(o.record_input, 'w') if o.record_input else None
    if rec:
        inner = script
        def script(m):
            n0 = len(m.kbq)
            inner(m)
            rec.write('%d %d %d %s\n' % (m.frame, 1 if m.fire else 0, m.joy1, ' '.join(str(k) for k in m.kbq[n0:])))
    t0 = time.time()
    try:
        m.run(o.frames, script, verbose=False)
        status = 'ok'
    except CPUError as e:
        status = 'cpu error: %s' % e
    except Exception as e:
        import traceback; traceback.print_exc()
        status = 'python error at pc $%x: %r' % (c.pc_start, e)
    out = o.out
    print('status: %s  frames %d  instructions %d  %.0fs' % (status, m.frame, c.icount, time.time() - t0))
    open(out + '_executed.bin', 'wb').write(m.executed)
    with open(out + '_hw.txt', 'w') as f:
        for r in sorted(m.hw, key=lambda r: -sum(m.hw[r].values())):
            pcs = m.hw[r]
            f.write('%-28s %-2s %7d  %s\n' % (r, ''.join(sorted(m.hwrw[r])), sum(pcs.values()), ' '.join(('$%x' % p) if isinstance(p, int) else p for p in sorted(pcs, key=lambda x: (isinstance(x, str), x)))))
    with open(out + '_loads.txt', 'w') as f:
        for l in m.loads: f.write('%s\n' % (l,))
    open(out + '_chipram.bin', 'wb').write(m.mem)
    if rec: rec.close()
    with open(out + '_state.txt', 'w') as f:
        f.write('pc %x sr %x cycles %d icount %d frame %d\n' % (c.pc, c.get_sr(), c.cycles, c.icount, m.frame))
        for i in range(8): f.write('d%d %x a%d %x\n' % (i, c.d[i], i, c.a[i]))
        f.write('usp %x ssp %x\n' % (c.usp, c.ssp))
    print('distinct executed addresses:', sum(m.executed))
    if m.blitter:
        print('blits: %d  words: %d  line-mode blits skipped: %d' % (m.blitter.blits, m.blitter.words, m.blitter.line_mode))


if __name__ == '__main__':
    main()
