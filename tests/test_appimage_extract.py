#!/usr/bin/env python3
"""Pure fixture checks: python3 -B tests/test_appimage_extract.py.

Fixtures stay in memory. No runtime execution, unsquashfs, or build is needed.
"""
import importlib.util
import io
from pathlib import Path
import struct
import subprocess
import unittest
from unittest import mock

SPEC = importlib.util.spec_from_file_location(
    'appimage_extract', Path(__file__).resolve().parents[1] / 'packaging/linux/extract.py')
extractor = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(extractor)


def superblock(size=256):
    """A benign v4 header for offset discovery, without filesystem contents."""
    header = bytearray(96)
    header[:4] = b'hsqs'
    struct.pack_into('<III', header, 4, 1, 0, 131072)
    struct.pack_into('<HH', header, 20, 1, 17)
    struct.pack_into('<HH', header, 28, 4, 0)
    struct.pack_into('<Q', header, 40, size)
    return bytes(header)


def elf_fixture(bits=64, endian='<', section_end=0, payload_size=256):
    """A small inert ELF header and one section header, followed by a v4 header."""
    header_size, section_size = (64, 64) if bits == 64 else (52, 40)
    offset = max(header_size + section_size, section_end)
    data = bytearray(offset + 256)
    data[:7] = b'\x7fELF' + bytes((2 if bits == 64 else 1, 1 if endian == '<' else 2, 1))
    data[8:11] = b'AI\x02'
    word = 'Q' if bits == 64 else 'I'
    struct.pack_into(endian + word, data, 40 if bits == 64 else 32, header_size)
    struct.pack_into(endian + 'HH', data, 58 if bits == 64 else 46, section_size, 1)
    struct.pack_into(endian + word * 2, data, header_size + (24 if bits == 64 else 16),
                     section_end, 0)
    data[offset:offset + 96] = superblock(payload_size)
    return bytes(data), offset


class BoundedStream(io.BytesIO):
    """Reject whole-file reads and track actual I/O, including virtual large files."""
    def __init__(self, data, logical_size=None):
        super().__init__(data)
        self.logical_size = logical_size
        self.bytes_read = 0

    def seek(self, offset, whence=0):
        if whence == 2 and self.logical_size is not None:
            return super().seek(self.logical_size + offset)
        return super().seek(offset, whence)

    def read(self, size=-1):
        if size < 0 or size > extractor.SCAN_CHUNK_SIZE:
            raise AssertionError(f'unbounded read: {size}')
        data = super().read(size)
        self.bytes_read += len(data)
        return data


class AppImageExtractTests(unittest.TestCase):
    def test_standard_elf_layouts(self):
        for bits in (32, 64):
            for endian in ('<', '>'):
                for section_end in (0, 384):
                    with self.subTest(bits=bits, endian=endian, section_end=section_end):
                        data, offset = elf_fixture(bits, endian, section_end)
                        with mock.patch.object(extractor, 'MAX_SCAN_BYTES', 0):
                            self.assertEqual(extractor.find_squashfs_offset(BoundedStream(data)), offset)

    def test_large_payload_does_not_require_reading_it(self):
        logical_size = 8 * 1024 ** 3
        data, offset = elf_fixture(payload_size=logical_size - 128)
        stream = BoundedStream(data, logical_size)
        self.assertEqual(extractor.find_squashfs_offset(stream), offset)
        self.assertEqual(stream.bytes_read, 64 + 64 + 96)

    def test_fallback_magic_across_chunk_boundary(self):
        offset = 127
        stream = BoundedStream(b'\0' * offset + superblock() + b'\0' * 160)
        with mock.patch.object(extractor, 'SCAN_CHUNK_SIZE', 128):
            self.assertEqual(extractor.find_squashfs_offset(stream), offset)

    def test_fallback_skips_plain_marker(self):
        data = b'hsqs' + b'\0' * 124 + superblock() + b'\0' * 160
        self.assertEqual(extractor.find_squashfs_offset(BoundedStream(data)), 128)

    def test_v4_header_fields_and_bounds(self):
        header = superblock()
        self.assertTrue(extractor.is_squashfs_at(io.BytesIO(header), 0, 256))
        self.assertTrue(extractor.is_squashfs_at(io.BytesIO(header), 0, 4096))
        for position, fmt, value in [(4, '<I', 0), (28, '<H', 3), (30, '<H', 1),
                                      (20, '<H', 0), (20, '<H', 7), (22, '<H', 21),
                                      (12, '<I', 8192), (40, '<Q', 95), (40, '<Q', 257)]:
            with self.subTest(position=position, value=value):
                changed = bytearray(header)
                struct.pack_into(fmt, changed, position, value)
                self.assertFalse(extractor.is_squashfs_at(io.BytesIO(changed), 0, 256))
        self.assertFalse(extractor.is_squashfs_at(io.BytesIO(header[:-1]), 0, 256))
        self.assertFalse(extractor.is_squashfs_at(io.BytesIO(header), -1, 256))
        self.assertFalse(extractor.is_squashfs_at(io.BytesIO(header), 0, 95))

    def test_missing_or_incomplete_headers(self):
        for data in (b'', b'\x7fELF', b'plain fixture', b'hsqs' + b'\0' * 20):
            with self.subTest(data=data):
                with self.assertRaisesRegex(ValueError, 'No valid SquashFS'):
                    extractor.find_squashfs_offset(BoundedStream(data))

    def test_invalid_section_table_uses_fallback(self):
        data, offset = elf_fixture()
        for position, fmt, value in [(40, '<Q', 1 << 63), (58, '<H', 1), (60, '<H', 0)]:
            with self.subTest(position=position):
                changed = bytearray(data)
                struct.pack_into(fmt, changed, position, value)
                self.assertEqual(extractor.find_squashfs_offset(BoundedStream(changed)), offset)

    def test_fallback_byte_budget(self):
        data = b'\0' * 256 + superblock() + b'\0' * 160
        stream = BoundedStream(data)
        with mock.patch.object(extractor, 'MAX_SCAN_BYTES', 128):
            with self.assertRaisesRegex(ValueError, 'scan limit'):
                extractor.find_squashfs_offset(stream)
        self.assertEqual(stream.bytes_read, 64 + 128)

    def test_fallback_candidate_budget(self):
        data = b'hsqs' + b'\0' * 124 + superblock() + b'\0' * 160
        with mock.patch.object(extractor, 'MAX_SCAN_CANDIDATES', 1):
            with self.assertRaisesRegex(ValueError, 'candidate limit'):
                extractor.find_squashfs_offset(BoundedStream(data))

    def test_one_extraction_subprocess_and_failure_propagation(self):
        data, offset = elf_fixture()
        source, destination = Path('pinned.AppImage'), Path('runtime')
        for error in (None, subprocess.CalledProcessError(1, 'unsquashfs')):
            with self.subTest(error=error):
                with mock.patch.object(Path, 'open', return_value=BoundedStream(data)), \
                     mock.patch.object(Path, 'read_bytes', side_effect=AssertionError('whole file')), \
                     mock.patch.object(extractor.subprocess, 'run', side_effect=error) as run:
                    if error:
                        with self.assertRaises(subprocess.CalledProcessError):
                            extractor.extract(source, destination)
                    else:
                        extractor.extract(source, destination)
                    run.assert_called_once_with(
                        ['unsquashfs', '-no-progress', '-d', 'runtime', '-o', str(offset),
                         'pinned.AppImage'], check=True)

    def test_no_subprocess_when_discovery_fails(self):
        with mock.patch.object(Path, 'open', return_value=BoundedStream(b'plain fixture')), \
             mock.patch.object(extractor.subprocess, 'run') as run:
            with self.assertRaises(ValueError):
                extractor.extract(Path('pinned.AppImage'), Path('runtime'))
            run.assert_not_called()

    def test_platform_routing_and_cli(self):
        with mock.patch.object(extractor.sys, 'platform', 'darwin'), \
             mock.patch.object(extractor, 'extract') as extract:
            with self.assertRaisesRegex(SystemExit, 'pk4'):
                extractor.main(['pinned.AppImage', 'runtime'])
            extract.assert_not_called()
        with mock.patch.object(extractor.sys, 'platform', 'linux'), \
             mock.patch.object(extractor, 'extract') as extract:
            extractor.main(['pinned.AppImage', 'runtime'])
            extract.assert_called_once_with(Path('pinned.AppImage'), Path('runtime'))
            extract.side_effect = ValueError('No valid SquashFS filesystem found')
            with self.assertRaisesRegex(SystemExit, 'pinned.AppImage: No valid SquashFS'):
                extractor.main(['pinned.AppImage', 'runtime'])
            with self.assertRaisesRegex(SystemExit, 'Usage:'):
                extractor.main([])


if __name__ == '__main__':
    unittest.main()
