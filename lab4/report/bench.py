import argparse
import csv
from pathlib import Path
import re
import subprocess
import sys

ap = argparse.ArgumentParser(description='Замеры штатного стенда, seed=404, прогрев + 3 повтора')
ap.add_argument('--experiment', action='store_true', help='добавить сравнение Map=1/4 и P=1/4')
args = ap.parse_args()
root = Path(__file__).resolve().parents[1]
out = root / 'report/out'
out.mkdir(exist_ok=True)
subprocess.run([str(root / 'student-cpp/build.sh')], check=True)
cases = [(l, 4, p) for p in (1, 2, 4, 8, 16) for l in (1, 2)] + [(4, 4, 4)]
if args.experiment:
    cases += [(l, 1, p) for p in (1, 4) for l in (1, 2)]

with (out / 'data.csv').open('w', newline='') as f:
    w = csv.writer(f)
    w.writerow(['level', 'maps', 'p', 'run', 'seconds', 'shuffle', 'dlq', 'dlq_unique', 'retries'])
    for i in range(4):
        for l, m, p in cases:
            r = subprocess.run([
                sys.executable, str(root / 'harness.py'), '--level', str(l),
                '--seed', '404', '--map-workers', str(m), '--partitions', str(p),
                '--cmd', 'bash', '-c', 'export LC_ALL=C; TIMEFORMAT="WORKER=%R"; time "$@"',
                '_', str(root / 'student-cpp/out/worker'),
            ], capture_output=True, text=True)
            log = out / f'l{l}-m{m}-p{p}-{i}.log'
            log.write_text(r.stdout + r.stderr)
            if r.returncode:
                raise SystemExit(f'FAIL: {log}\n{r.stderr}')
            dt = float(re.search(r'WORKER=([\d.]+)', r.stderr).group(1))
            ns = map(int, re.search(
                r'shuffle=(\d+).*DLQ=(\d+) \(уникальных (\d+)\).*повторных выдач=(\d+)',
                r.stdout).groups())
            if i:
                w.writerow([l, m, p, i, dt, *ns])
                f.flush()
                print(f'Level {l}, Map={m}, P={p}, запуск {i}: {dt:.3f} с', flush=True)
