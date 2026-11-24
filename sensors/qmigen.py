#!/usr/bin/env python3
"""
Decode QMI IDL service objects (stock libsensor1.so) into message/type
descriptions and generate C structs + libqrtr qmi_elem_info tables.

Encoding (derived from the binaries, checked against the c_struct sizes):
  message: TLVs until the one with the LAST bit
    hdr byte: 0x80 last, 0x40 optional; mandatory: low 6 bits = TLV type;
              optional: low 6 bits = field_offset - valid_offset, next byte = TLV type
    then one element
  type: elements until 0x20
  element: tb = type byte: low nibble type (0 u8,1 u16,2 u32,3 u64,7 struct),
              0x80 16-bit offset, 0x40 array, 0x10 variable length (u32 len at offset-4)
           offset (1 or 2 bytes)
           if array: count (1 byte, 2 if 0x20?) ; if variable: one more byte (len field size, 4)
           if struct: index byte, table byte (index into the owning table's refs)
"""
import struct, sys, re
exec(open(__import__('os').path.join(__import__('os').path.dirname(__import__('os').path.abspath(__file__ if '__file__' in globals() else 'qmigen.py')), 'idl.py')).read().split("if __name__")[0])

SIZES = {0: 1, 1: 2, 2: 4, 3: 8}


class Table:
    def __init__(self, img, va):
        self.img, self.va = img, va
        self.ntypes, self.nmsgs = img.u16(va), img.u16(va + 2)
        self.ptypes, self.pmsgs = img.rel.get(va + 8), img.rel.get(va + 16)
        pr = img.rel.get(va + 24)
        self.refs = []
        if isinstance(pr, int):
            i = 0
            while isinstance(img.rel.get(pr + 8 * i), int):
                self.refs.append(img.rel.get(pr + 8 * i))
                i += 1


class Dec:
    def __init__(self, img):
        self.img = img
        self.tables = {}
        self.types = {}  # (table va, idx) -> (name, size, elems)

    def table(self, va):
        if va not in self.tables:
            self.tables[va] = Table(self.img, va)
        return self.tables[va]

    def elem(self, code, pos, tbl):
        tb = code[pos]; pos += 1
        if tb & 0x80:
            off = code[pos] | code[pos + 1] << 8; pos += 2
        else:
            off = code[pos]; pos += 1
        e = dict(t=tb & 0x0f, off=off, arr=None, var=False, ref=None, flags=tb)
        if tb & 0x40:
            if tb & 0x20:
                cnt = code[pos] | code[pos + 1] << 8; pos += 2
            else:
                cnt = code[pos]; pos += 1
            e['arr'] = cnt
            if tb & 0x10:
                e['var'] = True
                e['lensz'] = code[pos]; pos += 1
        if e['t'] == 7:
            idx, ti = code[pos], code[pos + 1]; pos += 2
            e['ref'] = self.typeref(tbl, ti, idx)
        elif e['t'] not in SIZES:
            raise ValueError('unknown elem type %#x' % tb)
        return e, pos

    def typeref(self, tbl, ti, idx):
        t = self.table(tbl.refs[ti] if ti < len(tbl.refs) else tbl.va)
        key = (t.va, idx)
        if key not in self.types:
            self.types[key] = None
            e = t.ptypes + 16 * idx
            csz = self.img.u32(e)
            p = self.img.rel.get(e + 8)
            code = self.img.read(p, 512)
            elems = []
            pos = 0
            while code[pos] != 0x20:
                el, pos = self.elem(code, pos, t)
                elems.append(el)
            self.types[key] = dict(name='t%x_%d' % (t.va, idx), size=csz, elems=elems)
        return key

    def message(self, tbl, idx):
        e = tbl.pmsgs + 16 * idx
        csz = self.img.u32(e)
        p = self.img.rel.get(e + 8)
        tlvs = []
        if not isinstance(p, int):
            return dict(size=csz, tlvs=tlvs)
        code = self.img.read(p, 1024)
        pos = 0
        while True:
            h = code[pos]; pos += 1
            opt = bool(h & 0x40)
            if opt:
                delta = h & 0x3f
                tlv = code[pos]; pos += 1
            else:
                delta = None
                tlv = h & 0x3f
            el, pos = self.elem(code, pos, tbl)
            el.update(tlv=tlv, opt=opt, delta=delta)
            tlvs.append(el)
            if h & 0x80:
                break
        return dict(size=csz, tlvs=tlvs)


def esize(dec, e):
    return SIZES[e['t']] if e['t'] != 7 else dec.types[e['ref']]['size']


def check_struct(dec, elems, size, what):
    end = 0
    for e in elems:
        n = e['arr'] or 1
        end = max(end, e['off'] + n * esize(dec, e))
    if end > size:
        print('!! %s: fields end at %d > csz %d' % (what, end, size), file=sys.stderr)


def service_messages(img, dec, symname):
    s = service(img, img.symaddr[symname])
    root = dec.table(s['ptype'])
    out = []
    for kind, msgid, tref, maxlen in s['msgs']:
        ti, idx = tref >> 12, tref & 0xfff
        tbl = dec.table(root.refs[ti]) if ti else root
        m = dec.message(tbl, idx)
        m.update(kind=kind, id=msgid, maxlen=maxlen)
        check_struct(dec, m['tlvs'], m['size'], '%s %s %#x' % (symname, kind, msgid))
        out.append(m)
    return s, out


def describe(dec, msgs):
    for m in msgs:
        print('%-4s %#06x csz=%d maxlen=%d' % (m['kind'], m['id'], m['size'], m['maxlen']))
        for e in m['tlvs']:
            print('   tlv %#04x %s off=%-4d %s' % (e['tlv'], 'opt(valid@%d)' % (e['off'] - e['delta']) if e['opt'] else 'mand        ', e['off'], fmt(dec, e)))


def fmt(dec, e):
    base = 'u%d' % (8 * SIZES[e['t']]) if e['t'] != 7 else dec.types[e['ref']]['name']
    if e['arr']:
        base += '[%s%d]' % ('<=' if e['var'] else '', e['arr'])
    return base


def describe_main():
    # qmigen.py <libsensor1.so> SERVICE_OBJECT_SYMBOL...: print the messages and types
    img = Img(sys.argv[1])
    dec = Dec(img)
    for sym in sys.argv[2:]:
        s, msgs = service_messages(img, dec, sym)
        print('==== %s id=%#x' % (sym, s['sid']))
        describe(dec, msgs)
    print('==== types')
    for k, t in dec.types.items():
        check_struct(dec, t['elems'], t['size'], t['name'])
        print('%s size=%d: %s' % (t['name'], t['size'], ', '.join('%s@%d' % (fmt(dec, e), e['off']) for e in t['elems'])))


def wire(dec, e):
    one = SIZES[e['t']] if e['t'] != 7 else sum(wire(dec, x) for x in dec.types[e['ref']]['elems'])
    if e['arr']:
        return (1 if e['arr'] < 256 else 2) * e['var'] + one * e['arr']
    return one


def check_all(img, dec):
    bad = 0; total = 0
    for name in sorted(img.symaddr):
        if '_qmi_idl_service_object_v0' not in name:
            continue
        try:
            s, msgs = service_messages(img, dec, name)
        except Exception as ex:
            print('ERR', name, ex); bad += 1; continue
        for m in msgs:
            total += 1
            w = sum(3 + wire(dec, e) for e in m['tlvs'])
            if w != m['maxlen']:
                bad += 1
                print('MISMATCH %s %s %#x computed %d idl %d' % (name, m['kind'], m['id'], w, m['maxlen']))
    print('checked %d messages, %d mismatches' % (total, bad))


CT = {0: 'uint8_t', 1: 'uint16_t', 2: 'uint32_t', 3: 'uint64_t'}
QT = {0: 'QMI_UNSIGNED_1_BYTE', 1: 'QMI_UNSIGNED_2_BYTE', 2: 'QMI_UNSIGNED_4_BYTE', 3: 'QMI_UNSIGNED_8_BYTE'}


class Gen:
    def __init__(self, dec, prefix):
        self.dec, self.prefix = dec, prefix
        self.tnames = {}
        self.h = []
        self.c = []
        self.done = set()

    def tname(self, key):
        if key not in self.tnames:
            self.tnames[key] = '%s_t%d' % (self.prefix, len(self.tnames))
        return self.tnames[key]

    def ctype(self, e):
        return CT[e['t']] if e['t'] != 7 else 'struct ' + self.tname(e['ref'])

    def layout(self, name, size, fields):
        """fields: list of (offset, ctype, fname, count)"""
        out = ['struct %s {' % name]
        pos = 0; npad = 0
        for off, ct, fn, cnt in sorted(fields, key=lambda f: f[0]):
            if off < pos:
                raise ValueError('overlap in %s at %s' % (name, fn))
            if off > pos:
                out.append('\tuint8_t _pad%d[%d];' % (npad, off - pos)); npad += 1
            out.append('\t%s %s%s;' % (ct, fn, '[%d]' % cnt if cnt else ''))
            pos = off + (cnt or 1) * self.csize(ct)
        if size > pos:
            out.append('\tuint8_t _pad%d[%d];' % (npad, size - pos))
        out.append('} __attribute__((packed));')
        return out

    def csize(self, ct):
        if ct.startswith('struct '):
            key = [k for k, v in self.tnames.items() if 'struct ' + v == ct][0]
            return self.dec.types[key]['size']
        return {'uint8_t': 1, 'uint16_t': 2, 'uint32_t': 4, 'uint64_t': 8}[ct]

    def elem_fields(self, e, fn):
        f = []
        if e['opt']:
            f.append((e['off'] - e['delta'], 'uint8_t', fn + '_valid', 0))
        if e['var']:
            f.append((e['off'] - 4, 'uint32_t', fn + '_len', 0))
        f.append((e['off'], self.ctype(e), fn, e['arr'] or 0))
        return f

    def ei(self, e, fn, sname, tlv):
        lines = []
        if e.get('opt'):
            lines.append('\t{ QMI_OPT_FLAG, 1, 1, NO_ARRAY, %#04x, offsetof(struct %s, %s_valid), NULL },' % (tlv, sname, fn))
        if e['var']:
            lines.append('\t{ QMI_DATA_LEN, 1, %d, NO_ARRAY, %#04x, offsetof(struct %s, %s_len), NULL },' % (1 if e['arr'] < 256 else 2, tlv, sname, fn))
        dt = QT[e['t']] if e['t'] != 7 else 'QMI_STRUCT'
        arr = 'VAR_LEN_ARRAY' if e['var'] else ('STATIC_ARRAY' if e['arr'] else 'NO_ARRAY')
        sub = self.tname(e['ref']) + '_ei' if e['t'] == 7 else 'NULL'
        lines.append('\t{ %s, %d, %d, %s, %#04x, offsetof(struct %s, %s), %s },' % (
            dt, e['arr'] or 1, self.csize(self.ctype(e)), arr, tlv, sname, fn, sub))
        return lines

    def gen_type(self, key):
        if key in self.done:
            return
        self.done.add(key)
        t = self.dec.types[key]
        for e in t['elems']:
            if e['t'] == 7:
                self.gen_type(e['ref'])
        name = self.tname(key)
        fields = []
        eis = []
        for i, e in enumerate(t['elems']):
            e = dict(e, opt=False)
            fields += self.elem_fields(e, 'f%d' % i)
            eis += self.ei(e, 'f%d' % i, name, 0)
        self.h += self.layout(name, t['size'], fields) + ['extern struct qmi_elem_info %s_ei[];' % name, '']
        self.c += ['struct qmi_elem_info %s_ei[] = {' % name] + eis + ['\t{ QMI_EOTI },', '};', '']

    def gen_msg(self, m, sname):
        for e in m['tlvs']:
            if e['t'] == 7:
                self.gen_type(e['ref'])
        fields = []; eis = []
        for e in m['tlvs']:
            fn = 'tlv%02x' % e['tlv']
            fields += self.elem_fields(e, fn)
            eis += self.ei(e, fn, sname, e['tlv'])
        self.h += ['/* %s %#04x */' % (m['kind'], m['id'])] + self.layout(sname, max(m['size'], 1), fields) + ['extern struct qmi_elem_info %s_ei[];' % sname, '']
        self.c += ['struct qmi_elem_info %s_ei[] = {' % sname] + eis + ['\t{ QMI_EOTI },', '};', '']


def generate(img, dec, services, out):
    hdr = ['/* Generated by qmigen.py from the QMI IDL tables in the stock libsensor1.so. */',
           '#pragma once', '#include <stddef.h>', '#include <stdint.h>', '#include <libqrtr.h>', '']
    src = ['/* Generated by qmigen.py from the QMI IDL tables in the stock libsensor1.so. */',
           '#include "%s.h"' % out.split('/')[-1], '']
    for sym, prefix in services:
        s, msgs = service_messages(img, dec, sym)
        g = Gen(dec, prefix)
        hdr.append('#define %s_SVC_ID %#06x' % (prefix.upper(), s['sid']))
        hdr.append('#define %s_SVC_VERS %d' % (prefix.upper(), s['idl']))
        for m in msgs:
            g.gen_msg(m, '%s_%s_%02x' % (prefix, m['kind'], m['id']))
        hdr += g.h
        src += g.c
    open(out + '.h', 'w').write('\n'.join(hdr) + '\n')
    open(out + '.c', 'w').write('\n'.join(src) + '\n')


def generate_main():
    # qmigen.py --gen <libsensor1.so> <out> SERVICE_OBJECT_SYMBOL:prefix...: write <out>.c and <out>.h
    img = Img(sys.argv[2])
    generate(img, Dec(img), [a.split(':') for a in sys.argv[4:]], sys.argv[3])


if __name__ == '__main__':
    if sys.argv[1] == '--gen':
        generate_main()
    else:
        describe_main()
