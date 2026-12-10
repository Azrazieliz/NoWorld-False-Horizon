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


def authored_expected(magnitude, reference, delta, coefficient, exponent):
    log = (Decimal(coefficient).log10() + exponent) * Decimal(magnitude) / Decimal(reference)
    if not log:
        return (100000000, -8)
    # Avoid building an intermediate decimal beyond the oracle context.
    if delta >= 28:
        return (999999999, 2147483647) if log > 0 else (0, 0)
    if delta <= -36:
        return (100000000, -8)
    log *= Decimal(10) ** delta
    order = int(log.to_integral_value(rounding=ROUND_FLOOR))
    if order > 2147483655:
        return (999999999, 2147483647)
    if order < -2147483649:
        return (0, 0)
    quantum = max(order - 8, -2147483648)
    scaled = Decimal(10) ** (log - quantum)
    # Account for the oracle's log/exp approximation around exact midpoints.
    rounded = int((scaled + Decimal('1e-70')).to_integral_value(rounding=ROUND_HALF_UP))
    if rounded == 1000000000:
        rounded = 100000000
        quantum += 1
    if quantum > 2147483647:
        return (999999999, 2147483647)
    return (rounded, quantum) if rounded else (0, 0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--header', type=Path, default=Path(__file__).resolve().parents[3] / 'Source/OfflineGame/Public/Math/OGDeterministicPowerOfTwo.h')
    args = parser.parse_args()
    header = args.header.resolve(strict=True)
    authored_header = header.with_name('OGDeterministicDecimalPower.h').resolve(strict=True)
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
    authored = [(m,r,d,b,e)
                for b,e in [(1,0),(2,0),(3,0),(9,0),(125,0),(5,-1),(10,-2),
                            (999999999,-9),(100000001,-8),(999999999,2147483647),(1,-2147483648)]
                for m,r,d in [(1,1,d) for d in range(-36,29)] +
                             [(1,2,0),(14,3,0),(2,3,-3),(1,999999999,27),
                              (1,999999999,28),(1,9,4294967295),(1,9,-4294967295)]]
    authored += [(rng.randrange(1,1000000000),rng.randrange(1,1000000000),rng.randrange(-25,22),
                  rng.randrange(1,1000000000),rng.randrange(-20,12)) for _ in range(1600)]
    with tempfile.TemporaryDirectory(prefix='noworld-negative-def-') as work:
        root = Path(work)
        runner = root / 'check.cpp'
        runner.write_text('''#include "OGDeterministicDecimalPower.h"
#include <iostream>
int main()
{
    std::uint64_t m,r,b;
    std::int64_t d,e;
    while (std::cin>>m>>r>>d>>b>>e)
    {
        const auto v=b?OGDeterministicDecimalPower::Evaluate(m,r,d,b,e):OGDeterministicPowerOfTwo::Evaluate(m,r,d);
        std::cout<<v.Significand<<' '<<v.Exponent10<<'\\n';
    }
}
''', encoding='utf-8')
        compiler = os.environ.get('CXX', 'g++')
        binary = root / ('check.exe' if os.name == 'nt' else 'check')
        subprocess.run([compiler,'-std=c++17','-O2','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I',str(header.parent),'-I',str(header.parent.parent),str(runner),'-o',str(binary)],check=True)
        raw = ''.join(f'{m} {r} {d} 0 0\n' for m,r,d in pairs)
        raw += ''.join(f'{m} {r} {d} {b} {e}\n' for m,r,d,b,e in authored)
        result = subprocess.run([str(binary)],input=raw,text=True,capture_output=True,check=True)
        assert not result.stderr, result.stderr
        actual = [tuple(map(int,line.split())) for line in result.stdout.splitlines()]
        assert len(actual) == len(pairs) + len(authored)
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
        for inputs, a in zip(authored, actual[len(pairs):]):
            expected = authored_expected(*inputs)
            assert a==expected, (inputs,a,expected)
        assert actual[len(pairs) + authored.index((14,3,0,125,0))] == (610351563,1)
    print(f'{len(rows)} constant checks at 125 decimal digits passed')
    print(f'{len(pairs)} independent arbitrary-precision oracle comparisons passed; UBSan clean')
    print(f'{len(authored)} authored negative-DEF power comparisons passed; UBSan clean')
    print('header SHA256:',hashlib.sha256(header.read_bytes()).hexdigest())
    print('authored header SHA256:',hashlib.sha256(authored_header.read_bytes()).hexdigest())


if __name__ == '__main__':
    main()
