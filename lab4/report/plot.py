import csv
import os
from pathlib import Path
from statistics import mean, stdev

out = Path(__file__).resolve().parent / 'out'
with (out / 'data.csv').open() as f:
    rows = list(csv.DictReader(f))


def vals(l, m, p, field='seconds'):
    return [float(r[field]) for r in rows if (int(r['level']), int(r['maps']), int(r['p'])) == (l, m, p)]


parts = (1, 2, 4, 8, 16)
base = {(l, 4, p) for p in parts for l in (1, 2)} | {(4, 4, 4)}
extra = {(l, 1, p) for p in (1, 4) for l in (1, 2)}
cases = {(int(r['level']), int(r['maps']), int(r['p'])) for r in rows}
if cases not in (base, base | extra) or any(len(vals(*c)) != 3 for c in cases):
    raise SystemExit('Нужна завершённая серия: по три измерения на каждую точку.')

os.environ.setdefault('MPLCONFIGDIR', str(out / 'mpl-cache'))
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

for l in (1, 2):
    ts = [vals(l, 4, p) for p in parts]
    plt.errorbar(parts, list(map(mean, ts)), yerr=list(map(stdev, ts)),
                 marker='o', capsize=3, label=f'Level {l}')
plt.xticks(parts)
plt.xlabel('Число партиций P (Map=4)')
plt.ylabel('Время процесса C++, с')
plt.title('Штатный стенд, seed=404; среднее ± SD, n=3')
plt.ylim(bottom=0)
plt.legend()
plt.grid(alpha=0.3)
plt.tight_layout()
plt.savefig(out / 'scaling.png', dpi=160)
plt.close()

ns = [mean(vals(l, 4, 4, 'shuffle')) for l in (1, 2, 4)]
bars = plt.bar(['1', '2', '4'], ns)
plt.bar_label(bars, labels=[f'{n:g}' for n in ns], padding=3)
plt.xlabel('Уровень')
plt.ylabel('Количество записей shuffle')
plt.title('Штатный стенд: Map=4, P=4, seed=404')
plt.ylim(0, max(ns) * 1.15)
plt.tight_layout()
plt.savefig(out / 'shuffle.png', dpi=160)
plt.close()

table = ['# Результаты', '', 'Среднее ± выборочное SD, секунды; три повтора.', '',
         '| P | Level 1 | Level 2 | Ускорение L1 от P=1 | Ускорение L2 от P=1 |', '|---:|---:|---:|---:|---:|']
for p in parts:
    a, b = vals(1, 4, p), vals(2, 4, p)
    table.append(f'| {p} | {mean(a):.3f} ± {stdev(a):.3f} | {mean(b):.3f} ± {stdev(b):.3f} '
                 f'| {mean(vals(1, 4, 1)) / mean(a):.2f} | {mean(vals(2, 4, 1)) / mean(b):.2f} |')
table += ['', '| Level (Map=4, P=4) | Shuffle | DLQ | Уникальных DLQ | Повторных выдач |', '|---:|---:|---:|---:|---:|']
for l in (1, 2, 4):
    table.append(f'| {l} | ' + ' | '.join(f'{mean(vals(l, 4, 4, k)):g}'
                                       for k in ('shuffle', 'dlq', 'dlq_unique', 'retries')) + ' |')
table += ['', f'Combiner: {ns[0] / ns[1]:.2f} раза; дополнительные записи Level 4: {ns[2] - ns[1]:g}.']
if cases == base | extra:
    table += ['', '## Эксперимент Map/Reduce', '', '| Map | P | Level 1, с | Level 2, с |', '|---:|---:|---:|---:|']
    for m, p in ((1, 1), (4, 1), (1, 4), (4, 4)):
        table.append(f'| {m} | {p} | {mean(vals(1, m, p)):.3f} ± {stdev(vals(1, m, p)):.3f} '
                     f'| {mean(vals(2, m, p)):.3f} ± {stdev(vals(2, m, p)):.3f} |')
(out / 'numbers.md').write_text('\n'.join(table) + '\n')
print('\n'.join(table))
