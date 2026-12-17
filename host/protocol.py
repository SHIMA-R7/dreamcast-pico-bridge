import serial,struct,time,binascii,json,pathlib,hashlib,threading,queue
N=65536; FRAME=N+20
class Decoder:
 def __init__(self,root):
  self.root=pathlib.Path(root); self.root.mkdir(parents=True,exist_ok=False)
  self.seq=0; self.plans=[]; self.results=[]; self.current=None; self.done=False; self.file=None; self.stop_code=None
 def save(self):
  (self.root/'manifest.json').write_text(json.dumps({'complete':False,'physical_packets':self.seq,'plans':self.plans,'results':self.results},indent=2))
 def fill_zeros(self,count):
  while count:
   n=min(count,N); data=bytes(n); self.crc=binascii.crc32(data,self.crc); self.sha.update(data); self.file.seek(n,1); self.position+=n; count-=n
 def feed(self,packet):
  assert len(packet)==FRAME
  magic,seq,block,amount=struct.unpack('<4sIII',packet[:16]); payload=packet[16:-4]
  assert seq==self.seq,('Packet missing',self.seq,seq)
  assert binascii.crc32(payload)==struct.unpack('<I',packet[-4:])[0],('CRC32',seq)
  self.seq+=1
  if magic==b'DCF1': raise RuntimeError('Drive read error '+repr(struct.unpack('<6i',payload[:24])))
  if magic==b'DCT1':
   version,count,tracks=struct.unpack('<III',payload[:12]); assert version==1 and 1<=tracks<=99 and tracks<=count<=198
   assert count==block and tracks==amount
   (self.root/'toc.bin').write_bytes(payload[16:832]); self.track_count=tracks
   for i in range(count):
    fields=struct.unpack('<10I',payload[832+i*40:872+i*40]); p=dict(zip(('id','first','bytes','sector_size','chunk_bytes','sectors','type','nominal','session','gap'),fields))
    assert p['type'] in (0,4) and p['sector_size'] in (2048,2352) and p['sector_size']*p['sectors']==p['bytes'] and 0<p['chunk_bytes']<=N
    assert p['chunk_bytes']%p['sector_size']==0 and 150<=p['first']<600000 and 0<p['sectors']<600000 and p['gap'] in (0,1)
    p['filename']=f"pregap{p['id']-100:02}.raw" if p['gap'] else f"track{p['id']:02}."+('iso' if p['type']==4 else 'raw')
    self.plans.append(p)
   assert len({p['id'] for p in self.plans})==count
   self.save(); print('Disc plan:',json.dumps(self.plans),flush=True)
  elif magic==b'DCB1':
   assert self.current is None and len(self.results)<len(self.plans)
   p=self.plans[len(self.results)]; fields=struct.unpack('<10I',payload[:40]); assert tuple(p[k] for k in ('id','first','bytes','sector_size','chunk_bytes','sectors','type','nominal','session','gap'))==fields
   assert amount==p['bytes']; self.current=p; self.position=0; self.crc=0; self.sha=hashlib.sha256(); self.file=(self.root/(p['filename']+'.partial')).open('xb')
   print('Receiving',p['filename'],p['bytes'],'bytes',flush=True)
  elif magic==b'DCZ1':
   p=self.current; assert p is not None
   offset=block*p['chunk_bytes']; assert self.position<=offset<p['bytes'] and amount==min(p['chunk_bytes'],p['bytes']-offset)
   self.fill_zeros(offset-self.position); data=payload[:amount]; self.file.write(data); self.crc=binascii.crc32(data,self.crc); self.sha.update(data); self.position+=amount
  elif magic==b'DCE1':
   p=self.current; assert p is not None and amount==p['bytes'] and block==(p['bytes']+p['chunk_bytes']-1)//p['chunk_bytes']
   self.fill_zeros(amount-self.position); ident,crc=struct.unpack('<II',payload[:8]); assert ident==p['id'] and crc==self.crc,('Logical CRC',ident)
   self.file.truncate(amount); self.file.close(); self.file=None
   source=self.root/(p['filename']+'.partial'); source.rename(self.root/p['filename'])
   self.results.append({'id':p['id'],'file':p['filename'],'bytes':amount,'device_crc32':f'{crc:08x}','sha256':self.sha.hexdigest(),'logical_crc_ok':True})
   self.current=None; self.save(); print('Verified stream',self.results[-1],flush=True)
  elif magic==b'DCD1':
   assert self.current is None and block==len(self.plans)==len(self.results) and amount==self.track_count
   self.stop_code=struct.unpack('<i',payload[:4])[0]; assert self.stop_code==0,('Drive stop failed',self.stop_code)
   self.done=True
  else: raise RuntimeError('Unexpected frame '+repr(magic))
 def verify_files(self):
  for entry in self.results:
   sha=hashlib.sha256(); crc=0; size=0
   with (self.root/entry['file']).open('rb') as f:
    while b:=f.read(1048576): sha.update(b); crc=binascii.crc32(b,crc); size+=len(b)
   assert size==entry['bytes'] and sha.hexdigest()==entry['sha256'] and f'{crc:08x}'==entry['device_crc32']
   entry['disk_readback_ok']=True
  lines=[str(self.track_count)]
  for p in self.plans:
   if not p['gap']: lines.append(f"{p['id']} {p['nominal']-150} {p['type']} {p['sector_size']} {p['filename']} 0")
  assert len(lines)==self.track_count+1
  (self.root/'disc.gdi').write_text('\n'.join(lines)+'\n',encoding='ascii')
