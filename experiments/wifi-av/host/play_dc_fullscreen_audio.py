"""Play cropped full-screen RGB332 video with Dreamcast AICA PCM8 audio."""
import binascii
import argparse
from datetime import datetime
import json
from pathlib import Path
import statistics
import struct
import sys
import time
import numpy as np
from dc_wifi_rpc import DcWifiPort
from dc_wifi_bulk import write_bulk

BASE=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(Path(__file__).resolve().parents[3]/'host'))
import upload
W,H=160,120

def speed(port,bps):
    port.write(struct.pack('<4sI',b'SPD1',bps))
    assert upload.exact(port,8)==struct.pack('<4sI',b'SWCH',bps)
    port.baudrate=bps
    port.write(b'P')
    assert upload.exact(port,8)==struct.pack('<4sI',b'FAST',bps)
    print(f'UART negotiated: {bps}',flush=True)

def load(port,srec):
    import functools,operator
    segments,entry=upload.parse_srec(srec)
    if not port.status()['uart_active']:port.start()
    port.baudrate=57600
    for attempt in range(3):
        port.write(b'V')
        if b'dcload-serial' in port.read_until():break
        time.sleep(.3)
    else:raise AssertionError('Dreamcast must be at dcload idle')
    for address,data in segments:
        port.write(b'B');assert upload.exact(port,1)==b'B'
        upload.uint(port,address);upload.uint(port,len(data))
        for off in range(0,len(data),1024):
            chunk=data[off:off+1024];port.write(b'U');upload.uint(port,len(chunk));port.write(chunk)
            port.write(bytes([functools.reduce(operator.xor,chunk,0)]));assert upload.exact(port,1)==b'G'
        assert upload.read_ram(port,address,len(data))==data
    port.write(b'A');assert upload.exact(port,1)==b'A'
    upload.uint(port,entry);upload.uint(port,0);assert upload.exact(port,4)==b'RDY4'
    speed(port,1562500)
    print('AV receiver loaded and RAM readback verified',flush=True)

def encode(image,previous):
    if previous is None:return 0,image.tobytes(),300
    tiles=image.reshape(15,8,20,8).transpose(0,2,1,3).reshape(300,64)
    old=previous.reshape(15,8,20,8).transpose(0,2,1,3).reshape(300,64)
    changed=np.any(tiles!=old,axis=1)
    mask=np.packbits(changed,bitorder='little').tobytes()
    delta=mask+tiles[changed].tobytes()
    if len(delta)>=19200:return 0,image.tobytes(),300
    return 1,delta,int(changed.sum())

def send(port,image,previous,number,lz4_enabled=False,lz4_level=0):
    mode,payload,tiles=encode(image,previous)
    raw_bytes=len(payload)
    if lz4_enabled:
        import lz4.block
        compressed=lz4.block.compress(payload,store_size=False,
            mode='high_compression' if lz4_level else 'fast',compression=lz4_level)
        if len(compressed)<len(payload):mode+=2;payload=compressed
    crc=binascii.crc32(image.tobytes())
    packet=struct.pack('<4sIII',b'RDI4',mode,len(payload),crc)+payload
    begin=time.monotonic();bulk,reply=write_bulk(port,packet,16360,receipt=True)
    done,actual,count,flags,overruns=struct.unpack('<4sIIII',reply)
    assert done==b'DONE' and actual==crc and count==number and flags==overruns==0,(done,actual,count,flags,overruns)
    return {'frame':count,'mode':mode,'bytes':len(payload),'raw_bytes':raw_bytes,'tiles':tiles,'crc32':f'{crc:08x}',
            'seconds':time.monotonic()-begin,'bulk':bulk}

def upload_audio(port,data):
    assert 0<len(data)<=16000*110
    whole=binascii.crc32(data)
    _,reply=write_bulk(port,struct.pack('<4sII',b'AUS4',len(data),whole),16360,receipt=True)
    assert struct.unpack('<4sIIII',reply)==(b'ACK4',len(data),0,0,0),reply
    start=time.monotonic()
    for offset in range(0,len(data),16344):
        chunk=data[offset:offset+16344]
        packet=struct.pack('<4sIII',b'AUD4',offset,len(chunk),binascii.crc32(chunk))+chunk
        _,reply=write_bulk(port,packet,16360,receipt=True)
        assert struct.unpack('<4sIIII',reply)==(b'AOK4',binascii.crc32(chunk),offset+len(chunk),0,0),(offset,reply)
        if offset//16344%20==0:print(f'Audio uploaded {offset+len(chunk)}/{len(data)}',flush=True)
    return {'bytes':len(data),'crc32':f'{whole:08x}','seconds':time.monotonic()-start,
            'chunks':(len(data)+16343)//16344}

def start_audio(port,data):
    _,reply=write_bulk(port,b'AUG4',16360,receipt=True)
    assert struct.unpack('<4sIIII',reply)==(b'AGO4',binascii.crc32(data),len(data),0,0),reply

def query_audio(port):
    _,reply=write_bulk(port,b'AQS4',16360,receipt=True)
    magic,position,voice,mixer,arm=struct.unpack('<4sIIII',reply)
    assert magic==b'AQS4',reply
    return {'position':position,'voice_control':f'{voice:08x}',
            'mixer':f'{mixer:08x}','arm_control':f'{arm:08x}'}

def query_audio_detail(port):
    _,reply=write_bulk(port,b'AQD4',16360,receipt=True)
    magic,route,volume,pitch,pcm=struct.unpack('<4sIIII',reply)
    assert magic==b'AQD4',reply
    return {'route':f'{route:08x}','volume_filter':f'{volume:08x}',
            'pitch':f'{pitch:08x}','pcm_first_word':f'{pcm:08x}'}

def stop_audio(port,count):
    _,reply=write_bulk(port,b'AUX4',16360,receipt=True)
    assert struct.unpack('<4sIIII',reply)==(b'AXO4',0,count,0,0),reply

def decode(video):
    assert video.stat().st_size%(W*H*3)==0,'RGB24 file must contain 160x120 frames'
    raw=np.memmap(video,dtype=np.uint8,mode='r').reshape(-1,H,W,3)
    return (raw[:,:,:,0]&0xe0)|((raw[:,:,:,1]>>3)&0x1c)|(raw[:,:,:,2]>>6)

def capture_state(folder):
    state=folder/'capture-status.json'
    assert time.time()-state.stat().st_mtime<10,'Capture status is stale'
    return json.loads(state.read_text(encoding='utf8'))

def capture(folder,command):
    path=folder/'capture-command.txt'
    assert not path.exists(),'Another capture command is pending'
    path.write_text(command,encoding='ascii')
    deadline=time.monotonic()+5
    while path.exists() and time.monotonic()<deadline:time.sleep(.05)
    assert not path.exists(),'Capture command was not consumed'

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--esp-port',required=True,help='USB serial port of the CP2102 ESP32')
    parser.add_argument('--esp-mac',required=True,help='Wi-Fi MAC of that ESP32, for endpoint verification')
    parser.add_argument('--video-rgb24',type=Path,required=True,help='160x120 RGB24 raw video at 10 fps')
    parser.add_argument('--audio-pcm8',type=Path,required=True,help='16 kHz signed mono PCM8 raw audio')
    parser.add_argument('--srec',type=Path,default=BASE/'dist/receiver.srec')
    parser.add_argument('--capture-dir',type=Path,help='Optional FC Capture command/status directory')
    parser.add_argument('--report-dir',type=Path,default=BASE/'out')
    parser.add_argument('--running',action='store_true',help='Reuse the already running full-screen/audio receiver')
    parser.add_argument('--reuse-audio',action='store_true',help='Audio was already uploaded and verified')
    parser.add_argument('--duration',type=float,help='Play this many seconds; defaults to audio duration')
    parser.add_argument('--video-baud',type=int,default=1562500,choices=[781250,1562500])
    parser.add_argument('--preflight-audio-seconds',type=float,default=0)
    parser.add_argument('--start-frame',type=int,default=0)
    parser.add_argument('--lz4',action='store_true',help='Compress video packets with LZ4')
    parser.add_argument('--lz4-level',type=int,default=0,choices=[0,9],help='0=fast, 9=smaller packets')
    args=parser.parse_args()
    assert 0<=args.preflight_audio_seconds<=5
    assert not args.reuse_audio or args.running
    frames=decode(args.video_rgb24);audio=args.audio_pcm8.read_bytes()
    assert 0<len(audio)<=16000*110
    duration=args.duration if args.duration is not None else len(audio)/16000
    assert 0<duration<=min(len(audio)/16000,110)
    assert len(frames)>0
    args.report_dir.mkdir(parents=True,exist_ok=True)
    cap=args.capture_dir
    report={'date':datetime.now().isoformat(),'source_video':str(args.video_rgb24),
        'source_audio':str(args.audio_pcm8),'sample_fps':10,
        'resolution':[W,H],'display_resolution':[640,480],'display':'4x crop-to-fill',
        'color':'RGB332','lz4':args.lz4,'lz4_level':args.lz4_level,
        'audio_transmitted':True,'audio_format':'PCM8 signed mono 16kHz',
        'audio_bytes':len(audio),'duration':duration,'uart_baud':args.video_baud,
        'complete':False,'frames':[]}
    out=args.report_dir/('playback-'+datetime.now().strftime('%Y%m%d-%H%M%S')+'.json')
    def save():out.write_text(json.dumps(report,indent=2),encoding='utf8')
    port=DcWifiPort(args.esp_port,args.esp_mac);recording=False
    try:
        if args.running:
            state=port.status()
            assert state['uart_active'] and abs(state['actual_baud']/args.video_baud-1)<.01 and state['rx_dropped']==0,state
            port._baudrate=args.video_baud;report['receiver_reused']=True
        else:
            load(port,args.srec);report['ram_readback']=True
        if args.lz4:
            _,capability=write_bulk(port,b'CAP4',16360,receipt=True)
            magic,version,_,errors,overruns=struct.unpack('<4sIIII',capability)
            assert (magic,version,errors,overruns)==(b'CAP4',1,0,0),'Receiver lacks LZ4 support'
        if not args.reuse_audio:
            report['audio_upload']=upload_audio(port,audio);save()
        else:report['audio_reused']=True
        if not args.running and args.video_baud!=1562500:speed(port,args.video_baud)
        if args.preflight_audio_seconds:
            start_audio(port,audio)
            preflight=[];t0=time.monotonic()
            while time.monotonic()-t0<args.preflight_audio_seconds:
                time.sleep(.2)
                s=query_audio(port);s['elapsed']=time.monotonic()-t0;preflight.append(s)
            stop_audio(port,len(audio))
            report['audio_preflight']=preflight;save()
        if cap:
            assert not capture_state(cap)['recording'];capture(cap,'record');recording=True
            deadline=time.monotonic()+10
            while not capture_state(cap)['recording'] and time.monotonic()<deadline:time.sleep(.1)
            cs=capture_state(cap);assert cs['recording'];report['recording_mkv']=cs['recording_file']
        audio_begin=time.monotonic()
        start_audio(port,audio)
        report['audio_start_seconds']=time.monotonic()-audio_begin
        report['aica_start']=query_audio(port)
        report['aica_detail']=query_audio_detail(port)
        start=time.monotonic();previous=None;idx=0;number=args.start_frame;next_update=10
        last_audio_poll=start;report['audio_polls']=[]
        report['skipped_indices']=[]
        while idx<len(frames) and idx/10<duration:
            due=start+idx/10
            if time.monotonic()<due:time.sleep(due-time.monotonic())
            latest=int((time.monotonic()-start)*10)
            if latest>idx:
                report['skipped_indices'].extend(range(idx,min(latest,len(frames))))
                idx=latest
            if idx>=len(frames) or idx/10>=duration:break
            image=np.array(frames[idx],copy=True);number+=1
            r=send(port,image,previous,number,args.lz4,args.lz4_level);r['source_index']=idx
            report['frames'].append(r);previous=image;idx+=1
            if time.monotonic()-last_audio_poll>=.4:
                poll=query_audio(port);poll['elapsed']=time.monotonic()-start
                report['audio_polls'].append(poll);last_audio_poll=time.monotonic()
            elapsed=time.monotonic()-start
            if elapsed>=next_update:
                print(f'{elapsed:.1f}s displayed={len(report["frames"])} skipped={len(report["skipped_indices"])}',flush=True)
                save();next_update+=10
        remaining=duration-(time.monotonic()-start)
        if remaining>0:time.sleep(remaining)
        report['aica_end']=query_audio(port)
        report['aica_detail_end']=query_audio_detail(port)
        stop_audio(port,len(audio))
        report['audio_stopped']=True
        report.update(complete=True,displayed_frames=len(report['frames']),end_dc_frame=number,wall_seconds=time.monotonic()-start,
            average_transfer_seconds=statistics.mean(f['seconds'] for f in report['frames']),
            pico_final=port.status())
        assert report['pico_final']['rx_dropped']==0
        if cap:
            capture(cap,'snapshot')
            import shutil
            shutil.copyfile(cap/'capture-latest.jpg',args.report_dir/(out.stem+'-capture.jpg'))
    except Exception as exc:
        report['error']=f'{type(exc).__name__}: {exc}';raise
    finally:
        port.close();save()
        if recording:
            capture(cap,'stop');deadline=time.monotonic()+60
            while time.monotonic()<deadline:
                cs=capture_state(cap)
                if not cs['recording'] and cs.get('output'):
                    report['recording_mp4']=cs['output'];report['recording_export_confirmed']=True;break
                time.sleep(.5)
            save()
        print('Report:',out,flush=True)

if __name__=='__main__':main()
