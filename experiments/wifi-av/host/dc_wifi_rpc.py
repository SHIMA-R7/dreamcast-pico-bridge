"""MAC-verified TCP -> SPI -> Pico UART transport. Never retries a UART write."""
import binascii,json,secrets,socket,struct,time
from bridge import Bridge
class DcWifiPort:
 def __init__(self,usb_port,expected_mac):
  b=Bridge(usb_port,expected_mac)
  try:
   state=b.identity;assert state['firmware']=='pico-dc-wifi-bridge'
   if not state['wifi']:b.command('WIFISAVED')
   for _ in range(30):
    if state['wifi']:break
    time.sleep(1);state=json.loads(b.command('STATUS'))
   assert state['wifi'];self.identity=state;self.ip=state['ip'];self.expected_mac=expected_mac.lower()
  finally:b.close()
  self.request=secrets.randbits(30);self.timeout=15;self._baudrate=57600;self.closed=False;self.requests=0
 def rpc(self,op,arg=0,payload=b''):
  assert not self.closed and 1<=op<=8 and len(payload)<=2048
  self.request=(self.request+1)&0x7fffffff;request=self.request
  header=struct.pack('<4sIIII',b'RPC1',op,arg,request,len(payload));body=header+payload
  def exact(s,n):
   out=bytearray()
   while len(out)<n:
    b=s.recv(n-len(out))
    if not b:raise RuntimeError('RPC connection closed; command is not retried')
    out.extend(b)
   return bytes(out)
  with socket.create_connection((self.ip,3337),10) as s:
   s.settimeout(10);s.setsockopt(socket.IPPROTO_TCP,socket.TCP_NODELAY,1)
   greeting=bytearray()
   while not greeting.endswith(b'\n') and len(greeting)<128:greeting.extend(exact(s,1))
   assert greeting.strip().lower()==f'dcrmac {self.expected_mac}'.encode(),'Wrong ESP endpoint; no command sent'
   s.sendall(body+struct.pack('<I',binascii.crc32(body)))
   prefix=exact(s,8);assert prefix[:4]==b'RSP1';n=struct.unpack('<I',prefix[4:])[0];assert 32<=n<=4128
   compact=exact(s,n)
  full=compact[:-4]+bytes(16384-n)+compact[-4:]
  assert binascii.crc32(full[:-4])==struct.unpack('<I',full[-4:])[0],'Pico response frame CRC'
  magic,_,errors,responseop,replyid,status,length=struct.unpack('<7I',full[:28])
  assert magic==0x314b4e4c and errors==0 and responseop==(op|0x80000000) and replyid==request and length==n-32
  if status:raise RuntimeError(f'Pico UART RPC op{op} status{status}')
  self.requests+=1;return full[28:28+length]
 def start(self):return struct.unpack('<I',self.rpc(1,57600))[0]
 def stop(self):return self.rpc(4)
 def status(self):
  raw=self.rpc(6);active,baud,pending,dropped=struct.unpack('<IIII',raw[:16]);result={'uart_active':bool(active),'actual_baud':baud,'pending_bytes':pending,'rx_dropped':dropped}
  if len(raw) in (40,48,64,72,88,96,104):
   sync,fault,pins,pc,remaining,live=struct.unpack('<IIIIII',raw[16:40]);result.update(sync=bool(sync),sync_fault=bool(fault),timeout_pins=pins,timeout_pc=pc,timeout_remaining=remaining,live_pins=live)
   if len(raw)>=48:
    sync_bytes,sync_us=struct.unpack('<II',raw[40:48]);result.update(sync_bytes=sync_bytes,sync_us=sync_us,sync_bytes_per_second=sync_bytes*1000000/sync_us if sync_us else None)
  return result
 def write(self,data):
  data=bytes(data);assert len(data)<=2048
  n=struct.unpack('<I',self.rpc(2,len(data),data))[0];assert n==len(data);return n
 def read(self,count):
  out=bytearray();deadline=time.monotonic()+self.timeout
  while len(out)<count and time.monotonic()<deadline:
   ms=max(1,min(1000,int((deadline-time.monotonic())*1000)))
   out.extend(self.rpc(3,min(4096,count-len(out)),struct.pack('<I',ms)))
  return bytes(out)
 def read_until(self,expected=b'\r'):
  out=bytearray();deadline=time.monotonic()+self.timeout
  while not out.endswith(expected) and len(out)<256 and time.monotonic()<deadline:
   b=self.read(1)
   if not b:break
   out.extend(b)
  return bytes(out)
 def reset_input_buffer(self):self.rpc(5)
 def flush(self):pass
 @property
 def baudrate(self):return self._baudrate
 @baudrate.setter
 def baudrate(self,value):
  assert value in (57600,781250,1562500);self.rpc(7,value);self._baudrate=value;time.sleep(.03);self.reset_input_buffer()
 def close(self):self.closed=True
if __name__=='__main__':
 import argparse
 a=argparse.ArgumentParser();a.add_argument('--esp-port',required=True);a.add_argument('--esp-mac',required=True);args=a.parse_args()
 p=DcWifiPort(args.esp_port,args.esp_mac)
 try:print(json.dumps({'target':p.identity,'pico':p.status()},indent=2))
 finally:p.close()
