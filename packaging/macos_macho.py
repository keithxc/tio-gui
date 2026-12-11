"""Parse Mach-O load commands by slice and resolve explicit dyld contexts."""
from pathlib import Path
import re

LOADS = {'LC_LOAD_DYLIB', 'LC_LOAD_WEAK_DYLIB', 'LC_REEXPORT_DYLIB',
         'LC_LOAD_UPWARD_DYLIB', 'LC_LAZY_LOAD_DYLIB'}


def load_commands(text):
    slices = {}
    architecture, command = 'default', None
    for line in text.splitlines():
        header = re.search(r'\(architecture ([^)]+)\):$', line)
        if header:
            architecture, command = header.group(1), None
        current = slices.setdefault(architecture, {'loads': [], 'rpaths': []})
        stripped = line.strip()
        if stripped.startswith('Load command '):
            command = None
        elif stripped.startswith('cmd '):
            command = stripped[4:]
        elif command in LOADS and stripped.startswith('name '):
            current['loads'].append(stripped[5:].split(' (offset ', 1)[0])
        elif command == 'LC_RPATH' and stripped.startswith('path '):
            current['rpaths'].append(stripped[5:].split(' (offset ', 1)[0])
    # Universal otool emits a filename preamble before the architecture sections.
    if len(slices) > 1 and 'default' in slices and not any(slices['default'].values()):
        del slices['default']
    return slices


def expand(value, original, executable):
    for token, directory in (('@loader_path', original.parent), ('@executable_path', executable)):
        if value == token or value.startswith(token + '/'):
            return directory / value[len(token):].lstrip('/')
    if value.startswith('@'):
        raise ValueError(f'Unsupported dyld path: {value}')
    path = Path(value)
    if not path.is_absolute():
        raise ValueError(f'Relative dyld path: {value}')
    return path


def runpaths(commands, original, executable, inherited=()):
    own = [expand(path, original, executable) for path in commands['rpaths']]
    return tuple(dict.fromkeys([*own, *inherited]))


def resolve(dependency, original, executable, paths):
    if dependency.startswith('@rpath/'):
        candidates = [root / dependency[len('@rpath/'):] for root in paths]
    else:
        candidates = [expand(dependency, original, executable)]
    found = {path.resolve() for path in candidates if path.is_file()}
    if len(found) != 1:
        raise ValueError(f'Unresolved or conflicting dependency: {dependency} in {original}')
    return found.pop()
