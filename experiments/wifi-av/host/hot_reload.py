"""Return the AV receiver to resident dcload and load another SREC without power cycling."""
import argparse
from pathlib import Path
import struct
import time

from dc_wifi_bulk import write_bulk
from dc_wifi_rpc import DcWifiPort
from play_dc_fullscreen_audio import BASE, load


def capability(port):
    _, reply = write_bulk(port, b'CAP4', 16360, receipt=True)
    magic, version, frames, errors, overruns = struct.unpack('<4sIIII', reply)
    assert (magic, version, errors, overruns) == (b'CAP4', 1, 0, 0), reply
    return frames


def to_loader(port):
    state = port.status()
    assert state['uart_active'] and state['rx_dropped'] == 0, state
    assert any(abs(state['actual_baud'] / rate - 1) < .01 for rate in (781250, 1562500)), state
    frames = capability(port)
    _, reply = write_bulk(port, b'RET4', 16360, receipt=True)
    magic, version, returned_frames, errors, overruns = struct.unpack('<4sIIII', reply)
    assert (magic, version, returned_frames, errors, overruns) == (b'RTO4', 1, frames, 0, 0), reply
    port.baudrate = 57600
    time.sleep(.5)
    port.write(b'V')
    version_text = port.read_until()
    assert b'dcload-serial' in version_text, ('dcload did not return', version_text)
    print('Returned to dcload:', repr(version_text), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('install', 'return', 'reload'))
    parser.add_argument('--esp-port', required=True)
    parser.add_argument('--esp-mac', required=True)
    parser.add_argument('--srec', type=Path, default=BASE/'dist/receiver.srec')
    args = parser.parse_args()
    port = DcWifiPort(args.esp_port, args.esp_mac)
    try:
        if args.action in ('return', 'reload'):
            to_loader(port)
        if args.action in ('install', 'reload'):
            load(port, args.srec)
            assert capability(port) == 0
            print('Hot-return receiver installed', flush=True)
    finally:
        port.close()


if __name__ == '__main__':
    main()
