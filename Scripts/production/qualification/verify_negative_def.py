"""Compile the actual portable negative-DEF header and test it independently.
Run with Python 3 and a GNU-compatible C++17 compiler (CXX, default g++).
This qualifies only the portable numerical helper, not the Unreal application.
"""
import argparse
import hashlib
import os
import re
import subprocess
import tempfile
from decimal import Decimal, localcontext, ROUND_HALF_UP, ROUND_FLOOR
from pathlib import Path
from random import Random


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--header', type=Path, default=Path(__file__).resolve().parents[3] / 'Source/OfflineGame/Public/Math/OGDeterministicPowerOfTwo.h')
    args = parser.parse_args()
    header = args.header.resolve(strict=True)
    source = header.read_text(encoding='utf-8')
    table = source.split('constexpr Decimal36 FractionPowers[] = {', 1)[1].split('};', 1)[0]
    rows = re.findall(r'\{\{(\d+),(\d+),(\d+),(\d+)\},0\}', table)
    assert len(rows) == 90
    with localcontext() as c:
        c.prec = 125
        for k, row in enumerate(rows, 1):
            value = sum(int(v) * 10**(9*i) for i, v in enumerate(row))
            assert value == int(Decimal(2)**(Decimal(1)/(2**k))*10**35), (k, row)
    rng = Random(20261210)
    pairs = [(m,r,d) for m in [1,2,7,100000000,100000001,999999999]
             for r in [1,2,7,100000000,100000001,999999999]
             for d in list(range(-40,23))+[-4294967295,4294967295]]
    for i in range(25000):
        low = 1 if i % 7 == 0 else 100000000
        pairs.append((rng.randrange(low,1000000000),rng.randrange(low,1000000000),rng.randrange(-22,12)))
    for n in [1,2,3,7,8,9,10,31,32,63,64,100,1000,10000,100000,10000000,1000000000,7133786000,7133786260,7133786290,7133786300,7133786400]:
        pairs.append((n if n<1000000000 else n//10,1,0 if n<1000000000 else 1))
    with tempfile.TemporaryDirectory(prefix='noworld-negative-def-') as work:
        root = Path(work)
        runner = root / 'check.cpp'
        runner.write_text('#include "OGDeterministicPowerOfTwo.h"\n#include <iostream>\nint main(){ std::uint64_t m,r; std::int64_t d; while(std::cin>>m>>r>>d) {const auto v=OGDeterministicPowerOfTwo::Evaluate(m,r,d); std::cout<<v.Significand<<\' \'<<v.Exponent10<<\'\\n\';} }\n', encoding='utf-8')
        compiler = os.environ.get('CXX', 'g++')
        binary = root / ('check.exe' if os.name == 'nt' else 'check')
        subprocess.run([compiler,'-std=c++17','-O2','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I',str(header.parent),str(runner),'-o',str(binary)],check=True)
        raw = ''.join(f'{m} {r} {d}\n' for m,r,d in pairs)
        result = subprocess.run([str(binary)],input=raw,text=True,capture_output=True,check=True)
        assert not result.stderr, result.stderr
        actual = [tuple(map(int,line.split())) for line in result.stdout.splitlines()]
        assert len(actual) == len(pairs)
    with localcontext() as c:
        c.prec=100; c.Emax=999999999999; c.Emin=-999999999999
        log10_2 = Decimal(2).log10()
        threshold = Decimal(2147483647)+Decimal(999999999).log10()
        for (m,r,d), a in zip(pairs,actual):
            log = log10_2 * Decimal(m)/Decimal(r) * Decimal(10)**d if -36 < d < 19 else None
            if d >= 19 or (log is not None and log > threshold+1):
                expected = (999999999,2147483647)
            elif d <= -36:
                expected = (100000000,-8)
            else:
                order = int(log.to_integral_value(rounding=ROUND_FLOOR))
                coeff = int((Decimal(10)**(log-order+8)).to_integral_value(rounding=ROUND_HALF_UP))
                e = order-8
                if coeff == 1000000000:
                    coeff=100000000; e+=1
                expected = (999999999,2147483647) if e>2147483647 else (coeff,e)
            assert a==expected, ((m,r,d),a,expected)
    print(f'{len(rows)} constant checks at 125 decimal digits passed')
    print(f'{len(pairs)} independent arbitrary-precision oracle comparisons passed; UBSan clean')
    print('header SHA256:',hashlib.sha256(header.read_bytes()).hexdigest())


if __name__ == '__main__':
    main()
