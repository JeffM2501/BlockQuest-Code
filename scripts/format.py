"""Format BlockQuest's C++ with clang-format (code/.clang-format: Allman braces, 4 spaces, no
line wrapping).

    python scripts/format.py            format every .h / .cpp under src/
    python scripts/format.py --check    list files that would change (exit 1 if any)
    python scripts/format.py FILE...    format just these

clang-format can't keep a one-line struct or enum on one line, so those written on a single line
(`struct Cooldown { double until = 0.0; };`, `enum class Mode { A, B };`) are put back on one line
after formatting.
Uses CLANG_FORMAT if set, else clang-format on PATH, else the one Visual Studio ships.
"""
import glob
import os
import re
import shutil
import subprocess
import sys

CODE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ONE_LINE_RECORD = re.compile(r'^(\s*)(?:struct|class|union|enum class|enum) ([A-Za-z_]\w*)(?: : [^{]*)? \{.*\};\s*(//.*)?$')


def find_clang_format():
    if os.environ.get('CLANG_FORMAT'):
        return os.environ['CLANG_FORMAT']
    on_path = shutil.which('clang-format')
    if on_path:
        return on_path
    for pattern in [r'C:\Program Files\Microsoft Visual Studio\*\*\VC\Tools\Llvm\x64\bin\clang-format.exe',
                    r'C:\Program Files (x86)\Microsoft Visual Studio\*\*\VC\Tools\Llvm\x64\bin\clang-format.exe']:
        hits = sorted(glob.glob(pattern))
        if hits:
            return hits[-1]
    sys.exit('clang-format not found: install the Visual Studio "C++ Clang tools" or set CLANG_FORMAT')


def restore_one_line_records(original, formatted):
    """Put records that were written on one line back on one line."""
    records = []
    for line in original.splitlines():
        m = ONE_LINE_RECORD.match(line)
        if m:
            records.append((m.group(1), m.group(2), line.rstrip()))
    if not records:
        return formatted
    lines = formatted.split('\n')
    for indent, name, text in records:
        head = re.compile(r'^' + re.escape(indent) + r'(?:struct|class|union|enum class|enum) ' + re.escape(name) + r'\b(?![^{;]*;)')
        for i, line in enumerate(lines):
            if not head.match(line) or line.rstrip().endswith('};'):
                continue
            # The record runs to the first `};` at its own indentation.
            end = next((j for j in range(i + 1, len(lines)) if lines[j].startswith(indent + '};')), None)
            if end is None or end - i > 40:
                continue
            lines[i:end + 1] = [text]
            break
    return '\n'.join(lines)


def format_file(clang, path, check):
    with open(path, 'r', encoding='utf-8', newline='') as f:
        original = f.read()
    style = '--style=file:' + os.path.join(CODE, '.clang-format')
    out = subprocess.run([clang, style, '--assume-filename=' + path], input=original.encode('utf-8'),
                         capture_output=True, check=True).stdout.decode('utf-8')
    newline = '\r\n' if '\r\n' in original else '\n'
    out = out.replace('\r\n', '\n')
    out = restore_one_line_records(original.replace('\r\n', '\n'), out).replace('\n', newline)
    if out == original:
        return False
    if not check:
        with open(path, 'w', encoding='utf-8', newline='') as f:
            f.write(out)
    return True


def main():
    args = [a for a in sys.argv[1:] if a != '--check']
    check = '--check' in sys.argv
    clang = find_clang_format()
    files = args or sorted(glob.glob(os.path.join(CODE, 'src', '**', '*.h'), recursive=True) +
                           glob.glob(os.path.join(CODE, 'src', '**', '*.cpp'), recursive=True))
    changed = [f for f in files if format_file(clang, f, check)]
    for f in changed:
        print(('would change ' if check else 'formatted ') + os.path.relpath(f, CODE))
    print(f'{len(changed)} of {len(files)} file(s) {"need formatting" if check else "changed"}')
    return 1 if check and changed else 0


if __name__ == '__main__':
    sys.exit(main())
