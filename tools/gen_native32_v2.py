#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Generate the checked Native32 or Native64 wire from the common catalogue subset."""
import csv
import json
from pathlib import Path
import sys

args = sys.argv[1:]
native64 = args[:1] == ["--native64"]
registry, schema, output = map(Path, args[1:] if native64 else args)
with registry.open(newline='', encoding='utf-8') as file:
    ids = {row['name']: int(row['number'], 16) for row in csv.DictReader(file)}
design = json.loads(schema.read_text())
groups = ('display', 'clock', 'process', 'console_wait', 'code_publish')
if native64:
    service_sets = {'SERVICES': design['native64']['services']}
else:
    service_sets = {'SERVICES': list(design['calls'])}
    service_sets.update({f'{group.upper()}_SERVICES': list(design[group]['calls']) for group in groups})
for kind in ('constants', 'records', 'calls'):
    for group in groups:
        design[kind].update(design[group][kind])
    if native64:
        design[kind].update(design['native64'][kind])
fields = {'u32': ('uint32_t', 4), 'u64': ('uint64_t', 8), 'i32': ('int32_t', 4), 'i64': ('int64_t', 8),
          'bytes16': ('unsigned char', 16)}
header = ['/* Generated from abi/native32-v2.json and abi/syscalls.csv. */',
          '#ifndef BSD32_V2_WIRE_H', '#define BSD32_V2_WIRE_H',
          '#include <stddef.h>', '#include <stdint.h>',
          f"#define BSD32_V2_WIRE_VERSION {design['wire_version']}u",
          'struct bsd32_v2_header { uint32_t size; uint16_t version, flags; };',
          '_Static_assert(sizeof(struct bsd32_v2_header) == 8 &&',
          '               offsetof(struct bsd32_v2_header, version) == 4 &&',
          '               offsetof(struct bsd32_v2_header, flags) == 6, "wire header");']
for key, value in design['constants'].items():
    header.append(f'#define BSD32_V2_{key} {value}u')
sizes = {None: 0}
for name, members in design['records'].items():
    record = f'bsd32_v2_{name}'
    header += [f'struct {record} {{', '    _Alignas(8) struct bsd32_v2_header header;']
    end = 8
    for member, kind, offset in members:
        ctype, width = fields[kind]
        align = 1 if kind == 'bytes16' else width
        suffix = f'[{width}]' if kind == 'bytes16' else ''
        assert offset == (end + align - 1) // align * align, (record, member)
        header.append(f'    _Alignas({align}) {ctype} {member}{suffix};')
        end = offset + width
    assert end % 8 == 0, f'explicit reserved fields required in {record}'
    sizes[name] = end
    header += ['};', f'_Static_assert(sizeof(struct {record}) == {end} &&',
               f'               _Alignof(struct {record}) == 8, "{name} layout");']
    for member, _, offset in members:
        header.append(f'_Static_assert(offsetof(struct {record}, {member}) == {offset}, "{name}.{member}");')
names = [name for services in service_sets.values() for name in services]
assert len(names) == len(set(names)) and names
for name in names:
    header.append(f'#define BSD32_V2_SYS_{name.upper()} 0x{ids[name]:04x}u')
for label, services in service_sets.items():
    header.append(f'#define BSD32_V2_{label}(X) ' + chr(92))
    for i, name in enumerate(services):
        request, reply, limit = design['calls'][name]
        header.append(f'    X({name.upper()}, {sizes[request]}u, {sizes[reply]}u, {limit}u)' +
                      (' ' + chr(92) if i+1 < len(services) else ''))
header += ['#endif', '']
wire = '\n'.join(header)
if native64:
    wire = wire.replace('BSD32_V2', 'BSD64_V2').replace('bsd32_v2_', 'bsd64_v2_')
output.write_text(wire)
