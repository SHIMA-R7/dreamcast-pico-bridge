"""CRC-verified Dreamcast/Pico two-bit physical-link benchmark."""
import argparse
import binascii
from datetime import datetime
import functools
import json
import operator
from pathlib import Path
import struct
import sys
import time

BASE=Path(__file__).resolve().parents[1]
ROOT=BASE.parents[1]
sys.path.insert(0,str(ROOT/'experiments/wifi-av/host'))
sys.path.insert(0,str(ROOT/'host'))
from dc_wifi_bulk import write_bulk
from dc_wifi_rpc import DcWifiPort
import upload

def load(port,srec):
    segments,entry=upload.parse_srec(srec)
    if not port.status()['uart_active']:port.start()
    port.baudrate=57600
    port.write(b'V')
    assert b'dcload-serial' in port.read_until(),'Dreamcast must show dcload idle'
    for address,data in segments:
        port.write(b'B');assert upload.exact(port,1)==b'B'
        upload.uint(port,address);upload.uint(port,len(data))
        for off in range(0,len(data),1024):
            part=data[off:off+1024]
            port.write(b'U');upload.uint(port,len(part));port.write(part)
            port.write(bytes([functools.reduce(operator.xor,part,0)]))
            assert upload.exact(port,1)==b'G'
        assert upload.read_ram(port,address,len(data))==data
    port.write(b'A');assert upload.exact(port,1)==b'A'
    upload.uint(port,entry);upload.uint(port,0)
    assert upload.exact(port,4)==b'RDY3'
    port.write(b'SYN3');assert upload.exact(port,4)==b'ARM3'
    port.rpc(8)

def wait_ready(port,seconds=15):
    deadline=time.monotonic()+seconds
    state=port.status()
    while not (state['live_pins']&(1<<18)) and time.monotonic()<deadline:
        time.sleep(.05);state=port.status()
    assert state['live_pins']&(1<<18) and not state['sync_fault'],state

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--esp-port',required=True)
    p.add_argument('--esp-mac',required=True)
    p.add_argument('--blocks',type=int,default=1024)
    p.add_argument('--srec',type=Path,default=BASE/'dist/bench_receiver.srec')
    p.add_argument('--report',type=Path)
    args=p.parse_args()
    assert __debug__ and 1<=args.blocks<=10000
    out=args.report or BASE/'out'/('bench-'+datetime.now().strftime('%Y%m%d-%H%M%S')+'.json')
    out.parent.mkdir(parents=True,exist_ok=True)
    report={'date':datetime.now().isoformat(),'blocks_requested':args.blocks,'complete':False}
    port=DcWifiPort(args.esp_port,args.esp_mac)
    try:
        load(port,args.srec)
        wait_ready(port)
        for seq in range(1,args.blocks+1):
            data=bytes((i*73+seq*19+(i>>3)*17)&255 for i in range(1024))
            crc=binascii.crc32(data)
            packet=struct.pack('<4sIII',b'LNK1',seq,1024,crc)+data
            write_bulk(port,packet)
            kind,actual,accepted=struct.unpack('<4sII',upload.exact(port,12))
            assert (kind,actual,accepted)==(b'DONE',crc,seq),(seq,kind,actual,accepted)
            if seq%100==0:print('CRC matched through block',seq,flush=True)
        state=port.status()
        assert state['sync_bytes']==1040*args.blocks and state['rx_dropped']==0 and not state['sync_fault'],state
        report.update(complete=True,accepted_blocks=args.blocks,payload_bytes=1024*args.blocks,
                      wire_bytes=state['sync_bytes'],physical_us=state['sync_us'],
                      physical_payload_bytes_per_second=1024*args.blocks*1000000/state['sync_us'],
                      pico_rx_dropped=state['rx_dropped'],pico_sync_fault=state['sync_fault'])
    except Exception as exc:
        report['error']=f'{type(exc).__name__}: {exc}'
        raise
    finally:
        port.close()
        out.write_text(json.dumps(report,indent=2),encoding='utf-8')
        print('Report:',out,flush=True)

if __name__=='__main__':main()
