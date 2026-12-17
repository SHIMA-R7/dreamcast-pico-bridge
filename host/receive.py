"""Receive a full GD-ROM via Pico SPI, verify, and create verified/disc.gdi."""
import argparse
from protocol import *
from finalize_integrated import canonicalize


class IntegratedDecoder(Decoder):
 def __init__(self, root, expected_volume=None):
  super().__init__(root); self.expected_volume=expected_volume; self.identity=None
 def feed(self, packet):
  magic=packet[:4]; current=self.current
  super().feed(packet)  # Always check packet CRC and sequence before inspecting metadata.
  if magic==b'DCT1':
   for p in self.plans:
    if p['id']>=200:
     track=p['id']%100; number=1 if p['id']<300 else 2
     p['filename']=f'boundary{track:02}-pass{number}.raw'
   self.save()
  if magic==b'DCZ1' and current and current['session']==1 and current['type']==4 and struct.unpack_from('<I',packet,8)[0]==0 and self.identity is None:
   payload=packet[16:-4]; ip=payload[:32768]; pvd=payload[32768:34816]
   assert ip[:16]==b'SEGA SEGAKATANA ' and pvd[:7]==b'\x01CD001\x01', 'Invalid Dreamcast/ISO header'
   self.identity={'volume':pvd[40:72].decode('ascii').strip(),'software_title':ip[128:256].decode('ascii','replace').strip(),'device':ip[32:48].decode('ascii','replace').strip(),'product':ip[64:80].decode('ascii','replace').strip()}
   if self.expected_volume is not None:
    assert self.identity['volume']==self.expected_volume, ('Unexpected disc',self.identity['volume'])
   (self.root/'disc-identity.json').write_text(json.dumps(self.identity,indent=2),encoding='utf-8')
   print('DISC_IDENTITY',json.dumps(self.identity),flush=True)


def main():
 parser=argparse.ArgumentParser(description=__doc__)
 parser.add_argument('--data-port',required=True)
 parser.add_argument('--control-port',required=True)
 parser.add_argument('--output',required=True,type=pathlib.Path,help='New directory; never overwritten')
 parser.add_argument('--expect-volume',help='Optional exact ISO volume label guard')
 parser.add_argument('--timeout-minutes',type=float,default=45,help='Emergency deadline, not a speed claim')
 args=parser.parse_args()
 if args.data_port==args.control_port:parser.error('Data and control ports must differ')
 if args.timeout_minutes<=0:parser.error('Timeout must be positive')
 root=args.output; decoder=IntegratedDecoder(root,args.expect_volume)
 received=queue.Queue(128); stop=threading.Event(); error=[]; capture=bytearray()
 with serial.Serial(args.data_port,57600,timeout=.2,write_timeout=3) as data,serial.Serial(args.control_port,57600,timeout=.5,write_timeout=3) as ctrl:
  def reader():
   try:
    while not stop.is_set():
     chunk=data.read(16384)
     if chunk:received.put(chunk,timeout=2)
   except BaseException as exc:error.append(repr(exc))
  worker=None
  try:
   if hasattr(data,'set_buffer_size'):data.set_buffer_size(rx_size=1048576,tx_size=65536)
   data.reset_input_buffer(); ctrl.reset_input_buffer(); ctrl.write(b'STATUS\n')
   assert ctrl.read_until(b'\n')==b'UART\n', 'Pico is not in UART mode; power-cycle before retrying'
   worker=threading.Thread(target=reader,daemon=True); worker.start()
   data.write(b'P'); data.flush(); time.sleep(.05); ctrl.write(b'SPI ARM\n')
   assert ctrl.read_until(b'\n')==b'SPI ARM accepted\n', 'SPI arm was not acknowledged'
   started=time.monotonic(); deadline=started+args.timeout_minutes*60; report=started
   while not decoder.done:
    if decoder.seq==0 and time.monotonic()-started>60:raise TimeoutError('No initial Dreamcast frame within 60 seconds')
    if time.monotonic()>deadline:raise TimeoutError('Emergency acquisition deadline')
    if error:raise RuntimeError(error)
    try:capture.extend(received.get(timeout=.5))
    except queue.Empty:continue
    while len(capture)>=FRAME:
     frame=bytes(capture[:FRAME]); del capture[:FRAME]
     try:decoder.feed(frame)
     except BaseException:
      (root/'failed-frame.bin').write_bytes(frame);raise
    if time.monotonic()-report>=20:
     count=sum(e['bytes'] for e in decoder.results)+(decoder.position if decoder.current else 0)
     print('PROGRESS',json.dumps({'seconds':round(time.monotonic()-started,1),'logical_bytes':count,'packets':decoder.seq,'current':decoder.current['filename'] if decoder.current else None}),flush=True);report=time.monotonic()
   finished=time.monotonic();stop.set();worker.join(timeout=2)
   ctrl.write(b'SPI STOP\n');ctrl.flush();decoder.verify_files()
   assert decoder.identity is not None, 'No disc identity received'
   elapsed=time.monotonic()-started
   result={'complete':True,'within_30_minutes':elapsed<=1800,'seconds_including_readback':elapsed,'receive_seconds':finished-started,'physical_packets':decoder.seq,'plans':decoder.plans,'results':decoder.results,'drive_stop_return':decoder.stop_code,'gdi':'disc.gdi','note':'Data payloads: 2048 bytes. Audio: 2352 bytes. Separate pregaps. Original streams retained.'}
   (root/'manifest.json').write_text(json.dumps(result,indent=2))
   out,final=canonicalize(root,result,started)
   print('COMPLETE',json.dumps({'verified_gdi':str(out/'disc.gdi'),'seconds':final['seconds_including_all_readback_and_normalization'],'volume':final['audit']['volume']}),flush=True)
  except BaseException as exc:
   (root/'incomplete-receiver-state.json').write_text(json.dumps({'plans':decoder.plans,'results':decoder.results,'done':decoder.done},indent=2))
   (root/'failure.txt').write_text(repr(exc));print('STOPPED',repr(exc),flush=True);raise
  finally:
   stop.set()
   if decoder.file:decoder.file.close()
   ctrl.write(b'SPI STOP\n');ctrl.flush()


if __name__=='__main__':
 if not __debug__:raise RuntimeError('Do not run this verification tool with python -O')
 main()
