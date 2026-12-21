"""CRC-checked, non-retrying bulk writes for the fast ESP32 firmware."""
import binascii
import socket
import struct

def write_bulk(port,data,chunk_size=2048,receipt=False):
    data=bytes(data)
    assert not port.closed and 1<=len(data)<=65536
    crc=binascii.crc32(data)
    port.request=(port.request+64)&0x7fffffff
    def exact(s,n):
        out=bytearray()
        while len(out)<n:
            part=s.recv(n-len(out))
            if not part:raise RuntimeError('Bulk connection closed; UART write is not retried')
            out.extend(part)
        return bytes(out)
    with socket.create_connection((port.ip,3337),10) as sock:
        sock.settimeout(15)
        sock.setsockopt(socket.IPPROTO_TCP,socket.TCP_NODELAY,1)
        greeting=bytearray()
        while not greeting.endswith(b'\n') and len(greeting)<128:greeting.extend(exact(sock,1))
        assert greeting.strip().lower()==f'dcrmac {port.expected_mac}'.encode(),'Wrong endpoint; no command sent'
        sock.sendall(struct.pack('<4sIII',b'UBK2' if receipt else b'UBK1',len(data),port.request,crc)+data)
        result,written,check,network_us,spi_us,chunks=struct.unpack('<4sIIIII',exact(sock,24))
        assert result==b'UBOK' and written==len(data) and check==crc and chunks==(len(data)+chunk_size-1)//chunk_size, (result,written,check,chunks)
        reply=exact(sock,20) if receipt else None
    stats={'bytes':written,'esp_network_buffer_us':network_us,'esp_spi_uart_us':spi_us,'chunks':chunks}
    return (stats,reply) if receipt else stats
