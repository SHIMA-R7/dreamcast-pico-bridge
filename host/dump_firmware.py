"""Read own Dreamcast boot ROM and flash twice through dcload E commands.

Requires a fresh dcload idle and Pico UART mode. Does not write console memory.
Run before uploading/executing the GD-ROM program, or after a full reset.
"""
import argparse
from pathlib import Path
import serial
import serial.tools.list_ports
import time,struct,functools,operator,hashlib,json


def exact(port,count):
    data=port.read(count)
    if len(data)!=count:raise RuntimeError(f'Short read {len(data)}/{count}')
    return data


def uint(port,value):
    data=struct.pack('<I',value)
    for byte in data:
        port.write(bytes([byte]));port.flush();time.sleep(.003)
    assert exact(port,4)==data,'Parameter echo mismatch'


def speed(port,rate):
    port.write(b'S');assert exact(port,1)==b'S';uint(port,rate)
    time.sleep(.1);port.baudrate=rate;time.sleep(.1);uint(port,0xdeadbeef)
    assert exact(port,4)==struct.pack('<I',0xdeadbeef)


def readblock(port,address,count):
    port.write(b'E');assert exact(port,1)==b'E';uint(port,address);uint(port,count)
    assert exact(port,1)==b'U' and struct.unpack('<I',exact(port,4))[0]==count
    data=exact(port,count);checksum=exact(port,1)[0]
    good=functools.reduce(operator.xor,data,0)==checksum
    port.write(b'G' if good else b'B');port.flush();assert good,'Device block XOR mismatch'
    return data


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--data-port',required=True)
    parser.add_argument('--control-port',required=True)
    parser.add_argument('--output',required=True,type=Path)
    parser.add_argument('--device-serial',help='Optional expected Pico USB serial number')
    parser.add_argument('--baud',type=int,default=1562500)
    args=parser.parse_args()
    assert args.data_port!=args.control_port
    devices={p.device:p for p in serial.tools.list_ports.comports()}
    ports=[devices[p] for p in (args.data_port,args.control_port)]
    assert all(p.vid==0x2e8a and p.pid==0x000a for p in ports),'Expected Pico dual CDC'
    assert ports[0].serial_number and ports[0].serial_number==ports[1].serial_number,'Ports belong to different Picos'
    if args.device_serial:assert ports[0].serial_number==args.device_serial
    with serial.Serial(args.control_port,57600,timeout=1,write_timeout=2) as control:
        control.reset_input_buffer();control.write(b'STATUS\n');assert control.read_until(b'\n')==b'UART\n'
    root=args.output;root.mkdir(parents=True,exist_ok=False)
    report={'complete':False,'source':'Own Dreamcast via dcload read-only E commands','files':[]}
    with serial.Serial(args.data_port,57600,timeout=12,write_timeout=3) as port:
        if hasattr(port,'set_buffer_size'):port.set_buffer_size(rx_size=1048576,tx_size=65536)
        port.reset_input_buffer();port.write(b'V');assert b'dcload-serial' in port.read_until(b'\r')
        baseline=readblock(port,0xa0000000,256);assert len(set(baseline))>8,'Boot ROM looks empty or inaccessible'
        speed(port,args.baud);started=time.monotonic()
        try:
            for name,address,size in [('dc_boot.bin',0xa0000000,2097152),('dc_flash.bin',0xa0200000,131072)]:
                reads=[]
                for run in range(2):
                    data=bytearray()
                    for offset in range(0,size,32768):data.extend(readblock(port,address+offset,min(32768,size-offset)))
                    data=bytes(data);assert len(data)==size
                    (root/(name if run==0 else name+'.second-read')).write_bytes(data);reads.append(data)
                    print(json.dumps({'file':name,'pass':run+1,'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()}),flush=True)
                assert reads[0]==reads[1],name+' independent reads differ'
                if name=='dc_boot.bin':assert reads[0][:256]==baseline
                disk=(root/name).read_bytes();assert disk==reads[0]
                report['files'].append({'file':name,'bytes':size,'sha256':hashlib.sha256(disk).hexdigest(),'md5':hashlib.md5(disk).hexdigest(),'two_reads_identical':True,'disk_readback_ok':True,'device_block_xor_ok':True})
            report.update(complete=True,seconds=time.monotonic()-started)
            print('COMPLETE',str(root),report['seconds'],flush=True)
        finally:
            (root/'manifest.json').write_text(json.dumps(report,indent=2))
            speed(port,57600)


if __name__=='__main__':
    if not __debug__:raise RuntimeError('Do not run this verification tool with python -O')
    main()
