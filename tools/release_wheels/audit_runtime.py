#!/usr/bin/env python3
"""Run the stricter policy controls using an already installed wheel environment."""
import argparse
import sys
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.datoviz_build_backend.runtime_audit import audit_runtime
from tools.datoviz_build_backend.validate import validate_wheel

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--python', type=Path, required=True)
    parser.add_argument('--wheel', type=Path, required=True)
    parser.add_argument('--work-dir', type=Path, required=True)
    parser.add_argument('--render', action='store_true')
    parser.add_argument('--validation-layer-audit', action='store_true')
    args = parser.parse_args()
    validate_wheel(args.wheel)
    args.work_dir.mkdir(parents=True, exist_ok=True)
    audit_runtime(args.python.resolve(), args.work_dir.resolve(), args.wheel.resolve(), render=args.render, validation=args.validation_layer_audit)
