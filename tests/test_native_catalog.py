#!/usr/bin/env python3
"""Catalog-only checks. Run with python3 -B tests/test_native_catalog.py.

All fixtures, compiled MO data and fault-injection file handles stay in memory.
No application build or output directory is needed.
"""
import ast
import gettext
import importlib.util
import io
import re
from pathlib import Path
import subprocess
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
LANGUAGES = ('zh_CN', 'zh_TW', 'ja', 'de', 'ko')
spec = importlib.util.spec_from_file_location('native_catalog', ROOT / 'scripts/native-catalog.py')
generator = importlib.util.module_from_spec(spec)
spec.loader.exec_module(generator)


def load_po(language):
    result = subprocess.run(['msgfmt', '--check', '-o', '-', str(ROOT / 'po' / (language + '.po'))],
                            check=True, capture_output=True)
    return gettext.GNUTranslations(io.BytesIO(result.stdout))


def po_ids(text):
    """Read source IDs (including contexts) even from an untranslated POT."""
    ids = set()
    for block in re.split(r'\n\s*\n', text):
        fields, current = {}, None
        for line in block.splitlines():
            match = re.match(r'(msgctxt|msgid) (".*")$', line)
            if match:
                current = match[1]
                fields[current] = ast.literal_eval(match[2])
            elif line.startswith('"') and current:
                fields[current] += ast.literal_eval(line)
            else:
                current = None
        if fields.get('msgid'):
            ids.add((fields['msgctxt'] + '\004' if 'msgctxt' in fields else '') + fields['msgid'])
    return ids


class CatalogTests(unittest.TestCase):
    def test_c_literal_preserves_utf8_and_context(self):
        text = 'menu\004檔案 "\\\n9'
        encoded = generator.c_literal(text)
        octets = encoded[1:-1].split('\\')[1:]
        self.assertTrue(all(len(octet) == 3 for octet in octets))
        self.assertEqual(bytes(int(octet, 8) for octet in octets), text.encode())
        self.assertEqual(generator.c_literal(''), '""')
        with self.assertRaisesRegex(ValueError, 'NUL'):
            generator.c_literal('a\0b')

    def test_context_survives_gettext_to_native_generation(self):
        po = ('msgid ""\nmsgstr ""\n"Content-Type: text/plain; charset=UTF-8\\n"\n'
              'msgctxt "menu"\nmsgid "Device"\nmsgstr "裝置"\n')
        mo = subprocess.check_output(['msgfmt', '-o', '-', '-'], input=po.encode())
        with mock.patch.object(Path, 'open', return_value=io.BytesIO(mo)):
            entries, plurals, _ = generator.read_catalog('memory')
        self.assertEqual(entries, [('menu\004Device', '裝置')])
        self.assertEqual(plurals, [])
        self.assertIn('\\004', generator.c_literal(entries[0][0]))

    def test_real_catalog_coverage_and_forms(self):
        catalogs = {language: load_po(language) for language in LANGUAGES}
        ids = po_ids((ROOT / 'po/tio-gui.pot').read_text(encoding='utf-8'))
        self.assertGreater(len(ids), 800)
        for language, catalog in catalogs.items():
            with self.subTest(language=language):
                keys = {key[0] if isinstance(key, tuple) else key for key in catalog._catalog if key}
                self.assertEqual(keys, ids)
                with mock.patch.object(generator.gettext, 'GNUTranslations', return_value=catalog), \
                     mock.patch.object(Path, 'open', return_value=io.BytesIO()):
                    entries, plurals, forms = generator.read_catalog('in-memory.mo')
                self.assertEqual(len(entries) + len(plurals), len(ids))
                self.assertEqual(forms, 2 if language == 'de' else 1)
                self.assertTrue(plurals)
        ko = catalogs['ko']
        for source, expected in [('Device', '장치'), ('Connect', '연결'), ('Language', '언어'),
                                 ('Session', '세션'), ('Profiles', '프로필'), ('Regex', '정규식'),
                                 ('Check Now', '지금 확인'), ('Ignore This Version', '이 버전 무시')]:
            with self.subTest(source=source):
                self.assertEqual(ko.gettext(source), expected)
        for count in [0, 1, 2, 100, 2**32 - 1]:
            with self.subTest(korean_count=count):
                self.assertEqual(ko.ngettext('Found %u serial device', 'Found %u serial devices', count),
                                 '직렬 장치 %u개를 찾았습니다')
        # Protocol names, symbols and format-only counters legitimately stay
        # unchanged; every actual English phrase must have a Korean translation.
        unchanged = {key for key, value in ko._catalog.items()
                     if isinstance(key, str) and key and key == value}
        self.assertEqual(unchanged, {
            'ISO 8601', 'RS-485', 'Break', 'Modbus TCP…', 'Modbus RTU…', 'Modbus TCP',
            'HEX', 'LF', 'CR', 'CRLF', 'CRC', 'CRC8', 'MODBUS', 'CRC32', 'CRC-8',
            'CRC-16/MODBUS', 'CRC-32', 'Sum8', 'XOR', 'ASCII', 'HEX + ASCII', '1×', '5×',
            'RX %llu B · %.0f B/s (%.1f%%) · TX %llu B · %.0f B/s (%.1f%%)'})
        tw = catalogs['zh_TW']
        self.assertEqual(tw.gettext('Session'), '工作階段')
        self.assertEqual(tw.gettext('Profiles'), '設定檔')
        self.assertEqual(tw.gettext('Language'), '語言')
        self.assertEqual(tw.gettext('Regex'), '正規表示式')
        self.assertIn('{device}-{date}-{time}.log', tw.gettext('Example: {device}-{date}-{time}.log'))
        self.assertEqual(tw.ngettext('Found %u serial device', 'Found %u serial devices', 2),
                         '發現 %u 個序列埠裝置')

    def test_plural_rules_are_explicit(self):
        catalog = mock.Mock()
        catalog._catalog = {('item', 0): '一項', ('item', 1): '多項'}
        catalog.info.return_value = {'plural-forms': 'nplurals=2; plural=(n != 1);'}
        with mock.patch.object(generator.gettext, 'GNUTranslations', return_value=catalog), \
             mock.patch.object(Path, 'open', side_effect=lambda *a: io.BytesIO()):
            self.assertEqual(generator.read_catalog('memory')[2], 2)
            catalog.info.return_value = {'plural-forms': 'nplurals=3; plural=n%3;'}
            with self.assertRaisesRegex(ValueError, 'unsupported native plural rule'):
                generator.read_catalog('memory')
            catalog.info.return_value = {'plural-forms': 'nplurals=2; plural=(n != 1);'}
            del catalog._catalog[('item', 1)]
            with self.assertRaisesRegex(ValueError, 'incomplete plural'):
                generator.read_catalog('memory')

    def test_multilanguage_rendering_keeps_legacy_table(self):
        with mock.patch.object(generator, 'read_catalog', return_value=([('Device', '裝置')], [], 1)):
            header = generator.render_catalogs([(language, language) for language in LANGUAGES])
        self.assertIn('NativeCatalogEntry native_catalog[]', header)
        self.assertIn('NativeCatalogEntry native_catalog_zh_TW[]', header)
        self.assertIn('native_catalog_languages[]', header)
        self.assertIn('NativeCatalogEntry native_catalog_ko[]', header)
        with self.assertRaisesRegex(ValueError, 'unsupported native language'):
            generator.render_catalogs([('unsupported', 'memory')])

    def test_release_ui_sources_are_in_template(self):
        source = (ROOT / 'src/release_ui.c').read_text(encoding='utf-8')
        extracted = subprocess.check_output(
            ['xgettext', '--language=C', '--from-code=UTF-8', '--no-location',
             '--keyword=tr:2', '--keyword=button:3', '--keyword=N_', '-o', '-', '-'],
            input=source.encode()).decode('utf-8')
        ids = po_ids(extracted)
        self.assertGreaterEqual(len(ids), 23)  # 22 new messages plus Close.
        self.assertFalse(ids - po_ids((ROOT / 'po/tio-gui.pot').read_text(encoding='utf-8')))

    def test_catalog_manifests_include_every_locale(self):
        cmake = (ROOT / 'cmake/Catalogs.cmake').read_text(encoding='utf-8')
        manifest = re.search(r'set\(TIO_GUI_TRANSLATIONS ([^)]+)\)', cmake).group(1).split()
        self.assertEqual(set(manifest), set(LANGUAGES))
        self.assertEqual(generator.LANGUAGES, set(LANGUAGES))
        self.assertEqual({path.stem for path in (ROOT / 'po').glob('*.po')}, set(LANGUAGES))
        # Installation and the relocatable packagers copy the complete tree.
        self.assertIn('${CMAKE_INSTALL_LOCALEDIR}/${TIO_GUI_LANGUAGE}/LC_MESSAGES', cmake)
        for script in ['package-macos.py', 'build-windows.py']:
            self.assertIn('build / "locale"', (ROOT / 'packaging' / script).read_text(encoding='utf-8'))
        self.assertIn("build_dir / 'locale'",
                      (ROOT / 'packaging/package-windows-native.py').read_text(encoding='utf-8'))
        # Apple locale identifiers use BCP 47; gettext retains its catalog stems.
        bundle = ast.parse((ROOT / 'packaging/package-macos.py').read_text(encoding='utf-8'))
        localizations = [ast.literal_eval(value) for node in ast.walk(bundle) if isinstance(node, ast.Dict)
                         for key, value in zip(node.keys, node.values)
                         if isinstance(key, ast.Constant) and key.value == 'CFBundleLocalizations']
        self.assertEqual(localizations, [['en', 'zh-Hans', 'zh-Hant', 'ja', 'de', 'ko']])
        acceptance = (ROOT / 'tests/acceptance.sh').read_text(encoding='utf-8')
        locales = re.search(r'for language in ([^;]+); do', acceptance).group(1).split()
        self.assertEqual(set(locales), set(LANGUAGES))

    def test_atomic_publication_and_failure_cleanup(self):
        for fail_at in [None, 'write', 'flush', 'fsync', 'replace']:
            with self.subTest(fail_at=fail_at):
                stream = mock.MagicMock()
                stream.name = '/owned/catalog.unique.tmp'
                stream.__enter__.return_value = stream
                if fail_at in ['write', 'flush']:
                    getattr(stream, fail_at).side_effect = OSError('simulated storage failure')
                with mock.patch.object(generator.tempfile, 'NamedTemporaryFile', return_value=stream), \
                     mock.patch.object(generator.os, 'fsync') as sync, \
                     mock.patch.object(generator.os, 'replace') as replace, \
                     mock.patch.object(generator.os, 'unlink') as unlink:
                    sync.side_effect = OSError('sync failed') if fail_at == 'fsync' else None
                    replace.side_effect = OSError('replace failed') if fail_at == 'replace' else None
                    if fail_at:
                        with self.assertRaises(OSError):
                            generator.atomic_write('/owned/catalog.h', 'complete')
                        unlink.assert_called_once_with(stream.name)
                        if fail_at != 'replace':
                            replace.assert_not_called()
                    else:
                        generator.atomic_write('/owned/catalog.h', 'complete')
                        replace.assert_called_once_with(stream.name, Path('/owned/catalog.h'))
                        unlink.assert_not_called()
                    stream.__exit__.assert_called_once()


if __name__ == '__main__':
    unittest.main()
