"""Interleave matching Release executables. Report every sample and flag gates, including tails."""
import argparse
import datetime
import hashlib
import itertools
import json
import os
import platform
import subprocess
import time
from pathlib import Path

from benchmark import stats


def pin_runner(cpu):
    """Constrain only this runner and the child processes that inherit its affinity."""
    if os.name == 'nt':
        import ctypes
        api = ctypes.WinDLL('kernel32', use_last_error=True)
        api.GetCurrentProcess.restype = ctypes.c_void_p
        api.SetProcessAffinityMask.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
        if not api.SetProcessAffinityMask(api.GetCurrentProcess(), 1 << cpu):
            raise ctypes.WinError(ctypes.get_last_error())
    elif hasattr(os, 'sched_setaffinity'):
        os.sched_setaffinity(0, {cpu})
    else:
        raise RuntimeError('CPU affinity unsupported on this platform')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('output', type=Path)
    parser.add_argument('builds', type=Path, nargs='+', help='Performance build directories, candidate last')
    parser.add_argument('--runs', type=int, default=30)
    parser.add_argument('--only', choices=['layout', 'bindings', 'commands', 'window', 'icons', 'shared', 'template'])
    parser.add_argument('--cpu', type=int, help='Optional logical processor for controlled retests')
    parser.add_argument('--context', default='', help='Execution context, e.g. desktop or sandbox. Must match when extending.')
    parser.add_argument('--settle-ms', type=int, default=0, help='Pause before each process, outside the measured interval')
    parser.add_argument('--size', type=int, help='Retest one count in the selected suite')
    parser.add_argument('--extend', type=Path, help='Pool all matching runs from a prior capture into a new output')
    args = parser.parse_args()
    if args.settle_ms < 0:
        parser.error('The settling interval cannot be negative')
    if args.cpu is not None:
        if not 0 <= args.cpu < (os.cpu_count() or 1):
            parser.error('Invalid logical processor')
        pin_runner(args.cpu)
    labels = [path.name for path in args.builds]
    # New icon scenes have no equivalent in earlier SDKs, so measure them
    # on one candidate without manufacturing cross-version comparisons.
    minimum = 1 if args.only == 'icons' else 2
    if len(set(labels)) != len(labels) or not minimum <= len(labels) <= 4 or args.runs < 3:
        parser.error('Supply 2 to 4 uniquely named builds, and at least 3 processes per case.')
    variants = {'bindings': ('baseline', [100, 1000], ['startupMs', 'commandNotifyFrameMs',
                 'refreshFrameMs', 'idlePollMs', 'privateLoadedBytes', 'privateAfterBytes']),
                'layout': ('layout', [10, 100, 500], ['firstMeasureMs', 'cachedMeasureMs'])}
    if args.only:
        variants.update(commands=('commands', [0, 1], ['startupMs', 'refreshFrameMs']),
                        icons=('commands', [2, 3, 4], ['startupMs', 'refreshFrameMs']),
                        window=('window', [0], ['startupMs', 'dwmFlushMs']),
                        shared=('shared_form', [40], ['focusFrameMs', 'extraMeasures']),
                        template=('shared_form', [0], ['loadTemplateMs']))
        variants = {args.only: variants[args.only]}
    if args.size is not None:
        if not args.only or args.size not in variants[args.only][1]:
            parser.error('Use --size with --only and a count from that suite')
        variants[args.only][1][:] = [args.size]
    suffix = '.exe' if os.name == 'nt' else ''
    executables = {(path.name, case): path.resolve() / ('sunfleck_' + name + suffix)
                   for path in args.builds for case, (name, _, _) in variants.items()}
    hashes = {str(file): hashlib.sha256(file.read_bytes()).hexdigest() for file in executables.values()}
    result = dict(capturedUtc=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                  method='Release CPU, no OS cache flush. Independent processes, rotating permutations.',
                  platform=platform.platform(), processor=os.environ.get('PROCESSOR_IDENTIFIER', platform.processor()),
                  context=args.context, settleMs=args.settle_ms,
                  logicalCpus=os.cpu_count(), pinnedCpu=args.cpu, binarySha256=hashes, runs=[], summary={}, gate=[])
    if args.only == 'window':
        result['method'] = 'Win32 software window, first GDI submission and DwmFlush, no OS cache flush.'
    offset = 0
    if args.extend:
        if args.output.resolve() == args.extend.resolve():
            parser.error('Store the pooled result separately from the original capture')
        previous = json.loads(args.extend.read_text(encoding='utf-8'))
        if previous.get('context', '') != args.context or previous.get('settleMs', 0) != args.settle_ms:
            parser.error('Execution context or settling interval differs from prior capture')
        if any(previous.get(key) != result[key] for key in ('processor', 'platform', 'logicalCpus', 'pinnedCpu')) or any(
                previous['binarySha256'].get(path) != digest for path, digest in hashes.items()):
            parser.error('Build or environment differs from prior capture')
        if set(r['label'] for r in previous['runs']) != set(labels):
            parser.error('Build labels differ from prior capture')
        result['runs'] = [r for r in previous['runs'] if r['case'] in variants and
                          r['count'] in variants[r['case']][1]]
        if not result['runs']:
            parser.error('No matching runs to extend')
        offset = max(r['run'] for r in result['runs']) + 1
        expected = {(case, count, label, i) for case, (_, counts, _) in variants.items()
                    for count in counts for label in labels for i in range(offset)}
        actual = {(r['case'], r['count'], r['label'], r['run']) for r in result['runs']}
        if expected != actual or len(result['runs']) != len(expected):
            parser.error('Incomplete or duplicated prior sample set')
        result.update(extendedFrom=str(args.extend), priorRunsPerCase=offset)
    orders = list(itertools.permutations(labels))
    if len(labels) == 4:
        # Rotate each permutation with a fixed first build. Every block of
        # four runs assigns every build to each position exactly once.
        orders = [p[k:] + p[:k] for p in orders if p[0] == labels[0] for k in range(4)]
    args.output.parent.mkdir(parents=True, exist_ok=True)
    for run in range(offset, offset + args.runs):
        for case, (_, counts, _) in variants.items():
            for count in counts:
                for label in orders[run % len(orders)]:
                    binary = executables[label, case]
                    if args.settle_ms:
                        time.sleep(args.settle_ms / 1000)
                    started = datetime.datetime.now(datetime.timezone.utc).isoformat()
                    data = subprocess.check_output([str(binary), str(count)], timeout=120)
                    try:
                        record = json.loads(data)
                    except (ValueError, UnicodeError) as error:
                        raise RuntimeError(f'Invalid benchmark output from {label} {case}-{count}, run {run + 1}: '
                                           f'{data[:200]!r}. Use --extend with the last complete round.') from error
                    result['runs'].append(dict(case=case, count=count, run=run, label=label, startedUtc=started, data=record))
        print(f'Completed {run + 1}/{offset + args.runs}', flush=True)
        args.output.write_text(json.dumps(result), encoding='utf-8')
    for case, (_, counts, metrics) in variants.items():
        for count in counts:
            key = f'{case}-{count}'
            summary = result['summary'][key] = {}
            for label in labels:
                records = [r['data'] for r in result['runs'] if (r['label'], r['case'], r['count']) == (label, case, count)]
                summary[label] = {metric: stats([value for record in records for value in
                                  (record[metric] if isinstance(record[metric], list) else [record[metric]])])
                                  for metric in metrics}
            for metric in metrics:
                for stat in ('median', 'p95'):
                    budget = (5 if stat == 'median' else 10) if metric == 'startupMs' else (
                              10 if metric == 'firstMeasureMs' and stat == 'p95' else 15)
                    candidate = summary[labels[-1]][metric][stat]
                    for base in labels[:-1]:
                        before = summary[base][metric][stat]
                        delta = 100 * (candidate / before - 1) if before else (0 if candidate == 0 else None)
                        result['gate'].append(dict(case=key, metric=metric, stat=stat, baseline=base, before=before,
                                                   candidate=candidate, deltaPercent=delta, budgetPercent=budget,
                                                   passed=delta is not None and delta <= budget))
    for name, expected in hashes.items():
        if hashlib.sha256(Path(name).read_bytes()).hexdigest() != expected:
            raise RuntimeError('Binary changed during measurement: ' + name)
    args.output.write_text(json.dumps(result, indent=2), encoding='utf-8')
    for row in result['gate']:
        if not row['passed']:
            print(row)
    if any(not item['passed'] for item in result['gate']):
        raise SystemExit(1)


if __name__ == '__main__':
    main()
