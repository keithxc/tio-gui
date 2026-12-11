#!/usr/bin/env python3
"""Extract the verified, pinned Type2 AppImage without invoking its runtime."""
from pathlib import Path
import struct
import subprocess
import sys

# These limits apply only to discovery, not the size of the extracted image.
SCAN_CHUNK_SIZE = 1024 * 1024
MAX_SCAN_BYTES = 64 * 1024 * 1024
MAX_SCAN_CANDIDATES = 4096
SUPERBLOCK_SIZE = 96


def elf_payload_offset(stream, file_size):
    """Match Type2's max(section-table end, last-section end), with fixed reads."""
    stream.seek(0)
    header = stream.read(64)
    if (len(header) < 16 or header[:4] != b'\x7fELF'
            or header[4] not in (1, 2) or header[5] not in (1, 2)):
        return None
    endian = '<' if header[5] == 1 else '>'
    if header[4] == 2:
        header_size, section_size = 64, 64
        shoff_pos, sizes_pos, section_pos, word = 40, 58, 24, 'Q'
    else:
        header_size, section_size = 52, 40
        shoff_pos, sizes_pos, section_pos, word = 32, 46, 16, 'I'
    if len(header) < header_size:
        return None
    shoff = struct.unpack_from(endian + word, header, shoff_pos)[0]
    shentsize, shnum = struct.unpack_from(endian + 'HH', header, sizes_pos)
    # No section table (including extended numbering) uses the bounded fallback.
    if shoff < header_size or shentsize != section_size or shnum == 0:
        return None
    table_end = shoff + shentsize * shnum
    if table_end > file_size:
        return None
    stream.seek(table_end - shentsize)
    section = stream.read(section_size)
    if len(section) != section_size:
        return None
    section_offset, section_length = struct.unpack_from(endian + word * 2, section, section_pos)
    offset = max(table_end, section_offset + section_length)
    return offset if offset <= file_size - SUPERBLOCK_SIZE else None


def is_squashfs_at(stream, offset, file_size):
    """Screen a candidate's v4 superblock; unsquashfs validates the filesystem."""
    if offset < 0 or offset > file_size - SUPERBLOCK_SIZE:
        return False
    stream.seek(offset)
    header = stream.read(SUPERBLOCK_SIZE)
    if len(header) != SUPERBLOCK_SIZE or header[:4] != b'hsqs':
        return False
    inodes, _, block_size = struct.unpack_from('<III', header, 4)
    compression, block_log = struct.unpack_from('<HH', header, 20)
    major, minor = struct.unpack_from('<HH', header, 28)
    bytes_used = struct.unpack_from('<Q', header, 40)[0]
    return (major == 4 and minor == 0 and inodes > 0
            and 1 <= compression <= 6 and 12 <= block_log <= 20
            and block_size == 1 << block_log
            and SUPERBLOCK_SIZE <= bytes_used <= file_size - offset)


def find_squashfs_offset(stream):
    """Locate a payload using bounded memory, reads and candidate checks."""
    stream.seek(0, 2)
    file_size = stream.tell()
    offset = elf_payload_offset(stream, file_size)
    if offset is not None and is_squashfs_at(stream, offset, file_size):
        return offset

    # A nonstandard layout may need a scan. Only the runtime prefix is scanned;
    # large payloads remain supported without reading their contents into memory.
    scan_end = min(file_size, MAX_SCAN_BYTES)
    position, candidates, tail = 0, 0, b''
    while position < scan_end:
        stream.seek(position)
        chunk = stream.read(min(SCAN_CHUNK_SIZE, scan_end - position))
        if not chunk:
            break
        data = tail + chunk
        base = position - len(tail)
        start = 0
        while True:
            index = data.find(b'hsqs', start)
            if index < 0:
                break
            if candidates >= MAX_SCAN_CANDIDATES:
                raise ValueError('SquashFS candidate limit reached')
            candidates += 1
            if is_squashfs_at(stream, base + index, file_size):
                return base + index
            start = index + 4
        tail = data[-3:]
        position += len(chunk)
    if file_size > scan_end:
        raise ValueError('No SquashFS payload within the fallback scan limit')
    raise ValueError('No valid SquashFS filesystem found')


def extract(source, destination):
    with source.open('rb') as stream:
        offset = find_squashfs_offset(stream)
    # One subprocess, regardless of marker count. Extraction itself performs the
    # full filesystem validation; no separate per-candidate probes are needed.
    subprocess.run(['unsquashfs', '-no-progress', '-d', str(destination), '-o',
                    str(offset), str(source)], check=True)


def main(argv=None):
    if sys.platform == 'darwin':
        raise SystemExit('Run Linux x86_64 packaging on pk4.')
    args = sys.argv[1:] if argv is None else argv
    if len(args) != 2:
        raise SystemExit('Usage: extract.py SOURCE DESTINATION')
    source, destination = map(Path, args)
    try:
        extract(source, destination)
    except ValueError as error:
        raise SystemExit(f'{source}: {error}') from error


if __name__ == '__main__':
    main()
