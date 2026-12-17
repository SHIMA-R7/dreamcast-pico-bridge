"""Synthetic tests: no acquired game data or hardware access."""
import binascii
from pathlib import Path
import struct
import sys
import tempfile
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'host'))
from protocol import Decoder, N
from boundary_codec import sync,edc,ecc
from finalize_integrated import normalize_tail
from upload import parse_srec


def packet(magic,seq,block,amount,payload=b''):
    payload=payload.ljust(N,b'\0')
    return struct.pack('<4sIII',magic,seq,block,amount)+payload+struct.pack('<I',binascii.crc32(payload))


def sector(address,seed=0):
    bcd=lambda n:((n//10)<<4)|(n%10)
    s=bytearray(2352);s[:12]=sync
    s[12:16]=bytes([bcd(address//4500),bcd(address//75%60),bcd(address%75),1])
    s[16:2064]=bytes([(address+seed)%256])*2048
    struct.pack_into('<I',s,2064,edc(s[:2064]))
    s[2076:2248]=ecc(s[12:2076],86,24,2,86)
    s[2248:2352]=ecc(s[12:2248],52,43,86,88)
    return bytes(s)


class VerificationTests(unittest.TestCase):
    def test_zero_omission_roundtrip_and_disk_readback(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp)/'dump';d=Decoder(root)
            plan=(1,150,131072,2048,65536,64,4,150,0,0)
            toc=struct.pack('<III',1,1,1)+bytes(4)+bytes(816)+struct.pack('<10I',*plan)
            d.feed(packet(b'DCT1',0,1,1,toc));d.feed(packet(b'DCB1',1,0,131072,struct.pack('<10I',*plan)))
            data=bytes(N)+b'X'*N
            d.feed(packet(b'DCZ1',2,1,N,b'X'*N))
            d.feed(packet(b'DCE1',3,2,len(data),struct.pack('<II',1,binascii.crc32(data))))
            d.feed(packet(b'DCD1',4,1,1,struct.pack('<i',0)))
            d.verify_files();self.assertTrue(d.done)
            self.assertEqual((root/'track01.iso').read_bytes(),data)
            self.assertTrue(d.results[0]['disk_readback_ok'])

    def test_packet_corruption_and_loss_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            d=Decoder(Path(temp)/'dump')
            bad=bytearray(packet(b'DCT1',0,0,0));bad[30]^=1
            with self.assertRaises(AssertionError):d.feed(bytes(bad))
            with self.assertRaises(AssertionError):d.feed(packet(b'DCT1',1,0,0))

    def test_boundary_unequal_raw_requires_two_valid_sources(self):
        first=68208;chunks=[sector(a) for a in range(first,first+150)]
        canonical=b''.join(chunks)
        a=bytes(3*2352)+canonical[3*2352:]
        b=canonical[:3*2352]+bytes(3*2352)+canonical[6*2352:]
        sources={'bulk':canonical,'single_1':a,'single_2':b}
        tail,report=normalize_tail(sources,first)
        self.assertEqual(tail,canonical)
        self.assertFalse(report['two_supplemental_reads_identical'])
        self.assertEqual(report['minimum_valid_sector_source_agreement'],2)
        with self.assertRaisesRegex(AssertionError,'lack independent agreement'):
            normalize_tail({**sources,'bulk':bytes(len(canonical))},first)
        conflict=canonical[:100*2352]+sector(first+100,seed=1)+canonical[101*2352:]
        with self.assertRaisesRegex(AssertionError,'Conflicting'):
            normalize_tail({**sources,'single_2':conflict},first)

    def test_distributed_srec_and_bad_checksum(self):
        path=Path(__file__).resolve().parents[1]/'dist/dc_gd_integrated_v2.srec'
        segments,entry=parse_srec(path)
        self.assertEqual(entry,0x8c010000);self.assertEqual(sum(len(d) for _,d in segments),4712)
        with tempfile.TemporaryDirectory() as temp:
            bad=Path(temp)/'bad.srec';lines=path.read_text().splitlines()
            lines[1]=lines[1][:-2]+('00' if lines[1][-2:]!='00' else '01')
            bad.write_text('\n'.join(lines))
            with self.assertRaises(AssertionError):parse_srec(bad)


if __name__=='__main__':unittest.main()
