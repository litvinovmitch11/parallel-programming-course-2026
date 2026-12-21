#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
py=report/out/venv/bin/python
if [[ ! -x "$py" ]]; then
    python3 -m venv report/out/venv
fi
if ! "$py" -c 'import matplotlib' >/dev/null 2>&1; then
    "$py" -m pip install matplotlib
fi
"$py" report/bench.py "$@"
"$py" report/plot.py
