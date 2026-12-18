"""Report Lua short strings ("..." or '...') that contain a raw line break.

Lua refuses these with "unfinished string". Skips comments and long brackets.
"""
import re
import sys

LONG_OPEN = re.compile(rb'\[(=*)\[')


def check(path):
    s = open(path, 'rb').read()
    i, n, line, errs = 0, len(s), 1, []
    while i < n:
        c = s[i:i + 1]
        if c == b'\n':
            line += 1; i += 1
        elif s.startswith(b'--', i):
            m = LONG_OPEN.match(s, i + 2)
            if m:
                end = s.find(b']' + m.group(1) + b']', m.end())
                end = n if end < 0 else end + len(m.group(1)) + 2
            else:
                end = s.find(b'\n', i)
                end = n if end < 0 else end
            line += s.count(b'\n', i, end); i = end
        elif c == b'[' and LONG_OPEN.match(s, i):
            m = LONG_OPEN.match(s, i)
            end = s.find(b']' + m.group(1) + b']', m.end())
            end = n if end < 0 else end + len(m.group(1)) + 2
            line += s.count(b'\n', i, end); i = end
        elif c in (b'"', b"'"):
            start_line, j = line, i + 1
            while j < n:
                d = s[j:j + 1]
                if d == b'\\':
                    if s[j + 1:j + 2] == b'\n':
                        line += 1
                    j += 2; continue
                if d == c:
                    break
                if d in (b'\n', b'\r'):
                    errs.append(start_line)
                    break
                j += 1
            i = j + 1
        else:
            i += 1
    return errs


bad = 0
for p in sys.argv[1:]:
    e = check(p)
    bad += len(e)
    print(p, 'OK' if not e else 'unfinished string at line(s) %s' % e)
sys.exit(1 if bad else 0)
