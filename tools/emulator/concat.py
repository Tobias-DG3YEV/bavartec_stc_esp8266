"""Merges the .ino files of a sketch directory like the Arduino builder does."""
import pathlib, re, sys

d = pathlib.Path(sys.argv[1])
main = d / f"{d.name}.ino"
files = [main] + sorted(p for p in d.glob("*.ino") if p != main)
text = {p: p.read_text() for p in files}

# "type name(args) {" at the start of a line, outside extern "C" and namespaces
FUNC = re.compile(r"^((?:const )?[A-Za-z_][\w:]*(?: [\w:]+)?[ *&]*[*& ])(\w+)\(([^;{}]*)\) \{$", re.M)
SKIP = re.compile(r'^(?:extern "C"|namespace \w+) \{.*?^\} // (?:extern|namespace)', re.M | re.S)
protos = []
for p in files:
    body = SKIP.sub("", text[p])
    for ret, name, args in FUNC.findall(body):
        if ret.split()[0] in ("else", "return", "struct", "enum", "static_assert"):
            continue
        args = re.sub(r"\s*=\s*[^,)]+", "", args)
        protos.append(f"{ret}{name}({args});")

out = ["#include <Arduino.h>"]
first = text[main]
cut = FUNC.search(first).start()          # prototypes go before the first function
head, rest = first[:cut], first[cut:]
out += [f'#line 1 "{main.name}"', head, *protos, f'#line {head.count(chr(10)) + 1} "{main.name}"', rest]
for p in files[1:]:
    out += [f'#line 1 "{p.name}"', text[p]]
for p in files:
    p.unlink()
main.write_text("\n".join(out) + "\n")
