#!/usr/bin/env python3
"""Dump QMI IDL service objects from an aarch64 Android ELF (stripped, PIC)."""
import struct, sys
from elftools.elf.elffile import ELFFile
from elftools.elf.relocation import RelocationSection
from elftools.elf.sections import SymbolTableSection


class Img:
    def __init__(self, path):
        self.f = open(path, 'rb')
        self.elf = ELFFile(self.f)
        self.segs = [s for s in self.elf.iter_segments() if s['p_type'] == 'PT_LOAD']
        self.rel = {}   # vaddr -> resolved pointer value
        self.symaddr = {}
        for sec in self.elf.iter_sections():
            if isinstance(sec, SymbolTableSection):
                for s in sec.iter_symbols():
                    if s['st_value']:
                        self.symaddr[s.name] = s['st_value']
        dynsym = self.elf.get_section_by_name('.dynsym')
        for sec in self.elf.iter_sections():
            if sec['sh_type'] in (0x60000002, 0x60000004, 'SHT_ANDROID_RELA', 'SHT_ANDROID_REL'):
                self._aps2(sec.data(), dynsym)
        for sec in self.elf.iter_sections():
            if isinstance(sec, RelocationSection):
                for r in sec.iter_relocations():
                    t = r['r_info_type']
                    if t == 1027:  # R_AARCH64_RELATIVE
                        self.rel[r['r_offset']] = r['r_addend']
                    elif t in (257, 1025):  # ABS64, GLOB_DAT
                        sym = dynsym.get_symbol(r['r_info_sym'])
                        self.rel[r['r_offset']] = sym['st_value'] + r['r_addend'] if sym['st_value'] else ('EXT', sym.name)

    def _aps2(self, d, dynsym):
        assert d[:4] == b'APS2', d[:4]
        pos = [4]
        def sleb():
            r = 0; sh = 0
            while True:
                b = d[pos[0]]; pos[0] += 1
                r |= (b & 0x7f) << sh; sh += 7
                if not b & 0x80:
                    if b & 0x40: r -= 1 << sh
                    return r
        n = sleb(); off = sleb(); info = 0; addend = 0; done = 0
        while done < n:
            gsz = sleb(); gfl = sleb()
            by_info, by_off, by_add, has_add = gfl & 1, gfl & 2, gfl & 4, gfl & 8
            if by_off: odelta = sleb()
            if by_info: info = sleb()
            if has_add and by_add: addend += sleb()
            elif not has_add: addend = 0
            for i in range(gsz):
                off += odelta if by_off else sleb()
                if not by_info: info = sleb()
                if has_add and not by_add: addend += sleb()
                t = info & 0xffffffff; symi = info >> 32
                if t == 1027:
                    self.rel[off] = addend
                elif t in (257, 1025):
                    sym = dynsym.get_symbol(symi)
                    self.rel[off] = sym['st_value'] + addend if sym['st_value'] else ('EXT', sym.name)
            done += gsz

    def read(self, va, n):
        for s in self.segs:
            if s['p_vaddr'] <= va < s['p_vaddr'] + s['p_filesz']:
                self.f.seek(s['p_offset'] + va - s['p_vaddr'])
                return self.f.read(n)
        for s in self.segs:  # bss
            if s['p_vaddr'] <= va < s['p_vaddr'] + s['p_memsz']:
                return b'\0' * n
        raise ValueError(hex(va))

    def u8(self, va): return self.read(va, 1)[0]
    def u16(self, va): return struct.unpack('<H', self.read(va, 2))[0]
    def u32(self, va): return struct.unpack('<I', self.read(va, 4))[0]
    def ptr(self, va):
        if va in self.rel:
            return self.rel[va]
        return struct.unpack('<Q', self.read(va, 8))[0]


def service(img, va):
    lib, idl, sid, maxlen = struct.unpack('<IIII', img.read(va, 16))
    n = struct.unpack('<HHH', img.read(va + 16, 6))
    tabs = [img.ptr(va + 24 + 8 * i) for i in range(3)]
    ptype = img.ptr(va + 48)
    minor = img.u32(va + 56)
    msgs = []
    for k, (cnt, t) in enumerate(zip(n, tabs)):
        for i in range(cnt):
            e = t + 6 * i
            msgs.append((('req', 'resp', 'ind')[k], img.u16(e), img.u16(e + 2), img.u16(e + 4)))
    return dict(lib=lib, idl=idl, sid=sid, maxlen=maxlen, minor=minor, ptype=ptype, msgs=msgs)


if __name__ == '__main__':
    img = Img(sys.argv[1])
    verbose = '-v' in sys.argv
    for name in sorted(img.symaddr):
        if name.endswith(tuple('_qmi_idl_service_object_v0%d' % i for i in range(1, 10))):
            s = service(img, img.symaddr[name])
            print('%-55s id=%#06x (%d) idl_v=%d minor=%d maxlen=%d nmsgs=%d' % (
                name.replace('_qmi_idl_service_object', ''), s['sid'], s['sid'], s['idl'], s['minor'], s['maxlen'], len(s['msgs'])))
            if verbose:
                for m in s['msgs']:
                    print('    %-4s msgid=%#06x tbl=%d maxlen=%d' % m)
