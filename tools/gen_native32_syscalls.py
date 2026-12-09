#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause
"""Emit the experimental Kernel32 subset from the native registry."""
import csv
from pathlib import Path
import sys

registry, output = map(Path, sys.argv[1:])
with registry.open(encoding="utf-8", newline="") as source:
    rows = list(csv.DictReader(source))
ids = {row["name"]: int(row["number"], 16) for row in rows}
assert len(ids) == len(rows) == len(set(ids.values()))
calls = ("abi_version", "write", "process_exit")
header = ["/* Generated from abi/syscalls.csv. */", "#ifndef BSD32_SYSCALLS_H", "#define BSD32_SYSCALLS_H"]
header.extend(f"#define BSD32_SYS_{name.upper()} 0x{ids[name]:04x}" for name in calls)
output.write_text("\n".join([*header, "#endif", ""]))
