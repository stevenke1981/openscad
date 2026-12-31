"""Test plotted copper against pins and reject mutilated manufacturing data."""
import tempfile
from pathlib import Path
import shutil
from unittest.mock import patch
from single import pads, parts, drc
from readback import check
import sys


def main(root):
    if not __debug__:
        raise RuntimeError("Do not disable design assertions")
    for ref, signals in {
        'U3':'3V3 CS SCK MOSI MISO - GND OE - DO_B DI_B CK_B CS_B MEM',
        'U4':'VIN GND PWR FAULT ILIM LIMIT',
        'U7':'SET GND MEM - GND MEM',
        'X1':'CS_B DO_B WP GND DI_B CK_B HOLD MEM',
        'JP4':'1V8 SET V33',
        'DS1':'GND 3V3 SCL SDA',
        'SD1':'GND 3V3 SD_MISO SD_MOSI SD_CLK SD_CS',
    }.items():
        for i,n in enumerate(signals.split(),1):
            label=pads[f'{ref}.{i}']['net']
            assert (n=='-' and label.startswith('NC_')) or label==n
    for ref in ['U2','U5','U6']:
        assert pads[ref+'.4']['y']==pads[ref+'.3']['y']
        assert pads[ref+'.5']['y']==pads[ref+'.1']['y']
    with patch.dict(parts['SW1'],x=16):
        try:
            drc()
        except AssertionError:
            pass
        else:
            raise AssertionError('body overlap missed')
    print(check(root))
    with tempfile.TemporaryDirectory() as folder:
        tmp=Path(folder)
        shutil.copytree(root/'fabrication',tmp/'fabrication')
        shutil.copy(root/'project.json',tmp)
        for name,before,after in [('PTH.drl','C0.4000','C0.5000'),('F_Cu.gbr','X4500000Y45400000D03*','')]:
            f=tmp/'fabrication'/name
            good=f.read_text()
            assert before in good
            f.write_text(good.replace(before,after,1))
            try:
                check(tmp)
            except AssertionError:
                print('Rejected modified',name)
            else:
                raise AssertionError(name)
            f.write_text(good)


if __name__=='__main__':
    main(Path(sys.argv[1]))
