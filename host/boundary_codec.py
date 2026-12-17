from pathlib import Path
import json, struct, hashlib, binascii, os, time

sync = bytes([0] + [255]*10 + [0])
forward, backward, edct = [0]*256, [0]*256, []
for i in range(256):
    j = i << 1
    if j & 256: j ^= 0x11d
    forward[i] = j
    backward[i ^ j] = i
    c = i
    for _ in range(8): c = (c >> 1) ^ (0xd8018001 if c & 1 else 0)
    edct.append(c)

def edc(data):
    c = 0
    for x in data: c = (c >> 8) ^ edct[(c ^ x) & 255]
    return c

def ecc(src, major_count, minor_count, major_mult, minor_inc):
    size = major_count * minor_count
    dest = bytearray(major_count * 2)
    for major in range(major_count):
        index = (major >> 1) * major_mult + (major & 1)
        a = b = 0
        for _ in range(minor_count):
            x = src[index]
            index = (index + minor_inc) % size
            a ^= x
            b ^= x
            a = forward[a]
        a = backward[forward[a] ^ b]
        dest[major] = a
        dest[major + major_count] = a ^ b
    return bytes(dest)

def valid(s):
    return (len(s) == 2352 and s[:12] == sync and s[15] == 1
            and edc(s[:2064]) == struct.unpack_from('<I', s, 2064)[0]
            and s[2068:2076] == bytes(8)
            and ecc(s[12:2076],86,24,2,86) == s[2076:2248]
            and ecc(s[12:2248],52,43,86,88) == s[2248:2352])

reg = 1
scramble = bytearray()
for _ in range(2340):
    v = 0
    for k in range(8):
        v |= (reg & 1) << k
        reg = (reg >> 1) | (((reg ^ (reg >> 1)) & 1) << 14)
    scramble.append(v)

def fad(s):
    bcd = lambda x: (x >> 4)*10 + (x & 15)
    if any((x >> 4) > 9 or (x & 15) > 9 for x in s[12:15]): return -1
    return bcd(s[12])*4500 + bcd(s[13])*75 + bcd(s[14])
