#!/usr/bin/env python3
"""Count what the audit instrumentation adds to the business code, between two Git revisions."""

import argparse
import re
import subprocess
import sys

OPERATIONS = ('program', 'start', 'stop')


def source(revision):
    return subprocess.run(['git', 'show', f'{revision}:src/Domain.cppm'], check=True,
                          capture_output=True, text=True).stdout


def body(text, name):
    match = re.search(rf'\bOutcome {name}\([^)]*\)\s*\{{', text)
    if not match:
        raise ValueError(f'missing operation {name}')
    depth = 1
    for end in range(match.end(), len(text)):
        depth += {'{': 1, '}': -1}.get(text[end], 0)
        if depth == 0:
            return [line.strip() for line in text[match.end():end].splitlines()
                    if line.strip() and not line.strip().startswith('//')]
    raise ValueError(f'unterminated operation {name}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before')
    parser.add_argument('after')
    args = parser.parse_args()
    before, after = source(args.before), source(args.after)
    print('| Opération | Lignes avant | Lignes après | Appels d’audit |')
    print('| --- | --- | --- | --- |')
    for name in OPERATIONS:
        instrumented = body(after, name)
        calls = sum(len(re.findall(r'trail\.|mayAct\(', line)) for line in instrumented)
        print(f'| {name} | {len(body(before, name))} | {len(instrumented)} | {calls} |')
    maintenance = sum(len(re.findall(r'\b(sync|tick|poll|advanceAnchor|relieve)\(', body_line))
                      for name in OPERATIONS for body_line in body(after, name))
    print(f'\nAppels de maintenance dans les opérations métier : {maintenance}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
