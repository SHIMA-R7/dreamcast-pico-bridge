"""Upload an S-record through dcload, read every byte back, then execute."""
import argparse
import functools
import operator
from pathlib import Path
import struct
import time
import serial


def parse_srec(path):
    segments, entry = [], None
    for line in Path(path).read_text(encoding='ascii').splitlines():
        if not line:
            continue
        assert line[0] == 'S' and line[1] in '01235789', 'Unsupported S-record'
        kind, raw = line[1], bytes.fromhex(line[2:])
        assert len(raw) == raw[0] + 1 and sum(raw) & 255 == 255, 'S-record checksum'
        if kind in '123':
            n = {'1': 2, '2': 3, '3': 4}[kind]
            address, data = int.from_bytes(raw[1:1+n], 'big'), raw[1+n:-1]
            assert 0x8c010000 <= address < address + len(data) < 0x8c100000
            if segments and address == segments[-1][0] + len(segments[-1][1]):
                segments[-1][1].extend(data)
            else:
                segments.append((address, bytearray(data)))
        elif kind in '789':
            entry = int.from_bytes(raw[1:-1], 'big')
    assert segments and entry is not None
    assert any(a <= entry < a + len(d) for a, d in segments), 'Entry outside loaded code'
    ordered = sorted((a, a+len(d)) for a, d in segments)
    assert all(a[1] <= b[0] for a, b in zip(ordered, ordered[1:])), 'Overlapping S-records'
    return segments, entry


def exact(port, count):
    result = port.read(count)
    assert len(result) == count, f'Short read: {len(result)}/{count}'
    return result


def uint(port, value):
    data = struct.pack('<I', value)
    port.write(data)
    assert exact(port, 4) == data


def read_ram(port, address, count):
    port.write(b'E'); assert exact(port, 1) == b'E'
    uint(port, address); uint(port, count)
    assert exact(port, 1) == b'U' and struct.unpack('<I', exact(port, 4))[0] == count
    data, checksum = exact(port, count), exact(port, 1)[0]
    good = functools.reduce(operator.xor, data, 0) == checksum
    port.write(b'G' if good else b'B'); assert good, 'RAM readback XOR'
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--data-port', required=True)
    parser.add_argument('--srec', type=Path, default=Path(__file__).resolve().parents[1]/'dist/dc_gd_integrated_v2.srec')
    args = parser.parse_args()
    segments, entry = parse_srec(args.srec)
    with serial.Serial(args.data_port, 57600, timeout=15, write_timeout=15) as port:
        time.sleep(.3); port.reset_input_buffer(); port.write(b'V')
        version = port.read_until(b'\r')
        assert b'dcload-serial' in version, 'Expected dcload-serial idle; upload aborted'
        print('Loader:', repr(version), flush=True)
        for address, data in segments:
            port.write(b'B'); assert exact(port, 1) == b'B'
            uint(port, address); uint(port, len(data))
            for offset in range(0, len(data), 1024):
                chunk = data[offset:offset+1024]
                port.write(b'U'); uint(port, len(chunk)); port.write(chunk)
                port.write(bytes([functools.reduce(operator.xor, chunk, 0)]))
                assert exact(port, 1) == b'G'
            assert read_ram(port, address, len(data)) == data, 'RAM readback mismatch'
            print(f'Uploaded and readback verified: {address:#x}, {len(data)} bytes', flush=True)
        port.write(b'A'); assert exact(port, 1) == b'A'
        uint(port, entry); uint(port, 0); port.flush()
    print('Executing; waiting for receiver P handshake. Swap discs after rotation stops.')


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('Do not run this verification tool with python -O')
    main()
