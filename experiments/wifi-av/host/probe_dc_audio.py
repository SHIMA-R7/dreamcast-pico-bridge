"""Short AICA output probe using a selected section of PCM8 audio."""
from datetime import datetime
import argparse
import json
from pathlib import Path
import time
from dc_wifi_rpc import DcWifiPort
from play_dc_fullscreen_audio import BASE,load,upload_audio,start_audio,query_audio,query_audio_detail,stop_audio,capture,capture_state

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--esp-port',required=True)
    parser.add_argument('--esp-mac',required=True)
    parser.add_argument('--audio-pcm8',type=Path,required=True)
    parser.add_argument('--srec',type=Path,default=BASE/'dist/receiver.srec')
    parser.add_argument('--capture-dir',type=Path)
    parser.add_argument('--report-dir',type=Path,default=BASE/'out')
    parser.add_argument('--source-start',type=float,default=4)
    parser.add_argument('--source-length',type=float,default=5)
    parser.add_argument('--running',action='store_true')
    parser.add_argument('--probe-seconds',type=float,default=4)
    args=parser.parse_args()
    assert 0<=args.source_start and 0<args.source_length<=110 and 0<args.probe_seconds<=8
    source=args.audio_pcm8.read_bytes()
    lo=int(args.source_start*16000);hi=lo+int(args.source_length*16000)
    data=source[lo:hi]
    assert len(data)==hi-lo and len(data)<=16000*110,'Selected audio section is outside the source or too long'
    report={'date':datetime.now().isoformat(),'audio_source_seconds':[args.source_start,args.source_start+args.source_length],
            'audio_bytes':len(data),'complete':False}
    args.report_dir.mkdir(parents=True,exist_ok=True)
    out=args.report_dir/('audio-probe-'+datetime.now().strftime('%Y%m%d-%H%M%S')+'.json')
    port=DcWifiPort(args.esp_port,args.esp_mac);recording=False
    try:
        if args.running:
            state=port.status()
            assert state['uart_active'] and abs(state['actual_baud']/1562500-1)<.01 and state['rx_dropped']==0,state
            port._baudrate=1562500;report['receiver_reused']=True
        else:load(port,args.srec);report['ram_readback']=True
        report['upload']=upload_audio(port,data)
        if args.capture_dir:
            assert not capture_state(args.capture_dir)['recording']
            capture(args.capture_dir,'record');recording=True
            deadline=time.monotonic()+5
            while not capture_state(args.capture_dir)['recording'] and time.monotonic()<deadline:time.sleep(.05)
            assert capture_state(args.capture_dir)['recording']
            report['recording_mkv']=capture_state(args.capture_dir)['recording_file']
        start_audio(port,data)
        report['aica_start']=query_audio(port)
        report['detail_start']=query_audio_detail(port)
        report['positions']=[]
        t0=time.monotonic()
        while time.monotonic()-t0<args.probe_seconds:
            time.sleep(.2)
            report['positions'].append({'elapsed':time.monotonic()-t0,**query_audio(port)})
        report['detail_end']=query_audio_detail(port)
        stop_audio(port,len(data))
        report['audio_stopped']=True
        report['complete']=True
    except Exception as exc:
        report['error']=f'{type(exc).__name__}: {exc}'
        raise
    finally:
        port.close()
        if recording:
            capture(args.capture_dir,'stop');deadline=time.monotonic()+60
            while time.monotonic()<deadline:
                state=capture_state(args.capture_dir)
                if not state['recording'] and state.get('output'):
                    report['recording_mp4']=state['output'];break
                time.sleep(.2)
        out.write_text(json.dumps(report,indent=2),encoding='utf8')
        print('Report:',out,flush=True)

if __name__=='__main__':main()
