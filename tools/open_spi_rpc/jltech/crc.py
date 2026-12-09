""" CRC calculation routines """

__all__ = [
    'jl_crc16',
    'jl_crc32'
]

try:
    import crcmod
    jl_crc16 = crcmod.mkCrcFun(0x11021,     initCrc=0x0000,     rev=False)
    jl_crc32 = crcmod.mkCrcFun(0x104C11DB7, initCrc=0x26536734, rev=True)
except ImportError:
    import binascii
    import zlib

    def jl_crc16(data, crc=0x0000):
        return binascii.crc_hqx(data, crc & 0xFFFF)

    def jl_crc32(data, crc=0x26536734):
        return (zlib.crc32(data, (crc ^ 0xFFFFFFFF) & 0xFFFFFFFF) ^ 0xFFFFFFFF) & 0xFFFFFFFF
