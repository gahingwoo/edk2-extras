#!/usr/bin/env python3
# consumers.py - do the firmware trees that use this repository fit it?
#
#   consumers.py [name=folder ...]
#
# For the default branch of each of the three trees (or a folder you name):
#   - every character of its Chinese strings has a glyph here. A missing one is
#     drawn blank, and it is the platform's new text that needs it, so it was
#     found here three times only after a firmware had it. Not for a tree with a
#     font of its own (edk2-rk3576), which checks its strings against that.
#   - every file of ExtrasPkg its .dsc and .fdf files name exists here
#
# Clones only the text files it reads, about 10 MB.
#
# SPDX-License-Identifier: BSD-2-Clause-Patent

import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOP = os.path.normpath(os.path.join(HERE, '..', '..'))
FONT = 'ExtrasPkg/Drivers/ZhHansFontDxe/ZhHansFontDxe.inf'
TREES = ['edk2-rk3576', 'edk2-rk3588', 'quartz64_uefi']


def fetch(name, folder):
    def git(*a):
        subprocess.run(['git', '-C', folder, *a], check=True, stdout=subprocess.DEVNULL)
    subprocess.run(['git', 'clone', '-q', '--depth=1', '--filter=blob:none', '--no-checkout',
                    f'https://github.com/gahingwoo/{name}', folder], check=True)
    git('sparse-checkout', 'set', '--no-cone', '*.uni', '*.dsc', '*.fdf', '*.inc', '*.patch')
    git('checkout', '-q')


def references(folder):
    """{path below ExtrasPkg: the file that names it}"""
    out = {}
    for d, dirs, files in os.walk(folder):
        dirs[:] = [x for x in dirs if x != '.git']
        for f in files:
            if f.endswith(('.dsc', '.fdf', '.inc')):
                for l in open(os.path.join(d, f), encoding='utf-8', errors='replace'):
                    for m in re.findall(r'\bExtrasPkg/[\w./-]+\.(?:inf|dec|inc)\b', l.split('#')[0]):
                        out.setdefault(m, os.path.relpath(os.path.join(d, f), folder))
    return out


def main():
    given = dict(a.split('=', 1) for a in sys.argv[1:] if '=' in a)
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        for name in given or TREES:
            folder = given.get(name) or os.path.join(tmp, name)
            if name not in given:
                fetch(name, folder)
            named = references(folder)
            problems = [f'{where} names {p}, which is not here'
                        for p, where in sorted(named.items()) if not os.path.exists(os.path.join(TOP, p))]
            if FONT in named:
                r = subprocess.run([sys.executable, os.path.join(TOP, 'scripts/gen-zh-hans-font.py'), 'check', '--root', folder],
                                   capture_output=True, text=True)
                if r.returncode:
                    problems += [l for l in (r.stdout + r.stderr).splitlines() if l and not l.startswith('zh-Hans check:')]
            else:
                print(f'{name}: has a font of its own')
            for p in problems:
                print(('::error::' if os.environ.get('CI') else 'ERROR ') + f'{name}: {p}')
            print(f'{name}: {"FAIL" if problems else "ok"}')
            bad += bool(problems)
    sys.exit(bool(bad))


if __name__ == '__main__':
    main()
