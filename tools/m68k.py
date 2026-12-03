"""Minimal but fairly complete MC68000 disassembler (Motorola syntax)."""
import struct

CC = ['t', 'f', 'hi', 'ls', 'cc', 'cs', 'ne', 'eq', 'vc', 'vs', 'pl', 'mi', 'ge', 'lt', 'gt', 'le']
SZ = {0: 'b', 1: 'w', 2: 'l'}


class Bad(Exception):
    pass


class Dis:
    def __init__(self, code, base=0, labels=None):
        self.c = code
        self.base = base
        self.labels = labels or {}

    def w(self):
        if self.p + 2 > len(self.c):
            raise Bad('eof')
        v = struct.unpack('>H', self.c[self.p:self.p + 2])[0]
        self.p += 2
        return v

    def sw(self):
        v = self.w()
        return v - 0x10000 if v & 0x8000 else v

    def l(self):
        return (self.w() << 16) | self.w()

    def sl(self):
        v = self.l()
        return v - 0x100000000 if v & 0x80000000 else v

    def lab(self, a):
        a &= 0xffffffff
        return self.labels.get(a, '$%x' % a)

    def imm(self, sz):
        if sz == 0:
            return '#$%x' % (self.w() & 0xff)
        if sz == 1:
            return '#$%x' % self.w()
        return '#$%x' % self.l()

    def ext(self, an_text, pcbase=None):
        e = self.w()
        r = (e >> 12) & 7
        reg = ('a%d' if e & 0x8000 else 'd%d') % r
        reg += '.l' if e & 0x800 else '.w'
        d = e & 0xff
        if d & 0x80:
            d -= 0x100
        if pcbase is not None:
            return '(%s,pc,%s)' % (self.lab(pcbase + d), reg)
        return '(%d,%s,%s)' % (d, an_text, reg)

    def ea(self, mode, reg, sz=1):
        if mode == 0:
            return 'd%d' % reg
        if mode == 1:
            return 'a%d' % reg
        if mode == 2:
            return '(a%d)' % reg
        if mode == 3:
            return '(a%d)+' % reg
        if mode == 4:
            return '-(a%d)' % reg
        if mode == 5:
            return '(%d,a%d)' % (self.sw(), reg)
        if mode == 6:
            return self.ext('a%d' % reg)
        if reg == 0:
            return '($%x).w' % (self.w())
        if reg == 1:
            return '($%x).l' % self.l()
        if reg == 2:
            pc = self.base + self.p
            return '(%s,pc)' % self.lab(pc + self.sw())
        if reg == 3:
            pc = self.base + self.p
            return self.ext(None, pc)
        if reg == 4:
            return self.imm(sz)
        raise Bad('ea')

    def regmask(self, m, predec):
        if predec:
            m = int('{:016b}'.format(m)[::-1], 2)
        names = ['d%d' % i for i in range(8)] + ['a%d' % i for i in range(8)]
        out = []
        i = 0
        while i < 16:
            if m & (1 << i):
                j = i
                while j + 1 < 16 and m & (1 << (j + 1)) and (j + 1) // 8 == i // 8:
                    j += 1
                out.append(names[i] if i == j else names[i] + '-' + names[j])
                i = j + 1
            else:
                i += 1
        return '/'.join(out) or '0'

    def one(self, pos):
        """Returns (length, text, targets, flow) ; flow: 'jmp','ret','call','br' or None."""
        self.p = pos
        op = self.w()
        t, tg, fl = self.decode(op)
        return self.p - pos, t, tg, fl

    def decode(self, op):
        hi = op >> 12
        mode = (op >> 3) & 7
        reg = op & 7
        rx = (op >> 9) & 7
        tg = []
        if hi == 0:
            if op & 0x100:
                if mode == 1:
                    sz = 'l' if op & 0x40 else 'w'
                    d = self.sw()
                    if op & 0x80:
                        return 'movep.%s d%d,(%d,a%d)' % (sz, rx, d, reg), tg, None
                    return 'movep.%s (%d,a%d),d%d' % (sz, d, reg, rx), tg, None
                bop = ['btst', 'bchg', 'bclr', 'bset'][(op >> 6) & 3]
                return '%s d%d,%s' % (bop, rx, self.ea(mode, reg, 0)), tg, None
            if rx == 4:
                bop = ['btst', 'bchg', 'bclr', 'bset'][(op >> 6) & 3]
                b = self.w() & 0xff
                return '%s #%d,%s' % (bop, b, self.ea(mode, reg, 0)), tg, None
            names = {0: 'ori', 1: 'andi', 2: 'subi', 3: 'addi', 5: 'eori', 6: 'cmpi'}
            if rx not in names:
                raise Bad('op0')
            sz = (op >> 6) & 3
            if sz == 3:
                raise Bad('op0sz')
            im = self.imm(sz)
            if mode == 7 and reg == 4:
                return '%s %s,%s' % (names[rx], im, 'ccr' if sz == 0 else 'sr'), tg, None
            return '%s.%s %s,%s' % (names[rx], SZ[sz], im, self.ea(mode, reg, sz)), tg, None
        if hi in (1, 2, 3):
            sz = {1: 0, 3: 1, 2: 2}[hi]
            s = self.ea(mode, reg, sz)
            dm = (op >> 6) & 7
            if dm == 1:
                return 'movea.%s %s,a%d' % (SZ[sz], s, rx), tg, None
            return 'move.%s %s,%s' % (SZ[sz], s, self.ea(dm, rx, sz)), tg, None
        if hi == 4:
            return self.g4(op, mode, reg, rx)
        if hi == 5:
            sz = (op >> 6) & 3
            if sz == 3:
                c = (op >> 8) & 15
                if mode == 1:
                    tgt = self.base + self.p + self.sw()
                    return 'db%s d%d,%s' % (CC[c] if c > 1 else ['t', 'ra'][c], reg, self.lab(tgt)), [tgt], 'br'
                return 's%s %s' % (CC[c], self.ea(mode, reg, 0)), tg, None
            q = rx or 8
            return '%s.%s #%d,%s' % ('subq' if op & 0x100 else 'addq', SZ[sz], q, self.ea(mode, reg, sz)), tg, None
        if hi == 6:
            c = (op >> 8) & 15
            d = op & 0xff
            pc = self.base + self.p
            if d == 0:
                d = self.sw()
                s = '.w'
            else:
                if d & 0x80:
                    d -= 0x100
                s = '.s'
            tgt = pc + d
            nm = {0: 'bra', 1: 'bsr'}.get(c, 'b' + CC[c])
            fl = {0: 'jmp', 1: 'call'}.get(c, 'br')
            return '%s%s %s' % (nm, s, self.lab(tgt)), [tgt], fl
        if hi == 7:
            if op & 0x100:
                raise Bad('moveq')
            v = op & 0xff
            if v & 0x80:
                v -= 0x100
            return 'moveq #%d,d%d' % (v, rx), tg, None
        if hi in (8, 9, 0xb, 0xc, 0xd):
            return self.arith(op, hi, mode, reg, rx)
        if hi == 0xe:
            return self.shift(op, mode, reg, rx)
        if hi == 0xa:
            return 'dc.w $%04x ; line-A' % op, tg, None
        raise Bad('lineF')

    def g4(self, op, mode, reg, rx):
        tg = []
        if op == 0x4e75:
            return 'rts', tg, 'ret'
        if op == 0x4e73:
            return 'rte', tg, 'ret'
        if op == 0x4e77:
            return 'rtr', tg, 'ret'
        if op == 0x4e71:
            return 'nop', tg, None
        if op == 0x4e70:
            return 'reset', tg, None
        if op == 0x4e76:
            return 'trapv', tg, None
        if op == 0x4afc:
            return 'illegal', tg, 'ret'
        if op == 0x4e72:
            return 'stop #$%x' % self.w(), tg, None
        if op & 0xfff0 == 0x4e40:
            return 'trap #%d' % (op & 15), tg, None
        if op & 0xfff8 == 0x4e50:
            return 'link a%d,#%d' % (reg, self.sw()), tg, None
        if op & 0xfff8 == 0x4e58:
            return 'unlk a%d' % reg, tg, None
        if op & 0xfff0 == 0x4e60:
            return ('move.l a%d,usp' if not op & 8 else 'move.l usp,a%d') % reg, tg, None
        if op & 0xffc0 == 0x4e80:
            p0 = self.p
            e = self.ea(mode, reg)
            if mode == 7 and reg in (0, 1, 2):
                tgt = self._abs(mode, reg, p0)
                return 'jsr %s' % e, [tgt] if tgt is not None else [], 'call'
            return 'jsr %s' % e, tg, 'call'
        if op & 0xffc0 == 0x4ec0:
            p0 = self.p
            e = self.ea(mode, reg)
            tgt = self._abs(mode, reg, p0) if mode == 7 and reg in (0, 1, 2) else None
            return 'jmp %s' % e, [tgt] if tgt is not None else [], 'jmp'
        if op & 0x1c0 == 0x1c0:
            return 'lea %s,a%d' % (self.ea(mode, reg, 2), rx), tg, None
        if op & 0x1c0 == 0x180:
            return 'chk.w %s,d%d' % (self.ea(mode, reg, 1), rx), tg, None
        if op & 0xfff8 == 0x4840:
            return 'swap d%d' % reg, tg, None
        if op & 0xffc0 == 0x4840:
            return 'pea %s' % self.ea(mode, reg, 2), tg, None
        if op & 0xfff8 in (0x4880, 0x48c0):
            return 'ext.%s d%d' % ('l' if op & 0x40 else 'w', reg), tg, None
        if op & 0xfb80 == 0x4880:
            sz = 'l' if op & 0x40 else 'w'
            m = self.w()
            if op & 0x400:
                return 'movem.%s %s,%s' % (sz, self.ea(mode, reg), self.regmask(m, False)), tg, None
            return 'movem.%s %s,%s' % (sz, self.regmask(m, mode == 4), self.ea(mode, reg)), tg, None
        if op & 0xffc0 == 0x4800:
            return 'nbcd %s' % self.ea(mode, reg, 0), tg, None
        if op & 0xffc0 == 0x40c0:
            return 'move.w sr,%s' % self.ea(mode, reg), tg, None
        if op & 0xffc0 == 0x44c0:
            return 'move.w %s,ccr' % self.ea(mode, reg), tg, None
        if op & 0xffc0 == 0x46c0:
            return 'move.w %s,sr' % self.ea(mode, reg), tg, None
        if op & 0xffc0 == 0x4ac0:
            return 'tas %s' % self.ea(mode, reg, 0), tg, None
        sz = (op >> 6) & 3
        if sz != 3:
            nm = {0x40: 'negx', 0x42: 'clr', 0x44: 'neg', 0x46: 'not', 0x4a: 'tst'}.get(op >> 8)
            if nm:
                return '%s.%s %s' % (nm, SZ[sz], self.ea(mode, reg, sz)), tg, None
        raise Bad('g4 %04x' % op)

    def _abs(self, mode, reg, p0):
        save = self.p
        self.p = p0
        if reg == 0:
            v = self.sw() & 0xffffffff
        elif reg == 1:
            v = self.l()
        else:
            v = self.base + self.p + self.sw()
        self.p = save
        return v

    def arith(self, op, hi, mode, reg, rx):
        tg = []
        opm = (op >> 6) & 7
        base = {8: 'or', 9: 'sub', 0xb: 'cmp', 0xc: 'and', 0xd: 'add'}[hi]
        if hi in (9, 0xb, 0xd) and opm in (3, 7):
            sz = 1 if opm == 3 else 2
            return '%sa.%s %s,a%d' % (base, SZ[sz], self.ea(mode, reg, sz), rx), tg, None
        if hi in (8, 0xc) and opm in (3, 7):
            nm = {8: ('divu', 'divs'), 0xc: ('mulu', 'muls')}[hi][opm == 7]
            return '%s.w %s,d%d' % (nm, self.ea(mode, reg, 1), rx), tg, None
        sz = opm & 3
        if opm >= 4 and mode in (0, 1):
            if hi == 0xb:
                if mode == 1:
                    return 'cmpm.%s (a%d)+,(a%d)+' % (SZ[sz], reg, rx), tg, None
            elif hi == 0xc and opm in (5, 6):
                if opm == 5:
                    return 'exg %s%d,%s%d' % ('ad'[mode == 0], rx, 'ad'[mode == 0], reg), tg, None
                if mode == 1:
                    return 'exg d%d,a%d' % (rx, reg), tg, None
            elif hi in (8, 0xc) and opm == 4:
                nm = 'sbcd' if hi == 8 else 'abcd'
                return ('%s -(a%d),-(a%d)' if mode else '%s d%d,d%d') % (nm, reg, rx), tg, None
            elif hi in (9, 0xd):
                nm = 'subx' if hi == 9 else 'addx'
                return ('%s.%s -(a%d),-(a%d)' if mode else '%s.%s d%d,d%d') % (nm, SZ[sz], reg, rx), tg, None
        if hi == 0xb and opm >= 4:
            return 'eor.%s d%d,%s' % (SZ[sz], rx, self.ea(mode, reg, sz)), tg, None
        if opm >= 4:
            return '%s.%s d%d,%s' % (base, SZ[sz], rx, self.ea(mode, reg, sz)), tg, None
        return '%s.%s %s,d%d' % (base, SZ[sz], self.ea(mode, reg, sz), rx), tg, None

    def shift(self, op, mode, reg, rx):
        sz = (op >> 6) & 3
        d = 'rl'[(op >> 8) & 1]
        if sz == 3:
            k = (op >> 9) & 3
            return '%s%s.w %s' % (['as', 'ls', 'rox', 'ro'][k], d, self.ea(mode, reg)), [], None
        k = (op >> 3) & 3
        nm = ['as', 'ls', 'rox', 'ro'][k] + d
        if op & 0x20:
            return '%s.%s d%d,d%d' % (nm, SZ[sz], rx, reg), [], None
        return '%s.%s #%d,d%d' % (nm, SZ[sz], rx or 8, reg), [], None


def trace(code, entries, base=0, labels=None):
    """Recursive-descent: returns dict addr->(len,text)."""
    D = Dis(code, base, labels)
    seen = {}
    work = list(entries)
    calls = set(entries)
    while work:
        a = work.pop()
        while base <= a < base + len(code) and a not in seen:
            try:
                n, t, tg, fl = D.one(a - base)
            except Bad as e:
                seen[a] = (2, 'dc.w $%04x ; ?? %s' % (struct.unpack('>H', code[a - base:a - base + 2])[0], e))
                break
            seen[a] = (n, t)
            for x in tg:
                if base <= x < base + len(code):
                    work.append(x)
                    if fl == 'call':
                        calls.add(x)
            if fl in ('jmp', 'ret'):
                break
            a += n
    return seen, calls
