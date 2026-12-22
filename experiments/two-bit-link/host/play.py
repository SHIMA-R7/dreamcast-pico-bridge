"""Measure 6th PV playback over the verified two-bit Pico link."""
import argparse
import binascii
from datetime import datetime
import json
from pathlib import Path
import statistics
import struct
import sys
import time

import lz4.block
import numpy as np

BASE=Path(__file__).resolve().parents[1]
ROOT=BASE.parents[1]
sys.path.insert(0,str(ROOT/'experiments/wifi-av/host'))
sys.path.insert(0,str(ROOT/'host'))
import play_dc_fullscreen_audio as old
from dc_wifi_rpc import DcWifiPort
from dc_wifi_bulk import write_bulk
import upload

def exact(port,n):
    data=upload.exact(port,n)
    if len(data)!=n:raise RuntimeError(f'Dreamcast receipt length {len(data)}/{n}')
    return data

def uart_command(port,packet):
    for offset in range(0,len(packet),2048):
        write_bulk(port,packet[offset:offset+2048])
    return struct.unpack('<4sIIII',exact(port,20))

def wait_ready(port,seconds=10):
    deadline=time.monotonic()+seconds
    state=port.status()
    while not (state['live_pins'] & (1<<18)) and time.monotonic()<deadline:
        time.sleep(.02);state=port.status()
    assert state['live_pins'] & (1<<18) and not state['sync_fault'],state
    return state

def upload_audio(port,data):
    assert 0<len(data)<=16000*110
    whole=binascii.crc32(data)
    reply=uart_command(port,struct.pack('<4sII',b'AUS4',len(data),whole))
    assert reply==(b'ACK4',len(data),0,0,0),reply
    began=time.monotonic()
    for offset in range(0,len(data),16344):
        chunk=data[offset:offset+16344]
        packet=struct.pack('<4sIII',b'AUD4',offset,len(chunk),binascii.crc32(chunk))+chunk
        reply=uart_command(port,packet)
        assert reply==(b'AOK4',binascii.crc32(chunk),offset+len(chunk),0,0),(offset,reply)
        if offset//16344%20==0:print(f'Audio uploaded {offset+len(chunk)}/{len(data)}',flush=True)
    return {'bytes':len(data),'crc32':f'{whole:08x}','seconds':time.monotonic()-began}

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--duration',type=float,default=8)
    parser.add_argument('--video-only',action='store_true',help='Isolate the two-bit video path')
    parser.add_argument('--esp-port',required=True)
    parser.add_argument('--esp-mac',required=True)
    parser.add_argument('--video-rgb24',type=Path,required=True,help='160x120 RGB24, 10 source frames/s')
    parser.add_argument('--audio-pcm8',type=Path,help='Optional 16kHz signed PCM8 mono; experimental')
    parser.add_argument('--capture-dir',type=Path,help='FC Capture command/status directory')
    parser.add_argument('--report',type=Path)
    args=parser.parse_args()
    assert 1<=args.duration<=103.7
    assert args.video_only or args.audio_pcm8 is not None,'Pass --audio-pcm8 or --video-only'
    frames=old.decode(args.video_rgb24)
    audio=args.audio_pcm8.read_bytes() if args.audio_pcm8 else b''
    report={'date':datetime.now().isoformat(),'source':str(args.video_rgb24),'source_fps':10,
            'resolution':[160,120],'output_resolution':[640,480],
            'transport':'PC-WiFi-ESP32-SPI-Pico-two-bit-Dreamcast',
            'audio':'none' if args.video_only else 'preloaded 16kHz PCM8 mono',
            'duration_requested':args.duration,
            'frames':[],'skipped_indices':[],'complete':False}
    out=args.report or BASE/'out'/('playback-'+datetime.now().strftime('%Y%m%d-%H%M%S')+'.json')
    out.parent.mkdir(parents=True,exist_ok=True)
    port=None;recording=False;sync=False
    def save():out.write_text(json.dumps(report,indent=2,default=str),encoding='utf-8')
    try:
        port=DcWifiPort(args.esp_port,args.esp_mac)
        status=port.status()
        assert not status['sync'] and not status['rx_dropped'],status
        old.load(port,BASE/'dist/av_receiver.srec')
        report['receiver_readback']=True
        if not args.video_only:report['audio_upload']=upload_audio(port,audio)
        if args.capture_dir:
            assert not old.capture_state(args.capture_dir)['recording']
            old.capture(args.capture_dir,'record');recording=True
            deadline=time.monotonic()+10
            while not old.capture_state(args.capture_dir)['recording'] and time.monotonic()<deadline:time.sleep(.1)
            capture=old.capture_state(args.capture_dir);assert capture['recording'],capture
            report['recording_mkv']=capture['recording_file']
        if not args.video_only:
            assert uart_command(port,b'AUG4')==(b'AGO4',binascii.crc32(audio),len(audio),0,0)
            report['aica_start']=[v.hex() if isinstance(v,bytes) else v for v in uart_command(port,b'AQS4')]
        write_bulk(port,b'SYN3')
        assert exact(port,4)==b'ARM3'
        port.baudrate=57600
        port.rpc(8);sync=True
        report['pico_armed']=wait_ready(port,15)
        start=time.monotonic();idx=0;previous=None;count=0
        while idx<len(frames) and idx/10<args.duration:
            due=start+idx/10
            if time.monotonic()<due:time.sleep(due-time.monotonic())
            latest=int((time.monotonic()-start)*10)
            if latest>idx:
                report['skipped_indices'].extend(range(idx,min(latest,len(frames))))
                idx=latest
            if idx>=len(frames) or idx/10>=args.duration:break
            image=np.array(frames[idx],copy=True)
            mode,payload,tiles=old.encode(image,previous)
            compressed=lz4.block.compress(payload,store_size=False,mode='high_compression',compression=9)
            if len(compressed)<len(payload):mode+=2;payload=compressed
            crc=binascii.crc32(image.tobytes())
            packet=struct.pack('<4sIII',b'RDI4',mode,len(payload),crc)+payload
            padded=(len(packet)+2047)&~2047
            assert padded<=12288,(idx,padded)
            packet+=bytes(padded-len(packet))
            began=time.monotonic()
            parts=[]
            for off in range(0,len(packet),2048):
                wait_ready(port)
                parts.append(write_bulk(port,packet[off:off+2048]))
            reply=exact(port,20)
            done,actual,accepted,flags,overruns=struct.unpack('<4sIIII',reply)
            if (done,actual,accepted,flags,overruns)!=(b'DONE',crc,count+1,0,0):
                raise AssertionError((idx,done,actual,accepted,flags,overruns,crc))
            count+=1;previous=image
            report['frames'].append({'source_index':idx,'dc_frame':count,'mode':mode,
                                     'payload_bytes':len(payload),'packet_bytes':padded,'tiles':tiles,
                                     'seconds':time.monotonic()-began,'bulk_parts':parts})
            idx+=1
            if count%20==0:
                print(f'{time.monotonic()-start:.1f}s frames={count} skipped={len(report["skipped_indices"])}',flush=True)
                save()
        remaining=args.duration-(time.monotonic()-start)
        if remaining>0:time.sleep(remaining)
        wait_ready(port)
        write_bulk(port,b'END4'+bytes(2044))
        end=struct.unpack('<4sIIII',exact(port,20))
        assert end==(b'RTO4',1,count,0,0),end
        port.start();sync=False
        report['pico_final']=port.status()
        report['wall_seconds']=time.monotonic()-start
        report['displayed_frames']=count
        report['fps']=count/report['wall_seconds']
        report['frame_transfer_seconds_mean']=statistics.mean(f['seconds'] for f in report['frames'])
        report['complete']=True
        if args.capture_dir:
            old.capture(args.capture_dir,'snapshot')
            import shutil
            shutil.copyfile(args.capture_dir/'capture-latest.jpg',out.with_name(out.stem+'-capture.jpg'))
    except Exception as exc:
        report['error']=f'{type(exc).__name__}: {exc}'
        if port:
            try:report['pico_after_error']=port.status()
            except Exception:pass
        raise
    finally:
        if port:port.close()
        save()
        if recording:
            old.capture(args.capture_dir,'stop');deadline=time.monotonic()+60
            while time.monotonic()<deadline:
                state=old.capture_state(args.capture_dir)
                if not state['recording'] and state['status'].startswith('保存しました'):
                    report['recording_mp4']=state['output'];report['recording_confirmed']=True;break
                time.sleep(.5)
            save()
        print('Report:',out,flush=True)

if __name__=='__main__':main()
