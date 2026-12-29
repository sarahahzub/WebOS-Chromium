#!/usr/bin/env python3
"""resource-names.py OUT_DIR: what the numbers in Chromium's .pak files are, from the files grit wrote during the build.
One line per resource: id, name (IDR_...), the table of the built-in page it belongs to (kSettingsResources, ... or -) and its
path there, separated by tabs. The numbers change with every version, the names hardly ever: package/mkipk.py goes by them."""
import os
import re
import sys

ids, page = {}, {}
for folder, _, files in os.walk(os.path.join(sys.argv[1], "gen")):
    for f in files:
        if not f.endswith(("_resources.h", "_resources_map.cc")):
            continue
        text = open(os.path.join(folder, f), encoding="utf-8", errors="replace").read()
        if f.endswith(".h"):
            for name, number in re.findall(r"^#define (IDR_\w+) (?:\(::ui::AllowlistedResource<)?(\d+)", text, re.M):
                ids[name] = int(number)
        else:
            for table, rows in re.findall(r"webui::ResourcePath (k\w+)\[\d+\] = \{(.*?)^\};", text, re.M | re.S):
                for path, name in re.findall(r'\{"([^"]*)", (IDR_\w+)', rows):
                    page[name] = (table, path)
for name, number in sorted(ids.items(), key=lambda x: (x[1], x[0])):
    print(number, name, *page.get(name, ("-", "-")), sep="\t")
