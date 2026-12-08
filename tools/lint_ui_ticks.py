#!/usr/bin/env python3
"""Aponta setters de estilo/texto do LVGL chamados sem condição dentro de funções de
update/render (as que rodam em todo tick da tela). No LVGL, lv_obj_set_style_*() e
lv_label_set_text() sempre refazem layout e redesenham, mesmo com o mesmo valor: num tick
de 500 ms isso vira redesenho constante (e, na P4, o piscar azul por banda da PSRAM).

Use setLabelIfChanged()/setTextColorIfChanged() ou guarde com "if (mudou)".

  python3 tools/lint_ui_ticks.py [pastas...]     # padrão: esp32-p4/src/modules
Saída: arquivo:linha função  chamada   (código 1 se achou algo)
"""
import re, sys, glob, os

TICK = re.compile(r'(render|update|tick|refresh)', re.I)
SKIP = re.compile(r'(build|make|create|init|begin)', re.I)
CALL = re.compile(r'\b(lv_obj_set_style_\w+|lv_label_set_text(?:_fmt)?)\s*\(')
FUNC = re.compile(r'\n(?:static\s+)?(?:inline\s+)?[\w:<>*&\s]+?\b(\w+)\s*\([^;{)]*\)\s*\{')


def strip(s):
    s = re.sub(r'//[^\n]*', lambda m: ' ' * len(m.group()), s)
    s = re.sub(r'/\*.*?\*/', lambda m: re.sub(r'[^\n]', ' ', m.group()), s, flags=re.S)
    return re.sub(r'"(?:\\.|[^"\\])*"', lambda m: '"' + ' ' * (len(m.group()) - 2) + '"', s)


def scan(path):
    src = strip(open(path, encoding='utf-8').read())
    out = []
    for m in FUNC.finditer(src):
        name = m.group(1)
        if not TICK.search(name) or SKIP.search(name) or name in ('if', 'for', 'while', 'switch'):
            continue
        i, depth, cond = m.end(), 1, []
        line_start = i
        while i < len(src) and depth:
            c = src[i]
            if c == '{':
                depth += 1
            elif c == '}':
                depth -= 1
            elif c == '\n':
                line_start = i + 1
            if depth == 1:
                cm = CALL.match(src, i)
                if cm:
                    line = src[line_start:i]
                    # same-line guard: "if (...) call" / "cond ? ...": not reported
                    if not re.search(r'\b(if|else|while|for)\b|\?|&&|\|\|', line):
                        out.append((src[:i].count('\n') + 1, name, cm.group(1)))
            i += 1
    return out


def main():
    roots = sys.argv[1:] or ['esp32-p4/src/modules']
    hits = []
    for r in roots:
        for f in sorted(glob.glob(os.path.join(r, '**', '*.cpp'), recursive=True)):
            hits += [(f, *h) for h in scan(f)]
    for f, ln, fn, call in hits:
        print(f'{f}:{ln} {fn}  {call}')
    print(f'{len(hits)} chamada(s) sem guarda em funções de tick', file=sys.stderr)
    return 1 if hits else 0


if __name__ == '__main__':
    sys.exit(main())
