#!/usr/bin/env python3
"""Writes MediumTest.esp (a medium master: TES4 flag 0x400) and MediumTestPatch.esp (a normal plugin that has it
as a master) for testing MediumMasters in game.

MediumTest.esp: three globals at object IDs 0x0801, 0xF00D and 0xFFFF (two of them beyond a light plugin's 0xFFF):
    MMTestGlobalLow  = 7, MMTestGlobalHigh = 42, MMTestGlobalMax = 65535
MediumTestPatch.esp: overrides MMTestGlobalHigh with 99.
"""
import struct
import sys

FORM_VERSION = 131  # Fallout 4


def subrecord(sig, data):
    return sig.encode() + struct.pack('<H', len(data)) + data


def zstring(s):
    return s.encode('cp1252') + b'\0'


def record(sig, form_id, flags, body):
    return sig.encode() + struct.pack('<IIIIHH', len(body), flags, form_id, 0, FORM_VERSION, 0) + body


def group(label, records):
    body = b''.join(records)
    return b'GRUP' + struct.pack('<I4siHHHH', 24 + len(body), label.encode(), 0, 0, 0, FORM_VERSION, 0) + body


def glob(form_id, editor_id, value):
    body = subrecord('EDID', zstring(editor_id)) + subrecord('FNAM', b'f') + subrecord('FLTV', struct.pack('<f', value))
    return record('GLOB', form_id, 0, body)


def header(flags, masters, num_records, next_object, author, description):
    body = subrecord('HEDR', struct.pack('<fiI', 1.0, num_records, next_object))
    body += subrecord('CNAM', zstring(author))
    body += subrecord('SNAM', zstring(description))
    for m in masters:
        body += subrecord('MAST', zstring(m)) + subrecord('DATA', struct.pack('<Q', 0))
    return record('TES4', 0, flags, body)


def write(path, flags, masters, records, description):
    grp = group('GLOB', records)
    data = header(flags, masters, len(records) + 1, 0x10000, 'Jaymach', description) + grp
    with open(path, 'wb') as f:
        f.write(data)
    print(f'wrote {path} ({len(data)} bytes)')


def main(out_dir):
    # Masters: Fallout4.esm is index 00, so the plugin's own records are 01xxxxxx
    write(f'{out_dir}/MediumTest.esp', 0x400, ['Fallout4.esm'], [
        glob(0x01000801, 'MMTestGlobalLow', 7.0),
        glob(0x0100F00D, 'MMTestGlobalHigh', 42.0),
        glob(0x0100FFFF, 'MMTestGlobalMax', 65535.0),
    ], 'MediumMasters test: a medium master with three globals')
    # Masters: Fallout4.esm 00, MediumTest.esp 01: the override of MMTestGlobalHigh is 0100F00D
    write(f'{out_dir}/MediumTestPatch.esp', 0x0, ['Fallout4.esm', 'MediumTest.esp'], [
        glob(0x0100F00D, 'MMTestGlobalHigh', 99.0),
    ], 'MediumMasters test: overrides MMTestGlobalHigh from MediumTest.esp')


if __name__ == '__main__':
    main(sys.argv[1] if len(sys.argv) > 1 else '.')
