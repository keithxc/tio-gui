#!/usr/bin/env python3
"""Catalog-only checks. Run with python3 -B tests/test_native_catalog.py.

All fixtures, compiled MO data and fault-injection file handles stay in memory.
No application build or output directory is needed.
"""
import gettext
import importlib.util
import io
from pathlib import Path
import subprocess
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('native_catalog', ROOT / 'scripts/native-catalog.py')
generator = importlib.util.module_from_spec(spec)
spec.loader.exec_module(generator)


def load_po(language):
    result = subprocess.run(['msgfmt', '--check', '-o', '-', str(ROOT / 'po' / (language + '.po'))],
                            check=True, capture_output=True)
    return gettext.GNUTranslations(io.BytesIO(result.stdout))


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
        catalogs = {language: load_po(language) for language in ['zh_CN', 'zh_TW', 'ja', 'de']}
        base = catalogs['zh_CN']._catalog
        ids = {key[0] if isinstance(key, tuple) else key for key in base}
        for language, catalog in catalogs.items():
            with self.subTest(language=language):
                keys = {key[0] if isinstance(key, tuple) else key for key in catalog._catalog}
                self.assertEqual(keys, ids)
                with mock.patch.object(generator.gettext, 'GNUTranslations', return_value=catalog), \
                     mock.patch.object(Path, 'open', return_value=io.BytesIO()):
                    entries, plurals, forms = generator.read_catalog('in-memory.mo')
                self.assertEqual(len(entries) + len(plurals), len(ids) - 1)
                self.assertEqual(forms, 2 if language == 'de' else 1)
                self.assertTrue(plurals)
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
            header = generator.render_catalogs([('zh_CN', 'cn'), ('zh_TW', 'tw')])
        self.assertIn('NativeCatalogEntry native_catalog[]', header)
        self.assertIn('NativeCatalogEntry native_catalog_zh_TW[]', header)
        self.assertIn('native_catalog_languages[]', header)
        with self.assertRaisesRegex(ValueError, 'unsupported native language'):
            generator.render_catalogs([('unsupported', 'memory')])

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
