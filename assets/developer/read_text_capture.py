"""Inspect existing text captures. Standard library only; no hardware access."""
import argparse
import csv
import json
from itertools import islice
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--limit', type=int, default=2)
    args = parser.parse_args()
    if not args.directory.is_dir() or not 0 <= args.limit <= 20:
        parser.error('Expected an existing capture directory and --limit 0..20')
    session = args.directory / 'session.json'
    if not session.is_file():
        parser.error('session.json not found; select a WIT_Text capture root')
    data = json.loads(session.read_text(encoding='utf-8-sig'))
    print(json.dumps({k: data.get(k) for k in ['application_version', 'recording_mode', 'pps_epoch', 'imu_units']}, ensure_ascii=True, indent=2))
    for name in ['video_frames.csv', 'imu.csv', 'attitude.csv', 'frame_imu.jsonl']:
        for path in sorted(args.directory.rglob(name)):
            print(str(path.relative_to(args.directory)))
            with path.open(encoding='utf-8-sig', newline='') as stream:
                if path.suffix == '.csv':
                    rows = csv.DictReader(stream)
                    print('columns:', rows.fieldnames)
                    for row in islice(rows, args.limit):
                        print(json.dumps(row, ensure_ascii=True))
                else:
                    for line in islice(stream, args.limit):
                        print(json.dumps(json.loads(line), ensure_ascii=True))


if __name__ == '__main__':
    main()
