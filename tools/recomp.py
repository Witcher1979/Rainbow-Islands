"""Static recompiler: MC68000 (Rainbow Islands main program at $1000) -> C.
Semantics mirror tools/cpu68k.py instruction by instruction, including the cycle model, so the native
build can be validated byte-for-byte against the Python reference emulator.

usage: recomp.py game_1000.bin executed.bin entries.txt out.c
  executed.bin : one byte per image byte, nonzero = instruction start seen during emulation
  entries.txt  : extra static entry points (comma-separated hex), traced recursively
"""
import sys, struct, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

BASE = 0x1000
SZC = {0: 1, 1: 2, 2: 4}
MASK = {1: '0xffu', 2: '0xffffu', 4: '0xffffffffu'}


class Unsupported(Exception):
    pass


class Gen:
    def __init__(self, img, known):
        self.g = img
        self.known = known          # set of addresses that will have labels
        self.t = 0

    # ---- instruction stream (decoded at build time) ----
    def w(self):
        o = self.p - BASE
        if o < 0 or o + 2 > len(self.g):
            raise Unsupported('fetch outside image')
        v = struct.unpack('>H', self.g[o:o + 2])[0]
        self.p += 2
        return v

    def sw(self):
        v = self.w()
        return v - 0x10000 if v & 0x8000 else v

    def l(self):
        return (self.w() << 16) | self.w()

    def tmp(self, kind='uint32_t'):
        self.t += 1
        return 't%d' % self.t

    # ---- effective addresses ----
    def index(self, base_expr, out):
        e = self.w()
        r = (e >> 12) & 7
        reg = ('A[%d]' if e & 0x8000 else 'D[%d]') % r
        idx = reg if e & 0x800 else '(uint32_t)sx16(%s)' % reg
        d = e & 0xff
        if d & 0x80:
            d -= 0x100
        v = self.tmp()
        out.append('uint32_t %s = %s + %s + (uint32_t)(%d);' % (v, base_expr, idx, d))
        return v

    def addr(self, mode, reg, sz, out):
        v = None
        if mode == 2:
            v = self.tmp(); out.append('uint32_t %s = A[%d];' % (v, reg))
        elif mode == 3:
            inc = 2 if reg == 7 and sz == 1 else sz
            v = self.tmp(); out.append('uint32_t %s = A[%d]; A[%d] += %d;' % (v, reg, reg, inc))
        elif mode == 4:
            inc = 2 if reg == 7 and sz == 1 else sz
            v = self.tmp(); out.append('A[%d] -= %d; uint32_t %s = A[%d];' % (reg, inc, v, reg))
        elif mode == 5:
            d = self.sw()
            v = self.tmp(); out.append('uint32_t %s = A[%d] + (uint32_t)(%d);' % (v, reg, d))
        elif mode == 6:
            v = self.index('A[%d]' % reg, out)
        elif reg == 0:
            return '0x%xu' % (self.sw() & 0xffffffff)
        elif reg == 1:
            return '0x%xu' % self.l()
        elif reg == 2:
            pc = self.p
            return '0x%xu' % ((pc + self.sw()) & 0xffffffff)
        elif reg == 3:
            v = self.index('0x%xu' % self.p, out)
        else:
            raise Unsupported('ea mode 7/%d' % reg)
        return v

    def read_ea(self, mode, reg, sz, out):
        if mode == 0:
            return '(D[%d] & %s)' % (reg, MASK[sz])
        if mode == 1:
            return '(A[%d] & %s)' % (reg, MASK[sz])
        if mode == 7 and reg == 4:
            if sz == 1: return '0x%xu' % (self.w() & 0xff)
            if sz == 2: return '0x%xu' % self.w()
            return '0x%xu' % self.l()
        a = self.addr(mode, reg, sz, out)
        v = self.tmp(); out.append('uint32_t %s = rdsz(%s, %d);' % (v, a, sz))
        return v

    def loc(self, mode, reg, sz, out):
        if mode == 0: return ('d', reg)
        if mode == 1: return ('a', reg)
        return ('m', self.addr(mode, reg, sz, out))

    def rloc(self, l, sz, out):
        if l[0] == 'd': return '(D[%d] & %s)' % (l[1], MASK[sz])
        if l[0] == 'a': return '(A[%d] & %s)' % (l[1], MASK[sz])
        v = self.tmp(); out.append('uint32_t %s = rdsz(%s, %d);' % (v, l[1], sz))
        return v

    def wloc(self, l, sz, val, out):
        if l[0] == 'd': out.append('setd(%d, %d, %s);' % (l[1], sz, val))
        elif l[0] == 'a': out.append('A[%d] = (uint32_t)(%s);' % (l[1], val))
        else: out.append('wrsz(%s, %d, %s);' % (l[1], sz, val))

    # ---- control-flow helpers ----
    def goto(self, target):
        target &= 0xffffffff
        if target in self.known:
            return 'goto L_%x;' % target
        return 'PC = 0x%xu; goto dispatch;' % target

    def exc(self, vec, pc_expr):
        return 'exception(%d, %s); goto dispatch;' % (vec, pc_expr)

    def priv(self, addr):
        return 'if (!SF) { exception(8, 0x%xu); goto dispatch; }' % addr

    # ---- one instruction ----
    def insn(self, addr):
        """returns (body_lines, ends) ; ends = True if control never falls through"""
        self.p = addr
        self.addr0 = addr
        op = self.w()
        out = []
        ends = self.exec(op, out)
        return out, ends, self.p

    def exec(self, op, out):
        hi = op >> 12; mode = (op >> 3) & 7; reg = op & 7; rx = (op >> 9) & 7
        if hi == 0: return self.g0(op, mode, reg, rx, out)
        if hi in (1, 2, 3):
            sz = {1: 1, 3: 2, 2: 4}[hi]
            v = self.read_ea(mode, reg, sz, out)
            dm = (op >> 6) & 7
            if dm == 1:
                out.append('A[%d] = %s;' % (rx, '(uint32_t)sx16(%s)' % v if sz == 2 else v))
                return False
            vv = self.tmp(); out.append('uint32_t %s = %s;' % (vv, v))
            l = self.loc(dm, rx, sz, out)
            self.wloc(l, sz, vv, out)
            out.append('f_logic(%s, %d);' % (vv, sz))
            return False
        if hi == 4: return self.g4(op, mode, reg, rx, out)
        if hi == 5: return self.g5(op, mode, reg, rx, out)
        if hi == 6:
            c = (op >> 8) & 15; d = op & 0xff; base = self.p
            if d == 0: d = self.sw()
            elif d & 0x80: d -= 0x100
            tgt = (base + d) & 0xffffffff
            nxt = self.p
            if c == 1:
                out.append('push32(0x%xu); %s' % (nxt, self.goto(tgt)))
                return True
            if c == 0:
                out.append(self.goto(tgt)); return True
            out.append('if (cc(%d)) { %s }' % (c, self.goto(tgt)))
            return False
        if hi == 7:
            if op & 0x100: raise Unsupported('moveq bit8')
            v = op & 0xff
            v = (v - 0x100) & 0xffffffff if v & 0x80 else v
            out.append('D[%d] = 0x%xu; f_logic(0x%xu, 4);' % (rx, v, v))
            return False
        if hi in (8, 9, 0xb, 0xc, 0xd): return self.arith(op, hi, mode, reg, rx, out)
        if hi == 0xe: return self.shift(op, mode, reg, rx, out)
        if hi == 0xa:
            out.append(self.exc(10, '0x%xu' % self.addr0)); return True
        out.append(self.exc(11, '0x%xu' % self.addr0)); return True

    def g0(self, op, mode, reg, rx, out):
        if op & 0x100 or rx == 4:
            if op & 0x100 and mode == 1:      # MOVEP
                d = self.sw(); n = 4 if op & 0x40 else 2
                out.append('uint32_t mp = A[%d] + (uint32_t)(%d);' % (reg, d))
                if op & 0x80:
                    for i in range(n):
                        out.append('wr8(mp + %d, D[%d] >> %d);' % (2 * i, rx, 8 * (n - 1 - i)))
                else:
                    out.append('uint32_t mv = 0;')
                    for i in range(n): out.append('mv = (mv << 8) | rd8(mp + %d);' % (2 * i))
                    out.append('setd(%d, %d, mv);' % (rx, n))
                return False
            kind = (op >> 6) & 3
            if op & 0x100: bit = 'D[%d]' % rx
            else: bit = '0x%xu' % (self.w() & 0xff)
            ops = {1: 'v ^= 1u << b;', 2: 'v &= ~(1u << b);', 3: 'v |= 1u << b;'}
            if mode == 0:
                out.append('uint32_t b = (%s) & 31; uint32_t v = D[%d]; ZF = !(v & (1u << b)); %s D[%d] = v;' % (bit, reg, ops.get(kind, ''), reg))
                return False
            if mode == 7 and reg == 4:
                imm = self.w() & 0xff
                out.append('uint32_t b = (%s) & 7; ZF = !(0x%xu & (1u << b));' % (bit, imm))
                return False
            out.append('uint32_t b = (%s) & 7;' % bit)
            a = self.addr(mode, reg, 1, out)
            out.append('uint32_t v = rd8(%s); ZF = !(v & (1u << b));' % a)
            if kind: out.append('%s wr8(%s, v & 0xff);' % (ops[kind], a))
            return False
        szb = (op >> 6) & 3
        if szb == 3: raise Unsupported('g0 size 3')
        sz = SZC[szb]
        im = (self.w() & 0xff) if sz == 1 else (self.w() if sz == 2 else self.l())
        if mode == 7 and reg == 4:
            opc = {0: '|', 1: '&', 5: '^'}.get(rx)
            if opc is None: raise Unsupported('g0 ccr op')
            if sz == 1:
                out.append('set_ccr(get_ccr() %s 0x%xu);' % (opc, im))
            else:
                out.append(self.priv(self.addr0))
                out.append('set_sr(get_sr() %s 0x%xu);' % (opc, im))
            return False
        l = self.loc(mode, reg, sz, out)
        d = self.rloc(l, sz, out)
        dv = self.tmp(); out.append('uint32_t %s = %s;' % (dv, d))
        if rx in (0, 1, 5):
            r = self.tmp(); o = {0: '|', 1: '&', 5: '^'}[rx]
            out.append('uint32_t %s = %s %s 0x%xu; f_logic(%s, %d);' % (r, dv, o, im, r, sz))
            self.wloc(l, sz, r, out)
        elif rx == 2: self.wloc(l, sz, 'op_sub(0x%xu, %s, %d, 0, 0, 1)' % (im, dv, sz), out)
        elif rx == 3: self.wloc(l, sz, 'op_add(0x%xu, %s, %d, 0, 0)' % (im, dv, sz), out)
        elif rx == 6: out.append('op_sub(0x%xu, %s, %d, 0, 0, 0);' % (im, dv, sz))
        else: raise Unsupported('g0 rx')
        return False

    def g4(self, op, mode, reg, rx, out):
        a0 = self.addr0
        if op == 0x4e75: out.append('PC = pop32(); goto dispatch;'); return True
        if op == 0x4e73:
            out.append(self.priv(a0)); out.append('{ uint32_t sr = pop16(); PC = pop32(); set_sr(sr); } goto dispatch;'); return True
        if op == 0x4e77: out.append('set_ccr(pop16()); PC = pop32(); goto dispatch;'); return True
        if op == 0x4e71: return False
        if op == 0x4e70: out.append(self.priv(a0)); out.append('CYCLES += 128;'); return False
        if op == 0x4e76: out.append('if (VF) { %s }' % self.exc(7, '0x%xu' % self.p)); return False
        if op == 0x4e72:
            out.append(self.priv(a0)); v = self.w()
            out.append('set_sr(0x%xu); STOPPED = 1; PC = 0x%xu; goto dispatch;' % (v, self.p)); return True
        if op == 0x4afc: out.append(self.exc(4, '0x%xu' % a0)); return True
        if op & 0xfff0 == 0x4e40: out.append(self.exc(32 + (op & 15), '0x%xu' % self.p)); return True
        if op & 0xfff8 == 0x4e50:
            d = self.sw(); out.append('push32(A[%d]); A[%d] = A[7]; A[7] += (uint32_t)(%d);' % (reg, reg, d)); return False
        if op & 0xfff8 == 0x4e58: out.append('A[7] = A[%d]; A[%d] = pop32();' % (reg, reg)); return False
        if op & 0xfff0 == 0x4e60:
            out.append(self.priv(a0))
            out.append(('A[%d] = USP;' if op & 8 else 'USP = A[%d];') % reg); return False
        if op & 0xffc0 in (0x4e80, 0x4ec0):
            is_jsr = op & 0xffc0 == 0x4e80
            if mode == 7 and reg == 1:
                opnd = self.p
                tgt = self.l()
                nxt = self.p
                push = 'push32(0x%xu); ' % nxt if is_jsr else ''
                if tgt == 0:      # linked at runtime by the game's fixup routine ($4866)
                    out.append('{ uint32_t tg = rd32(0x%xu); %sPC = tg; goto dispatch; }' % (opnd, push))
                else:
                    out.append(push + self.goto(tgt))
                return True
            a = self.addr(mode, reg, 4, out)
            nxt = self.p
            if is_jsr: out.append('push32(0x%xu);' % nxt)
            if a.startswith('0x'):
                out.append(self.goto(int(a[:-1], 16)))
            else:
                out.append('PC = %s; goto dispatch;' % a)
            return True
        if op & 0x1c0 == 0x1c0:
            a = self.addr(mode, reg, 4, out); out.append('A[%d] = %s;' % (rx, a)); return False
        if op & 0x1c0 == 0x180:
            v = self.read_ea(mode, reg, 2, out)
            out.append('{ int32_t lim = sx16(%s), dv = sx16(D[%d] & 0xffff);' % (v, rx))
            out.append('  if (dv < 0) { NF = 1; %s } else if (dv > lim) { NF = 0; %s } }' % (self.exc(6, '0x%xu' % self.p), self.exc(6, '0x%xu' % self.p)))
            return False
        if op & 0xfff8 == 0x4840:
            out.append('{ uint32_t v = (D[%d] << 16) | (D[%d] >> 16); D[%d] = v; f_logic(v, 4); }' % (reg, reg, reg)); return False
        if op & 0xffc0 == 0x4840:
            a = self.addr(mode, reg, 4, out); out.append('push32(%s);' % a); return False
        if op & 0xfff8 == 0x4880:
            out.append('{ uint32_t v = (uint32_t)sx8(D[%d]) & 0xffff; setd(%d, 2, v); f_logic(v, 2); }' % (reg, reg)); return False
        if op & 0xfff8 == 0x48c0:
            out.append('{ uint32_t v = (uint32_t)sx16(D[%d]); D[%d] = v; f_logic(v, 4); }' % (reg, reg)); return False
        if op & 0xfb80 == 0x4880:
            return self.movem(op, mode, reg, out)
        if op & 0xffc0 == 0x4800:
            l = self.loc(mode, reg, 1, out); v = self.rloc(l, 1, out)
            self.wloc(l, 1, 'bcd_sub(%s, 0)' % v, out); return False
        if op & 0xffc0 == 0x40c0:
            l = self.loc(mode, reg, 2, out); self.wloc(l, 2, 'get_sr()', out); return False
        if op & 0xffc0 == 0x44c0:
            v = self.read_ea(mode, reg, 2, out); out.append('set_ccr(%s);' % v); return False
        if op & 0xffc0 == 0x46c0:
            out.append(self.priv(a0)); v = self.read_ea(mode, reg, 2, out); out.append('set_sr(%s);' % v); return False
        if op & 0xffc0 == 0x4ac0:
            l = self.loc(mode, reg, 1, out); v = self.rloc(l, 1, out)
            vv = self.tmp(); out.append('uint32_t %s = %s; f_logic(%s, 1);' % (vv, v, vv))
            self.wloc(l, 1, '%s | 0x80' % vv, out); return False
        szb = (op >> 6) & 3
        if szb != 3:
            sz = SZC[szb]; k = op >> 8
            if k == 0x4a:
                v = self.read_ea(mode, reg, sz, out); out.append('f_logic(%s, %d);' % (v, sz)); return False
            if k in (0x42, 0x44, 0x40, 0x46):
                l = self.loc(mode, reg, sz, out)
                if k == 0x42:
                    if l[0] == 'm': out.append('(void)rdsz(%s, %d);' % (l[1], sz))
                    self.wloc(l, sz, '0', out); out.append('f_logic(0, %d);' % sz); return False
                v = self.rloc(l, sz, out)
                vv = self.tmp(); out.append('uint32_t %s = %s;' % (vv, v))
                if k == 0x44: self.wloc(l, sz, 'op_sub(%s, 0, %d, 0, 0, 1)' % (vv, sz), out)
                elif k == 0x40: self.wloc(l, sz, 'op_sub(%s, 0, %d, XF, 1, 1)' % (vv, sz), out)
                else:
                    r = self.tmp(); out.append('uint32_t %s = ~%s & %s; f_logic(%s, %d);' % (r, vv, MASK[sz], r, sz))
                    self.wloc(l, sz, r, out)
                return False
        raise Unsupported('g4 %04x' % op)

    def movem(self, op, mode, reg, out):
        sz = 4 if op & 0x40 else 2
        mask = self.w()
        regs = ['D[%d]' % i for i in range(8)] + ['A[%d]' % i for i in range(8)]
        n = bin(mask).count('1')
        if op & 0x400:
            if mode == 3: out.append('uint32_t ma = A[%d];' % reg)
            else: out.append('uint32_t ma = %s;' % self.addr(mode, reg, sz, out))
            # read all first into temps (Python writes each register as it goes; same result since reads
            # come from memory and the base register is only written back for (An)+)
            for i in range(16):
                if mask & (1 << i):
                    rd = 'rd32(ma)' if sz == 4 else '(uint32_t)sx16(rd16(ma))'
                    out.append('%s = %s; ma += %d;' % (regs[i], rd, sz))
            if mode == 3: out.append('A[%d] = ma;' % reg)
            out.append('CYCLES += %d;' % (4 * n))
            return False
        if mode == 4:
            out.append('uint32_t ma = A[%d];' % reg)
            for i in range(16):
                if mask & (1 << i):
                    out.append('ma -= %d; wrsz(ma, %d, %s);' % (sz, sz, regs[15 - i]))
            out.append('A[%d] = ma;' % reg)
        else:
            out.append('uint32_t ma = %s;' % self.addr(mode, reg, sz, out))
            for i in range(16):
                if mask & (1 << i):
                    out.append('wrsz(ma, %d, %s); ma += %d;' % (sz, regs[i], sz))
        out.append('CYCLES += %d;' % (4 * n))
        return False

    def g5(self, op, mode, reg, rx, out):
        szb = (op >> 6) & 3
        if szb == 3:
            c = (op >> 8) & 15
            if mode == 1:
                base = self.p; d = self.sw(); tgt = (base + d) & 0xffffffff
                out.append('if (!cc(%d)) { uint32_t v = (D[%d] - 1) & 0xffff; setd(%d, 2, v); if (v != 0xffff) { %s } }' % (c, reg, reg, self.goto(tgt)))
                return False
            l = self.loc(mode, reg, 1, out)
            self.wloc(l, 1, '(cc(%d) ? 0xffu : 0u)' % c, out)
            return False
        sz = SZC[szb]; q = rx or 8
        if mode == 1:
            out.append('A[%d] %s= %d;' % (reg, '-' if op & 0x100 else '+', q)); return False
        l = self.loc(mode, reg, sz, out); v = self.rloc(l, sz, out)
        vv = self.tmp(); out.append('uint32_t %s = %s;' % (vv, v))
        self.wloc(l, sz, ('op_sub(%d, %s, %d, 0, 0, 1)' if op & 0x100 else 'op_add(%d, %s, %d, 0, 0)') % (q, vv, sz), out)
        return False

    def arith(self, op, hi, mode, reg, rx, out):
        opm = (op >> 6) & 7
        if hi in (9, 0xb, 0xd) and opm in (3, 7):
            sz = 2 if opm == 3 else 4
            s = self.read_ea(mode, reg, sz, out)
            if sz == 2: s = '(uint32_t)sx16(%s)' % s
            if hi == 0xd: out.append('A[%d] += %s;' % (rx, s))
            elif hi == 9: out.append('A[%d] -= %s;' % (rx, s))
            else: out.append('op_sub(%s, A[%d], 4, 0, 0, 0);' % (s, rx))
            return False
        if hi in (8, 0xc) and opm in (3, 7):
            s = self.read_ea(mode, reg, 2, out)
            sv = self.tmp(); out.append('uint32_t %s = %s;' % (sv, s))
            if hi == 0xc:
                if opm == 3: out.append('{ uint32_t r = %s * (D[%d] & 0xffff); D[%d] = r; f_logic(r, 4); CYCLES += 66; }' % (sv, rx, rx))
                else: out.append('{ uint32_t r = (uint32_t)(sx16(%s) * sx16(D[%d] & 0xffff)); D[%d] = r; f_logic(r, 4); CYCLES += 66; }' % (sv, rx, rx))
                return False
            out.append('CYCLES += 136;')
            out.append('if (%s == 0) { %s }' % (sv, self.exc(5, '0x%xu' % self.p)))
            if opm == 3:
                out.append('{ uint32_t q = D[%d] / %s, rem = D[%d] %% %s;' % (rx, sv, rx, sv))
                out.append('  if (q > 0xffff) { VF = 1; CF = 0; } else { D[%d] = ((rem & 0xffff) << 16) | (q & 0xffff); f_logic(q & 0xffff, 2); } }' % rx)
            else:
                out.append('{ int64_t dv = (int32_t)D[%d], s2 = sx16(%s); int64_t q = (dv < 0 ? -dv : dv) / (s2 < 0 ? -s2 : s2);' % (rx, sv))
                out.append('  if ((dv < 0) != (s2 < 0)) q = -q; int64_t rem = dv - q * s2;')
                out.append('  if (q < -0x8000 || q > 0x7fff) { VF = 1; CF = 0; } else { D[%d] = (((uint32_t)rem & 0xffff) << 16) | ((uint32_t)q & 0xffff); f_logic((uint32_t)q & 0xffff, 2); } }' % rx)
            return False
        sz = SZC.get(opm & 3)
        if opm >= 4 and mode in (0, 1):
            if hi == 0xb and mode == 1:
                a1 = self.addr(3, reg, sz, out); s = self.tmp(); out.append('uint32_t %s = rdsz(%s, %d);' % (s, a1, sz))
                a2 = self.addr(3, rx, sz, out); d = self.tmp(); out.append('uint32_t %s = rdsz(%s, %d);' % (d, a2, sz))
                out.append('op_sub(%s, %s, %d, 0, 0, 0);' % (s, d, sz)); return False
            if hi == 0xc and opm in (5, 6):
                if opm == 5 and mode == 0: out.append('{ uint32_t t = D[%d]; D[%d] = D[%d]; D[%d] = t; }' % (rx, rx, reg, reg)); return False
                if opm == 5: out.append('{ uint32_t t = A[%d]; A[%d] = A[%d]; A[%d] = t; }' % (rx, rx, reg, reg)); return False
                if mode == 1: out.append('{ uint32_t t = D[%d]; D[%d] = A[%d]; A[%d] = t; }' % (rx, rx, reg, reg)); return False
            if hi in (8, 0xc) and opm == 4:
                fn = 'bcd_sub' if hi == 8 else 'bcd_add'
                if mode:
                    a1 = self.addr(4, reg, 1, out); s = self.tmp(); out.append('uint32_t %s = rd8(%s);' % (s, a1))
                    a2 = self.addr(4, rx, 1, out); out.append('wr8(%s, %s(%s, rd8(%s)));' % (a2, fn, s, a2))
                else:
                    out.append('setd(%d, 1, %s(D[%d] & 0xff, D[%d] & 0xff));' % (rx, fn, reg, rx))
                return False
            if hi in (9, 0xd):
                fn = ('op_sub(%s, %s, %d, XF, 1, 1)' if hi == 9 else 'op_add(%s, %s, %d, XF, 1)')
                if mode:
                    a1 = self.addr(4, reg, sz, out); s = self.tmp(); out.append('uint32_t %s = rdsz(%s, %d);' % (s, a1, sz))
                    a2 = self.addr(4, rx, sz, out); d = self.tmp(); out.append('uint32_t %s = rdsz(%s, %d);' % (d, a2, sz))
                    out.append('wrsz(%s, %d, %s);' % (a2, sz, fn % (s, d, sz)))
                else:
                    out.append('setd(%d, %d, %s);' % (rx, sz, fn % ('(D[%d] & %s)' % (reg, MASK[sz]), '(D[%d] & %s)' % (rx, MASK[sz]), sz)))
                return False
        if hi == 0xb and opm >= 4:
            l = self.loc(mode, reg, sz, out); v = self.rloc(l, sz, out)
            r = self.tmp(); out.append('uint32_t %s = %s ^ (D[%d] & %s); f_logic(%s, %d);' % (r, v, rx, MASK[sz], r, sz))
            self.wloc(l, sz, r, out); return False
        if hi == 0xb:
            s = self.read_ea(mode, reg, sz, out); out.append('op_sub(%s, D[%d] & %s, %d, 0, 0, 0);' % (s, rx, MASK[sz], sz)); return False
        if opm >= 4:
            l = self.loc(mode, reg, sz, out); d = self.rloc(l, sz, out); s = '(D[%d] & %s)' % (rx, MASK[sz])
        else:
            s = self.read_ea(mode, reg, sz, out); d = '(D[%d] & %s)' % (rx, MASK[sz]); l = ('d', rx)
        sv, dv = self.tmp(), self.tmp()
        out.append('uint32_t %s = %s, %s = %s;' % (sv, s, dv, d))
        r = self.tmp()
        if hi == 8: out.append('uint32_t %s = %s | %s; f_logic(%s, %d);' % (r, sv, dv, r, sz))
        elif hi == 0xc: out.append('uint32_t %s = %s & %s; f_logic(%s, %d);' % (r, sv, dv, r, sz))
        elif hi == 0xd: out.append('uint32_t %s = op_add(%s, %s, %d, 0, 0);' % (r, sv, dv, sz))
        else: out.append('uint32_t %s = op_sub(%s, %s, %d, 0, 0, 1);' % (r, sv, dv, sz))
        self.wloc(l, sz, r, out)
        return False

    def shift(self, op, mode, reg, rx, out):
        szb = (op >> 6) & 3; left = (op >> 8) & 1
        if szb == 3:
            kind = (op >> 9) & 3
            l = self.loc(mode, reg, 2, out); v = self.rloc(l, 2, out)
            self.wloc(l, 2, 'do_shift(%d, %d, %s, 1, 2)' % (kind, left, v), out)
            return False
        sz = SZC[szb]; kind = (op >> 3) & 3
        cnt = '(int)(D[%d] & 63)' % rx if op & 0x20 else str(rx or 8)
        out.append('{ int cnt = %s; uint32_t v = D[%d] & %s; CYCLES += 2 * cnt; setd(%d, %d, do_shift(%d, %d, v, cnt, %d)); }' % (cnt, reg, MASK[sz], reg, sz, kind, left, sz))
        return False


def trace_set(img, entries):
    from m68k import trace
    seen, _ = trace(img, entries, BASE)
    return seen


def main():
    img = open(sys.argv[1], 'rb').read()
    ex = open(sys.argv[2], 'rb').read()
    entries = [int(x, 16) for x in open(sys.argv[3]).read().replace('\n', ',').split(',') if x.strip()]
    dyn = [BASE + i for i, v in enumerate(ex) if v]
    seen = trace_set(img, dyn + entries + [0x2236])
    addrs = sorted(a for a, (n, t) in seen.items() if '??' not in t)
    known = set(addrs)
    G = Gen(img, known)
    body = []
    unsupported = 0
    for a in addrs:
        G.t = 0
        try:
            lines, ends, nxt = G.insn(a)
        except Unsupported as e:
            lines, ends, nxt = ['rt_fatal("unsupported instruction", 0x%xu);' % a], True, a + 2
            unsupported += 1
        if a == 0x2948:      # HLE disk read (same as the WHDLoad slave / Python emulator)
            body.append('L_%x: PRO(0x%xu); rt_hle_disk_read(); PC = pop32(); goto dispatch;' % (a, a)); continue
        if a == 0x2a40:
            body.append('L_%x: PRO(0x%xu); rt_hle_disk_write(); PC = pop32(); goto dispatch;' % (a, a)); continue
        pre = ''
        if a == 0xc536: pre = 'if (OPT_ISLAND >= 0) rt_island_hook(); '
        if a in (0x356e, 0x3586, 0x36fe, 0x33f6): pre = 'if (RT_SOUND_HOOK) RT_SOUND_HOOK(0x%xu); ' % a
        if a == 0x1de66:     # trainer: two NOPs when infinite lives is enabled
            body.append('L_%x: if (OPT_LIVES) { PRO(0x1de66u); INS(); goto L_lives2; }' % a)
            body.append('  PRO(0x%xu); INS(); { %s }' % (a, ' '.join(lines)))
            if not ends: body.append('  ' + G.goto(nxt))
            body.append('L_lives2: PRO(0x1de68u); INS(); %s' % G.goto(0x1de6a))
            continue
        body.append('L_%x: PRO(0x%xu); %sINS(); { %s }' % (a, a, pre, ' '.join(lines)))
        if not ends: body.append('  ' + G.goto(nxt))
    cases = ' '.join('case 0x%xu: goto L_%x;' % (a, a) for a in addrs)
    src = ['/* generated by recomp.py from the user\'s own game_1000.bin - do not edit */',
           '#include "m68k_rt.h"',
           '#define PRO(a) do { if (BATCH >= RT_BATCH) { PC = (a); int r_ = rt_end_batch(); BATCH = 0; if (r_ == 2) return 0; if (r_ == 1) goto dispatch; } BATCH++; if ((a) >= IMG_BASE && (a) < IMG_END) EXECUTED[(a) - IMG_BASE] = 1; PCS = (a); } while (0)',
           '#define INS() do { CYCLES += 4; ICOUNT++; } while (0)',
           'int cpu_run(void) {',
           'dispatch:',
           '  while (STOPPED) { if (BATCH >= RT_BATCH) { int r_ = rt_end_batch(); BATCH = 0; if (r_ == 2) return 0; if (r_ == 1) break; } BATCH++; CYCLES += 4; }',
           '  if (PC == 0x1de68u && OPT_LIVES) goto L_lives2;',
           '  switch (PC) { %s' % cases,
           '  default: { int r_ = rt_interpret(); if (r_ == 2) return 0; goto dispatch; }',
           '  }']
    src += body
    src += ['}']
    bits = bytearray((len(img) + 7) // 8)
    for a in addrs:
        o = a - BASE
        bits[o >> 3] |= 1 << (o & 7)
    src.append('static const uint8_t TRANSLATED[%d] = {' % len(bits))
    for i in range(0, len(bits), 32):
        src.append(','.join(str(b) for b in bits[i:i + 32]) + ',')
    src.append('};')
    src.append('int rt_is_translated(uint32_t pc) { uint32_t o = pc - 0x%xu; return o < %du && (TRANSLATED[o >> 3] >> (o & 7)) & 1; }' % (BASE, len(img)))
    open(sys.argv[4], 'w').write('\n'.join(src) + '\n')
    print('translated %d instructions (%d unsupported -> fatal stubs), %d bytes of C' % (len(addrs), unsupported, sum(len(x) for x in src)))


if __name__ == '__main__':
    main()
