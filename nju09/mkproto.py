#!/usr/bin/env python3
"""Generate nju09/proto.h without cproto.

The build used to depend on `cproto`, which is not installed everywhere (and
is not packaged in some minimal images).  proto.h only needs to hold forward
declarations of the functions defined by the CGI sources, so a small parser is
enough:

    python3 mkproto.py -o proto.h BBSLIB.c bbs*.c ...

The parser understands the K&R-ish "type on its own line, then name(args)"
style this tree uses, skips control keywords, rebuilds K&R parameter lists from
the old-style declarations, skips `static` functions (cproto's default: they are
internal to a file and two files may reuse the same name) and refuses to emit
duplicates.
"""

import argparse
import re
import sys

CONTROL = {
    'if', 'for', 'while', 'switch', 'return', 'else', 'do', 'sizeof',
    'case', 'default', 'goto', 'typedef', 'struct', 'union', 'enum',
}

COMMENT_OR_STRING = re.compile(
    r'/\*.*?\*/'          # block comment
    r'|//[^\n]*'          # line comment
    r'|"(?:\\.|[^"\\])*"'  # string literal
    r"|'(?:\\.|[^'\\])*'",  # char literal
    re.S,
)

def strip_noise(text):
    """Blank out comments and literals, keeping offsets and newlines."""

    def blank(match):
        s = match.group(0)
        return re.sub(r'[^\n]', ' ', s)

    return COMMENT_OR_STRING.sub(blank, text)


TYPE_LINE = re.compile(r'^[A-Za-z_][A-Za-z0-9_\s\*\[\]]*$')
NAME_LINE = re.compile(r'^([A-Za-z_][A-Za-z0-9_]*)\s*\(')


def _balance(sig):
    return sig.count('(') - sig.count(')')


def _tidy(part):
    part = ' '.join(part.split())
    part = re.sub(r'\s*\(\s*', '(', part)
    part = re.sub(r'\s*\)', ')', part)
    part = re.sub(r'\s*,\s*', ', ', part)
    part = re.sub(r'\s*\*\s*', '*', part)
    return part.strip()


def kr_args(argline, decl):
    """Rebuild a prototype parameter list from K&R style declarations."""
    names = [x.strip() for x in argline.split(',') if x.strip()]
    mapping = {}
    for stmt in decl.split(';'):
        stmt = ' '.join(stmt.split())
        if not stmt:
            continue
        base = None
        for part in stmt.split(','):
            part = part.strip()
            suffix = ''.join(re.findall(r'\[[^\]]*\]', part))
            bare = re.sub(r'\[[^\]]*\]', '', part).strip()
            m = re.search(r'([A-Za-z_][A-Za-z0-9_]*)\s*$', bare)
            if not m:
                continue
            name = m.group(1)
            head = bare[:m.start()]
            stars = head.count('*')
            if base is None:
                base = re.sub(r'[\s\*]+$', '', head).strip()
            mapping[name] = (base, stars, suffix)
            base = re.sub(r'[\s\*]+$', '', base).strip()
    out = []
    for name in names:
        base, stars, suffix = mapping.get(name, ('int', 0, ''))
        decl = base
        if stars:
            decl += ' ' + '*' * stars
        if suffix:
            out.append('%s %s%s' % (decl, name, suffix))
        elif stars:
            out.append('%s%s' % (decl, name))
        else:
            out.append('%s %s' % (decl, name))
    return ', '.join(out)


def prototypes(path):
    try:
        with open(path, 'r', encoding='utf-8', errors='replace') as fp:
            raw = fp.read()
    except OSError as err:
        print('mkproto: cannot read %s: %s' % (path, err), file=sys.stderr)
        return []

    lines = strip_noise(raw).split('\n')
    out = []
    i = 0
    while i < len(lines):
        m = NAME_LINE.match(lines[i])
        if not m or m.group(1) in CONTROL:
            i += 1
            continue

        # collect the signature, which may span several lines
        sig = lines[i]
        j = i
        while _balance(sig) > 0 and j + 1 < len(lines):
            j += 1
            sig += ' ' + lines[j]
        if _balance(sig) != 0:
            i += 1
            continue

        # a definition must be followed by a body, possibly after K&R
        # style parameter declarations
        k = j + 1
        while k < len(lines) and not lines[k].strip():
            k += 1
        kr = ''
        body = sig.rstrip().endswith('{')
        if not body and k < len(lines) and lines[k].lstrip().startswith('{'):
            body = True
        if not body:
            while k < len(lines):
                cur = lines[k].strip()
                if cur.startswith('{'):
                    body = True
                    break
                if ';' in cur and '(' not in cur and '=' not in cur:
                    kr += ' ' + cur
                    k += 1
                    continue
                break
        if not body:
            i += 1
            continue

        # walk backwards for the return type
        t = i - 1
        type_lines = []
        while t >= 0:
            cand = lines[t].strip()
            if not cand or cand.endswith(';') or cand.endswith('}') or cand.endswith('{'):
                break
            if '=' in cand or not TYPE_LINE.match(cand):
                break
            type_lines.insert(0, cand)
            t -= 1
        if not type_lines:
            i += 1
            continue

        rtype = _tidy(' '.join(type_lines))
        name = m.group(1)
        # cproto's default: skip internal-linkage functions; each file
        # declares its own static helpers (and two files may even reuse the
        # same name, e.g. inform() in bbsdenyadd.c and bbsdenyall.c).
        if rtype.startswith('static'):
            i = j + 1
            continue
        raw_args = sig[sig.index('(') + 1:sig.rindex(')')] if '(' in sig else ''
        raw_args = _tidy(raw_args).rstrip('{').strip()
        if kr:
            args = kr_args(raw_args, kr)
        elif raw_args in ('', 'void'):
            args = 'void'
        else:
            args = raw_args
        if rtype.endswith('*'):
            rtype = rtype[:-1].rstrip() + ' *'
            out.append('%s%s(%s);' % (rtype, name, args))
        else:
            out.append('%s %s(%s);' % (rtype, name, args))
        i = j + 1
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description='generate proto.h')
    ap.add_argument('-o', '--output', default='proto.h')
    ap.add_argument('sources', nargs='+')
    ns = ap.parse_args(argv)

    lines = [
        '/* proto.h - generated by mkproto.py (cproto replacement).',
        ' * Forward declarations for the CGI sources in this directory. */',
        '',
    ]
    seen = set()
    total = 0
    for src in ns.sources:
        protos = prototypes(src)
        if not protos:
            continue
        group = []
        for proto in protos:
            key = re.sub(r'\s+', ' ', proto)
            if key in seen:
                continue
            seen.add(key)
            group.append(proto)
        if group:
            lines.append('/* %s */' % src)
            lines.extend(group)
            lines.append('')
            total += len(group)

    with open(ns.output, 'w', encoding='utf-8') as fp:
        fp.write('\n'.join(lines).rstrip('\n') + '\n')
    print('mkproto: %d prototypes, %d files -> %s'
          % (total, len(ns.sources), ns.output), file=sys.stderr)


if __name__ == '__main__':
    main()
