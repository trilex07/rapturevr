"""Read-only PE and stereo census. No game execution or third-party packages."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct


class PE:
    def __init__(self, data):
        self.data = data
        if data[:2] != b'MZ':
            raise ValueError('Missing DOS header')
        pe = self.u32(0x3c)
        if data[pe:pe+4] != b'PE\0\0':
            raise ValueError('Missing PE signature')
        self.machine, count = struct.unpack_from('<HH', data, pe+4)
        optional = pe+24
        magic = self.u16(optional)
        if magic not in (0x10b, 0x20b):
            raise ValueError('Unsupported optional header')
        self.is64 = magic == 0x20b
        self.directories = optional + (112 if self.is64 else 96)
        table = optional + self.u16(pe+20)
        self.sections = []
        for i in range(count):
            pos = table+40*i
            name = data[pos:pos+8].rstrip(b'\0').decode('ascii', errors='replace')
            size, rva, rawsize, raw = struct.unpack_from('<IIII', data, pos+8)
            self.sections.append(dict(name=name, rva=rva, size=size,
                                      raw_size=rawsize, raw_offset=raw))

    def u16(self, offset):
        return struct.unpack_from('<H', self.data, offset)[0]

    def u32(self, offset):
        return struct.unpack_from('<I', self.data, offset)[0]

    def offset(self, rva):
        for s in self.sections:
            delta = rva-s['rva']
            if 0 <= delta < s['raw_size']:
                return s['raw_offset']+delta
        raise ValueError(f'Unmapped RVA {rva:x}')

    def cstring(self, offset):
        end = self.data.index(b'\0', offset)
        return self.data[offset:end].decode('ascii', errors='replace')

    def imports(self):
        rva = self.u32(self.directories+8)
        if not rva:
            return []
        pos = self.offset(rva)
        modules = []
        while any(self.data[pos:pos+20]):
            thunk, _, _, name, first = struct.unpack_from('<IIIII', self.data, pos)
            entry = self.offset(thunk or first)
            width = 8 if self.is64 else 4
            symbols = []
            while True:
                value = int.from_bytes(self.data[entry:entry+width], 'little')
                if not value:
                    break
                if value & (1 << (width*8-1)):
                    symbols.append(f'ordinal:{value & 0xffff}')
                else:
                    symbols.append(self.cstring(self.offset(value)+2))
                entry += width
            modules.append(dict(module=self.cstring(self.offset(name)), symbols=symbols))
            pos += 20
        return modules


TERMS = re.compile(r'stereo|CryEngine|PrepareCamera|SetCamera|CreateGame|CreateSystem|D3D11Create|r_HMD', re.I)


def inspect(path):
    data = path.read_bytes()
    pe = PE(data)
    matches = []
    for match in re.finditer(rb'[\x20-\x7e]{5,}', data):
        value = match.group().decode('ascii')
        if TERMS.search(value):
            matches.append(dict(file_offset=hex(match.start()), text=value[:600]))
    return dict(path=str(path.resolve()), bytes=len(data), sha256=hashlib.sha256(data).hexdigest(),
                machine=hex(pe.machine), architecture='x64' if pe.is64 else 'x86',
                sections=pe.sections, imports=pe.imports(), evidence=matches,
                caveat='Strings prove presence only; CVars, code paths and stereo remain unverified at runtime.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    exe = args.game / 'Bin64' / 'Rapture_Release.exe'
    report = inspect(exe)
    report['configs'] = {}
    for name in ('autoexec.cfg', 'system.cfg'):
        path = args.game / name
        report['configs'][name] = dict(sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
                                       content=path.read_text(errors='replace'))
    report['bin64_files'] = sorted(p.name for p in exe.parent.iterdir() if p.is_file())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding='utf-8')
    print(f"{report['architecture']} SHA256={report['sha256']}")
    print(f"{len(report['evidence'])} matching strings; {len(report['imports'])} imported modules")
    for item in report['evidence']:
        if re.search(r'^r_Stereo|^Stereo|CryEngine|PrepareCamera', item['text'], re.I):
            print(item['file_offset'], item['text'][:180])


if __name__ == '__main__':
    main()
