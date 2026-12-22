"""USB control transport. Credentials are never logged by this module."""
import time
import json
import serial
import serial.tools.list_ports
import re

class Bridge:
    def __init__(self, port, expected_mac):
        expected_mac=expected_mac.lower()
        if not re.fullmatch(r'[0-9a-f]{2}(:[0-9a-f]{2}){5}',expected_mac):
            raise ValueError('Pass the target ESP32 MAC address')
        device=next((p for p in serial.tools.list_ports.comports() if p.device.upper()==port.upper()),None)
        if device is None or (device.vid,device.pid)!=(0x10c4,0xea60):
            raise RuntimeError('Expected the CP2102 ESP32 target (VID 10C4, PID EA60); no port opened')
        self.serial=serial.Serial(port=None,baudrate=115200,timeout=.2,write_timeout=5)
        self.serial.dtr=False
        self.serial.rts=False
        self.serial.port=port
        self.serial.open()
        time.sleep(2)
        self.serial.reset_input_buffer()
        self.serial.write(b"\n")
        time.sleep(.05)
        self.serial.reset_input_buffer()
        self.debug=[]
        try:
            self.identity=json.loads(self.command('HELLO',timeout=25))
            if self.identity.get('mac','').lower()!=expected_mac:
                raise RuntimeError('ESP32 MAC does not match the physical CP2102 target')
            self.expected_mac=expected_mac
        except BaseException:
            self.serial.close()
            raise
    def close(self): self.serial.close()
    def command(self, text, timeout=8):
        self.serial.write(text.encode('ascii')+b'\n')
        deadline=time.monotonic()+timeout
        while time.monotonic()<deadline:
            line=self.serial.readline()
            if line.startswith(b'DCR '):
                result=line[4:].rstrip(b'\r\n').decode('ascii')
                if result.startswith('ERROR'): raise RuntimeError(result)
                return result
            if line: self.debug.append(line.decode('ascii','replace').rstrip())
        raise TimeoutError('ESP32 control response timeout')

class DcloadPort:
    def __init__(self, bridge, timeout=15): self.bridge=bridge; self.timeout=timeout
    def write(self, data):
        assert len(data)<=2048
        assert self.bridge.command('UARTWRITE '+bytes(data).hex())=='WROTE '+str(len(data))
        return len(data)
    def read(self, count):
        out=bytearray(); deadline=time.monotonic()+self.timeout
        while len(out)<count and time.monotonic()<deadline:
            ms=min(1000,max(1,int((deadline-time.monotonic())*1000)))
            response=self.bridge.command(f'UARTREAD {min(4096,count-len(out))} {ms}')
            assert response.startswith('DATA ')
            out.extend(bytes.fromhex(response[5:]))
        return bytes(out)
    def read_until(self, expected=b'\r'):
        out=bytearray(); deadline=time.monotonic()+self.timeout
        while not out.endswith(expected) and time.monotonic()<deadline:
            chunk=self.read(1)
            if not chunk: break
            out.extend(chunk)
        return bytes(out)
    def reset_input_buffer(self): assert self.bridge.command('UARTCLEAR')=='OK'
    def flush(self): pass

if __name__=='__main__':
    import argparse,json
    p=argparse.ArgumentParser();p.add_argument('--port',required=True);p.add_argument('--mac',required=True);p.add_argument('--uart',action='store_true');a=p.parse_args()
    b=Bridge(a.port,a.mac)
    try:
        print(b.command('HELLO'))
        if a.uart:
            print(b.command('UARTSTART'))
            d=DcloadPort(b,2)
            for _ in range(2): d.reset_input_buffer();d.write(b'V');print(repr(d.read_until()))
    finally:b.close()
