#!/usr/bin/env python3
"""Embed gettext catalogs, independently of host locales and bundle paths.

The legacy invocation MO HEADER embeds zh_CN. Additional catalogs use
--catalog LANGUAGE=MO (zh_TW, ja, de, ko). Only the plural rules used by the
shipped catalogs are supported; unknown rules fail instead of losing forms.
"""
import argparse
import gettext
import os
from pathlib import Path
import re
import tempfile

LANGUAGES = {"zh_CN", "zh_TW", "ja", "de", "ko"}


def c_literal(value):
    """Encode UTF-8 bytes without C escape-boundary or source-charset ambiguity."""
    if "\0" in value:
        raise ValueError("embedded NUL is not supported in native catalog strings")
    return '"' + ''.join(f'\\{byte:03o}' for byte in value.encode('utf-8')) + '"'


def read_catalog(path):
    with Path(path).open('rb') as stream:
        catalog = gettext.GNUTranslations(stream)
    singular, plural = [], {}
    for key, value in catalog._catalog.items():
        if not key:
            continue
        if isinstance(key, tuple):
            plural.setdefault(key[0], {})[key[1]] = value
        elif isinstance(key, str) and isinstance(value, str):
            singular.append((key, value))
        else:
            raise ValueError("unsupported native catalog entry")
    rule = re.sub(r'\s+', '', catalog.info().get('plural-forms', ''))
    rules = {'nplurals=1;plural=0;': 1,
             'nplurals=2;plural=(n!=1);': 2,
             'nplurals=2;plural=n!=1;': 2}
    forms = rules.get(rule, 0)
    if plural and not forms:
        raise ValueError(f"unsupported native plural rule: {rule!r}")
    for key, values in plural.items():
        if set(values) != set(range(forms)):
            raise ValueError(f"incomplete plural forms for {key!r}")
    return sorted(singular), sorted(plural.items()), forms


def render_catalogs(catalogs):
    lines = ['/* Generated gettext catalogs; do not edit. */', '#pragma once',
             'typedef struct { const char *id, *value; } NativeCatalogEntry;',
             'typedef struct { const char *id, *forms[2]; } NativePluralEntry;',
             'typedef struct { const char *language; const NativeCatalogEntry *entries;',
             '    unsigned count; const NativePluralEntry *plurals; unsigned plural_count, forms;',
             '} NativeCatalogLanguage;']
    descriptors = []
    for language, path in catalogs:
        if language not in LANGUAGES:
            raise ValueError(f"unsupported native language: {language}")
        entries, plurals, forms = read_catalog(path)
        # Keep the legacy name used by native_console_app.c for retranslation.
        name = 'native_catalog' if language == 'zh_CN' else 'native_catalog_' + language
        lines.append(f'static const NativeCatalogEntry {name}[] = {{')
        rows = ['{' + c_literal(k) + ', ' + c_literal(v) + '},' for k, v in entries]
        # Twelve entries per physical line keeps generated headers compact too.
        lines.extend('    ' + ' '.join(rows[i:i+12]) for i in range(0, len(rows), 12))
        if not entries:
            lines.append('    {0, 0},')
        lines.append('};')
        lines.append(f'static const NativePluralEntry {name}_plurals[] = {{')
        for key, values in plurals:
            values = [c_literal(values[i]) for i in range(forms)]
            values += ['0'] * (2 - forms)
            lines.append('    {' + c_literal(key) + ', {' + ', '.join(values) + '}},')
        if not plurals:
            lines.append('    {0, {0, 0}},')
        lines.append('};')
        descriptors.append('    {' + c_literal(language) + f', {name}, {len(entries)}, '
                           f'{name}_plurals, {len(plurals)}, {forms}' + '},')
    lines.append('static const NativeCatalogLanguage native_catalog_languages[] = {')
    lines.extend(descriptors)
    lines.extend(['};', ''])
    return '\n'.join(lines)


def atomic_write(destination, text):
    destination = Path(destination)
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(mode='w', encoding='utf-8', newline='\n',
                                         dir=destination.parent, prefix=destination.name + '.',
                                         suffix='.tmp', delete=False) as stream:
            temporary = stream.name
            stream.write(text)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, destination)
        temporary = None
    finally:
        if temporary is not None:
            os.unlink(temporary)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mo')
    parser.add_argument('header')
    parser.add_argument('--catalog', action='append', default=[], metavar='LANGUAGE=MO')
    args = parser.parse_args()
    catalogs = [('zh_CN', args.mo)]
    try:
        for extra in args.catalog:
            language, path = extra.split('=', 1)
            if language in {key for key, _ in catalogs}:
                raise ValueError(f"duplicate native language: {language}")
            catalogs.append((language, path))
        atomic_write(args.header, render_catalogs(catalogs))
    except (OSError, ValueError, EOFError) as error:
        parser.exit(1, f'native-catalog: {error}\n')


if __name__ == '__main__':
    main()
