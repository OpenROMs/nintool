#!/usr/bin/env python3
"""Builds a small, fully valid encrypted Wii disc image.

The image has one data partition with a ticket, TMD, certificate chain, H3
table and 72 encrypted sectors of partition data, so both the management and
the data segment of a WIA/RVZ partition are exercised. Everything (hash tree,
AES-CBC encryption, title key) is generated here, which keeps the round-trip
tests independent of any external fixture download.

Usage: make_wii_fixture.py <output.iso>
"""

import hashlib
import struct
import sys

SECTOR_SIZE = 0x8000
HASHES_SIZE = 0x400
SECTOR_DATA_SIZE = SECTOR_SIZE - HASHES_SIZE
WII_MAGIC = b"\x5d\x1c\x9e\xa3"

PARTITION_START = 0x50000
DATA_OFFSET = 0x20000
PARTITION_SECTORS = 72
FILE_OFFSET = 0x20000
FILE_SIZE = 0x100
H3_TABLE_SIZE = 0x18000

RETAIL_COMMON_KEY = bytes.fromhex("ebe42a225e8593e448d9c5457381aaf7")
TITLE_KEY = bytes.fromhex("00112233445566778899aabbccddeeff")
TITLE_ID = bytes.fromhex("0001000053544545")

# --- AES-128-CBC encryption (pure Python, no third-party dependencies) ----

SBOX = bytes.fromhex(
    "637c777bf26b6fc53001672bfed7ab76ca82c97dfa5947f0add4a2af9ca472c0"
    "b7fd9326363ff7cc34a5e5f171d8311504c723c31896059a071280e2eb27b275"
    "09832c1a1b6e5aa0523bd6b329e32f8453d100ed20fcb15b6acbbe394a4c58cf"
    "d0efaafb434d338545f9027f503c9fa851a3408f929d38f5bcb6da2110fff3d2"
    "cd0c13ec5f974417c4a77e3d645d197360814fdc222a908846eeb814de5e0bdb"
    "e0323a0a4906245cc2d3ac629195e479e7c8376d8dd54ea96c56f4ea657aae08"
    "ba78252e1ca6b4c6e8dd741f4bbd8b8a703eb5664803f60e613557b986c11d9e"
    "e1f8981169d98e949b1e87e9ce5528df8ca1890dbfe6426841992d0fb054bb16"
)


def _xtime(a):
    a <<= 1
    return (a ^ 0x11B) if a & 0x100 else a


_MUL2 = bytes(_xtime(i) for i in range(256))
_MUL3 = bytes(_xtime(i) ^ i for i in range(256))


def _expand_key(key):
    words = [list(key[i * 4:i * 4 + 4]) for i in range(4)]
    rcon = 1
    for i in range(4, 44):
        t = list(words[i - 1])
        if i % 4 == 0:
            t = [SBOX[b] for b in t[1:] + t[:1]]
            t[0] ^= rcon
            rcon = _xtime(rcon)
        words.append([words[i - 4][j] ^ t[j] for j in range(4)])
    return [sum(words[4 * r:4 * r + 4], []) for r in range(11)]


def _encrypt_block(round_keys, block):
    s = [block[i] ^ round_keys[0][i] for i in range(16)]
    for rnd in range(1, 11):
        s = [SBOX[b] for b in s]
        s = [s[0], s[5], s[10], s[15], s[4], s[9], s[14], s[3],
             s[8], s[13], s[2], s[7], s[12], s[1], s[6], s[11]]
        if rnd != 10:
            out = [0] * 16
            for c in range(4):
                a0, a1, a2, a3 = s[c * 4:c * 4 + 4]
                out[c * 4 + 0] = _MUL2[a0] ^ _MUL3[a1] ^ a2 ^ a3
                out[c * 4 + 1] = a0 ^ _MUL2[a1] ^ _MUL3[a2] ^ a3
                out[c * 4 + 2] = a0 ^ a1 ^ _MUL2[a2] ^ _MUL3[a3]
                out[c * 4 + 3] = _MUL3[a0] ^ a1 ^ a2 ^ _MUL2[a3]
            s = out
        s = [s[i] ^ round_keys[rnd][i] for i in range(16)]
    return bytes(s)


def aes_cbc_encrypt(key, iv, data):
    assert len(data) % 16 == 0
    round_keys = _expand_key(key)
    out = bytearray(len(data))
    previous = iv
    for offset in range(0, len(data), 16):
        block = bytes(a ^ b for a, b in zip(data[offset:offset + 16], previous))
        previous = _encrypt_block(round_keys, block)
        out[offset:offset + 16] = previous
    return bytes(out)


# --- disc construction ---------------------------------------------------


def build_boot(fst_offset, fst_size, dol_offset):
    boot = bytearray(0x440)
    boot[0:6] = b"STEE01"
    boot[6] = 0
    boot[7] = 0
    boot[8] = 0  # audio streaming
    boot[0x18:0x1C] = WII_MAGIC
    boot[0x20:0x40] = b"nintool wii fixture".ljust(32, b"\0")
    boot[0x60] = 0  # partition hashes present
    boot[0x61] = 0  # partitions are encrypted
    # BB2 at 0x420: DOL offset, FST offset, FST size, FST max size (all >> 2).
    struct.pack_into(">IIII", boot, 0x420, dol_offset >> 2, fst_offset >> 2,
                     fst_size >> 2, fst_size >> 2)
    return bytes(boot)


def build_logical_data(fst_offset, fst_size, dol_offset, total):
    # A deterministic pattern that compresses, but not trivially.
    pattern = bytes((i * 37 + 11) & 0xFF for i in range(0x1000))
    data = bytearray(total)
    for offset in range(0, total, 0x1000):
        data[offset:offset + 0x1000] = pattern[:min(0x1000, total - offset)]
    for offset in range(0x80000, total, 0x8000):
        data[offset:offset + 0x100] = bytes(0x100)

    data[0:0x440] = build_boot(fst_offset, fst_size, dol_offset)
    data[0x440:0x2440] = bytes(0x2000)  # bi2
    data[0x2440:0x2460] = bytes(0x20)  # apploader

    # nod requires a DOL with at least one section to size the DOL blob.
    dol = bytearray(0x200)
    struct.pack_into(">I", dol, 0x00, 0x100)  # text_offs[0]
    struct.pack_into(">I", dol, 0x90, 0x100)  # text_sizes[0]
    data[dol_offset:dol_offset + len(dol)] = dol

    # A root directory holding one file, followed by the string table.
    fst = bytearray(fst_size)
    fst[0] = 1  # directory
    struct.pack_into(">II", fst, 4, 0, 2)  # parent index, entry count
    fst[12] = 0  # file
    fst[13:16] = (1).to_bytes(3, "big")  # name offset in the string table
    struct.pack_into(">II", fst, 16, FILE_OFFSET, FILE_SIZE)
    fst[24:24 + 10] = b"\0hello.bin"
    data[fst_offset:fst_offset + fst_size] = fst
    data[FILE_OFFSET:FILE_OFFSET + FILE_SIZE] = (b"hello wii fixture\n" * 16)[:FILE_SIZE]
    return bytes(data)


def encrypt_partition(logical, key):
    """Turns decrypted partition data into hashed and encrypted sectors.

    Every sector carries the H1 hashes of all eight sectors in its cluster and
    the H2 hashes of all eight clusters in its group, matching the layout that
    nod regenerates when re-encrypting.
    """
    sectors = len(logical) // SECTOR_DATA_SIZE
    # nod hashes whole 64-sector groups, padding the tail with zero sectors.
    padded = ((sectors + 63) // 64) * 64
    plain = [bytearray(SECTOR_SIZE) for _ in range(padded)]
    for index in range(sectors):
        plain[index][HASHES_SIZE:] = logical[index * SECTOR_DATA_SIZE:(index + 1) * SECTOR_DATA_SIZE]
    for index in range(padded):
        for block in range(31):
            plain[index][block * 20:block * 20 + 20] = hashlib.sha1(
                plain[index][HASHES_SIZE + block * 0x400:HASHES_SIZE + (block + 1) * 0x400]).digest()

    clusters = padded // 8
    for cluster in range(clusters):
        first = cluster * 8
        h1 = [hashlib.sha1(plain[i][0:0x26C]).digest() for i in range(first, first + 8)]
        for i in range(first, first + 8):
            for slot in range(8):
                plain[i][0x280 + slot * 20:0x280 + slot * 20 + 20] = h1[slot]

    groups = (clusters + 7) // 8
    h3_table = bytearray(H3_TABLE_SIZE)
    for group in range(groups):
        first = group * 8
        h2 = [hashlib.sha1(plain[c * 8][0x280:0x320]).digest() for c in range(first, first + 8)]
        for cluster in range(first, first + 8):
            for i in range(cluster * 8, cluster * 8 + 8):
                for slot in range(8):
                    plain[i][0x340 + slot * 20:0x340 + slot * 20 + 20] = h2[slot]
        h3_table[group * 20:group * 20 + 20] = hashlib.sha1(plain[first * 8][0x340:0x3E0]).digest()

    out = bytearray(sectors * SECTOR_SIZE)
    for index in range(sectors):
        encrypted_hashes = aes_cbc_encrypt(key, bytes(16), bytes(plain[index][0:HASHES_SIZE]))
        iv = encrypted_hashes[0x3D0:0x3E0]
        encrypted_data = aes_cbc_encrypt(key, iv, bytes(plain[index][HASHES_SIZE:]))
        out[index * SECTOR_SIZE:(index + 1) * SECTOR_SIZE] = encrypted_hashes + encrypted_data
    return bytes(out), bytes(h3_table)


def build_ticket():
    ticket = bytearray(0x2A4)
    struct.pack_into(">I", ticket, 0x00, 0x00010001)  # RSA-2048 signature
    ticket[0x140:0x140 + 24] = b"Root-CA00000001-XS00000003"
    encrypted_key = aes_cbc_encrypt(RETAIL_COMMON_KEY, TITLE_ID + bytes(8), TITLE_KEY)
    ticket[0x1BF:0x1BF + 16] = encrypted_key
    ticket[0x1DC:0x1DC + 8] = TITLE_ID
    return bytes(ticket)


def build_iso():
    fst_offset = 0x40000
    fst_size = 0x40
    dol_offset = 0x2460
    logical_size = PARTITION_SECTORS * SECTOR_DATA_SIZE
    logical = build_logical_data(fst_offset, fst_size, dol_offset, logical_size)
    encrypted, h3_table = encrypt_partition(logical, TITLE_KEY)

    data_start = PARTITION_START + DATA_OFFSET
    data_end = data_start + len(encrypted)
    disc_size = data_end + SECTOR_SIZE  # one trailing raw sector

    image = bytearray(disc_size)
    image[0:0x440] = build_boot(fst_offset, fst_size, dol_offset)

    # Partition table: one group with a single data partition.
    struct.pack_into(">II", image, 0x40000, 1, 0x40020 >> 2)
    struct.pack_into(">II", image, 0x40020, PARTITION_START >> 2, 0)

    ticket = build_ticket()
    tmd = bytes(0x208)
    cert = bytes(0x400)
    tmd_offset = 0x2C0
    cert_offset = tmd_offset + len(tmd)
    h3_offset = 0x1000
    assert cert_offset + len(cert) <= h3_offset
    assert h3_offset + H3_TABLE_SIZE <= DATA_OFFSET

    image[PARTITION_START:PARTITION_START + len(ticket)] = ticket
    struct.pack_into(">IIIIIII", image, PARTITION_START + 0x2A4, len(tmd), tmd_offset >> 2,
                     len(cert), cert_offset >> 2, h3_offset >> 2, DATA_OFFSET >> 2,
                     len(encrypted) >> 2)
    image[PARTITION_START + tmd_offset:PARTITION_START + tmd_offset + len(tmd)] = tmd
    image[PARTITION_START + cert_offset:PARTITION_START + cert_offset + len(cert)] = cert
    image[PARTITION_START + h3_offset:PARTITION_START + h3_offset + len(h3_table)] = h3_table
    image[data_start:data_end] = encrypted
    return bytes(image)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    image = build_iso()
    with open(sys.argv[1], "wb") as handle:
        handle.write(image)
    print(f"wrote {len(image)} byte Wii fixture to {sys.argv[1]}")


if __name__ == "__main__":
    main()
