"""Read-only Rapture texture-owner clues. No injection, suspension, or memory writes.

Scan non-executable committed data for native texture pointer references and
$Stereo names, then inspect nearby pointer fields for texture-name strings.
Addresses/names are clues, not proven structure offsets or side assignments.
Run only while holding the shared lab lease; writes metadata JSON, no memory dump.
"""
import argparse
import ctypes as C
from ctypes import wintypes as W
import json
from pathlib import Path
import re
import struct
import time


class Region(C.Structure):
    _fields_ = [('base', C.c_void_p), ('allocation', C.c_void_p), ('allocation_protect', W.DWORD),
                ('partition', W.WORD), ('size', C.c_size_t), ('state', W.DWORD),
                ('protect', W.DWORD), ('kind', W.DWORD)]


def inspect(pid, pointers, seconds, fields=None):
    kernel = C.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.argtypes = [W.DWORD, W.BOOL, W.DWORD]
    kernel.OpenProcess.restype = W.HANDLE
    kernel.ReadProcessMemory.argtypes = [W.HANDLE, C.c_void_p, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
    kernel.VirtualQueryEx.argtypes = [W.HANDLE, C.c_void_p, C.POINTER(Region), C.c_size_t]
    kernel.VirtualQueryEx.restype = C.c_size_t
    kernel.QueryFullProcessImageNameW.argtypes = [W.HANDLE, W.DWORD, W.LPWSTR, C.POINTER(W.DWORD)]
    kernel.CloseHandle.argtypes = [W.HANDLE]
    handle = kernel.OpenProcess(0x410, False, pid)  # QUERY_INFORMATION | VM_READ only
    if not handle:
        raise C.WinError(C.get_last_error())
    try:
        path = C.create_unicode_buffer(32768)
        length = W.DWORD(len(path))
        if not kernel.QueryFullProcessImageNameW(handle, 0, path, C.byref(length)):
            raise C.WinError(C.get_last_error())
        if Path(path.value).name.lower() != 'rapture_release.exe':
            raise SystemExit('Refusing a process other than Rapture_Release.exe')

        def read(address, size):
            buffer = C.create_string_buffer(size)
            got = C.c_size_t()
            kernel.ReadProcessMemory(handle, C.c_void_p(address), buffer, size, C.byref(got))
            return buffer.raw[:got.value]

        signatures = {value: struct.pack('<Q', value) for value in pointers}
        references = {value: set() for value in pointers}
        names = {}
        address = total = 0
        deadline = time.monotonic() + seconds
        complete = True
        while address < 0x7FFFFFFFFFFF:
            if time.monotonic() > deadline:
                complete = False
                break
            region = Region()
            if not kernel.VirtualQueryEx(handle, C.c_void_p(address), C.byref(region), C.sizeof(region)):
                break
            base = region.base or 0
            end = base + region.size
            if end <= address:
                break
            if region.state == 0x1000 and region.protect & 0x0E and not region.protect & 0x100:
                chunk = base
                while chunk < end:
                    if time.monotonic() > deadline:
                        complete = False
                        break
                    data = read(chunk, min(4 * 1024 * 1024, end - chunk))
                    total += len(data)
                    for value, signature in signatures.items():
                        start = 0
                        while len(references[value]) < 64:
                            found = data.find(signature, start)
                            if found < 0:
                                break
                            if (chunk + found) % 8 == 0:
                                references[value].add(chunk + found)
                            start = found + 1
                    for match in re.finditer(rb'\$Stereo[^\x00\r\n]{0,48}', data):
                        if len(names) < 64:
                            names[hex(chunk + match.start())] = match[0].decode('ascii', errors='replace')
                    chunk += max(1, min(4 * 1024 * 1024 - 64, end - chunk))
            address = end
        owners = {}
        for value, refs in references.items():
            rows = []
            for reference in sorted(refs):
                clues = []
                surrounding = read(reference - 128, 264)
                for offset in range(0, len(surrounding) - 7, 8):
                    candidate = struct.unpack_from('<Q', surrounding, offset)[0]
                    if candidate < 0x10000 or candidate > 0x7FFFFFFFFFFF:
                        continue
                    first = read(candidate, 160)
                    targets = [(candidate, first)]
                    for field in range(0, min(64, len(first)) - 7, 8):
                        indirect = struct.unpack_from('<Q', first, field)[0]
                        if 0x10000 <= indirect <= 0x7FFFFFFFFFFF:
                            targets.append((indirect, read(indirect, 160)))
                    for target, content in targets:
                        text = content.split(b'\0', 1)[0]
                        if 4 <= len(text) < 160 and all(32 <= c < 127 for c in text) and re.search(rb'stereo|\$.*left|\$.*right', text, re.IGNORECASE):
                            clues.append(dict(field=hex(reference - 128 + offset), address=hex(target), text=text.decode('ascii')))
                rows.append(dict(reference=hex(reference), nearby_names=clues))
            owners[hex(value)] = rows
        neighborhoods = {}
        for field_address in fields or []:
            block = read(field_address - 32, 128)
            neighborhoods[hex(field_address)] = {
                hex(field_address - 32 + offset): hex(struct.unpack_from('<Q', block, offset)[0])
                for offset in range(0, len(block) - 7, 8)}
        return dict(pid=pid, executable=path.value, scanned_bytes=total, complete=complete,
                    stereo_strings=names, pointer_references=owners, pointer_fields=neighborhoods)
    finally:
        kernel.CloseHandle(handle)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pid', type=int)
    parser.add_argument('pointers', nargs='+', type=lambda x: int(x, 16))
    parser.add_argument('--seconds', type=int, default=20)
    parser.add_argument('--fields', nargs='*', type=lambda x: int(x, 16))
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    result = inspect(args.pid, args.pointers, min(30, max(1, args.seconds)), args.fields)
    args.output.write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(json.dumps({key: result[key] for key in ('pid', 'scanned_bytes', 'complete', 'stereo_strings')}))
