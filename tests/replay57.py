"""Replay V5.6 geometry only. Usage: python replay57.py registration_quality.json XML_DIRECTORY"""
import datetime
import json
import sys
import xml.etree.ElementTree as ET
from pathlib import Path


def cycles(path):
    root = ET.parse(path)
    times = [datetime.datetime.fromisoformat(b.findtext('azimuthTime'))
             for b in root.findall('.//burst')]
    dt = float(root.findtext('.//azimuthTimeInterval'))
    return ([(v-u).total_seconds()/dt for u, v in zip(times, times[1:])],
            int(root.findtext('.//linesPerBurst')), dt)


def replay(pair, directory):
    sw, pol = pair['subSwath'], pair['polarization']
    files = []
    for day in ['20211118', '20211130']:
        prefix = f's1a-{sw}-slc-{pol}-{day}'.lower()
        matches = [p for p in directory.rglob('*.xml') if p.name.lower().startswith(prefix)]
        if len(matches) != 1:
            raise ValueError(f'Expected one annotation for {prefix}')
        files.append(matches[0])
    master, lines, dt = cycles(files[0])
    slave, size, interval = cycles(files[1])
    rows = pair['azimuthGeometry']['bursts']
    assert lines == size and dt == interval and len(rows) == len(master)+1 == len(slave)+1
    assert all(row['burst']==i+1 and row['projected'] for i,row in enumerate(rows))

    def mapped(i, y, x, continuous):
        r = rows[i]
        t = (i+(0.5 if continuous else y/lines))/len(rows)
        return y+r['interceptPx']+r['slopeAlong']*t+r['slopeAcross']*x

    def worst(mode):
        values = []
        for i, (m, s) in enumerate(zip(master, slave)):
            y = (lines-1-m)/2
            for x in [0.1, 0.5, 0.9]:
                values.append(abs(mapped(i, y+m, x, mode)-mapped(i+1, y, x, mode)-s))
        return max(values)

    print(f'{sw} {pol}  original={worst(False):.7f} candidate={worst(True):.7f} px')


if __name__ == '__main__':
    report = json.loads(Path(sys.argv[1]).read_text(encoding='utf-8-sig'))
    assert str(report['registrationVersion']) == '5.6'
    for item in report['pairs']:
        replay(item, Path(sys.argv[2]))
