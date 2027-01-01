#!/usr/bin/env python3
"""Draws the logos, the colours and the two figures of the README, as SVG.

The text becomes outlines, because GitHub does not load fonts inside images. The fonts come from
website/index.html. Run it after a change to ROWS, the numbers of benchmarks/results/network.csv:

    pip install fonttools brotli
    python3 brand/make.py
"""
import base64, io, re
from pathlib import Path
from fontTools.ttLib import TTFont
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen

HERE = Path(__file__).parent
SITE = (HERE.parent / 'website/index.html').read_text(encoding='utf-8')

ROWS = [('BloodSocket', 865), ('µWebSockets.js', 961), ('Sockudo', 6189), ('Socket.IO', 6988), ('Laravel Reverb', 7556)]

NIGHT, BONE, ASH, BLOOD, FRESH = '#0a0a0a', '#f2f2f2', '#a6a6a6', '#dc1f3a', '#ff4d63'
THEMES = {
    'dark': dict(ink=BONE, mid=ASH, us=FRESH, bar='#6b6b6b', dot='#333333', wire='#3a3a3a'),
    'light': dict(ink=NIGHT, mid='#5c5c5c', us='#c4162f', bar='#8f8f8f', dot='#d4d4d4', wire='#cfcfcf'),
}
# 32 by 42. The slots are holes, so the drop works on any background.
DROP = 'M16 0C19 9 31 17 31 27a15 15 0 0 1-30 0C1 17 13 9 16 0zM9 21v10h4V21zM19 21v10h4V21z'
STILL = '@media(prefers-reduced-motion:reduce){*{animation:none!important}}'


def font(family):
    data = re.search(r'@font-face\{font-family:"%s";font-weight:400[^}]*?base64,([^)"]+)' % family, SITE)[1]
    return TTFont(io.BytesIO(base64.b64decode(data)))


ANTON, MONO = font('Anton'), font('IBM Plex Mono')


def num(v):
    text = f'{v:.1f}'.rstrip('0').rstrip('.')
    return '0' if text in ('-0', '') else text


def outline(face, text, size, x, y, align=0):
    """The path of a line of text, and its width. align: 0 left, .5 centre, 1 right."""
    glyphs, names, k = face.getGlyphSet(), face.getBestCmap(), size / face['head'].unitsPerEm
    wide = sum(glyphs[names[ord(c)]].width for c in text) * k
    x -= wide * align
    pen = SVGPathPen(glyphs, ntos=num)
    for c in text:
        glyph = glyphs[names[ord(c)]]
        glyph.draw(TransformPen(pen, (k, 0, 0, -k, x, y)))
        x += glyph.width * k
    return pen.getCommands(), wide


def text(face, line, size, x, y, fill, align=0, more=''):
    return f'<path{more} fill="{fill}" d="{outline(face, line, size, x, y, align)[0]}"/>'


def save(name, wide, high, title, body):
    svg = f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {num(wide)} {num(high)}"><title>{title}</title>{body}</svg>\n'
    (HERE / name).write_text(svg, encoding='utf-8', newline='\n')


def name(theme, ink, size=100):
    """BLOODSOCKET, with the drop as the second O."""
    cap = .86 * size
    k = cap * .98 / 32
    gap, top = size * .035, 42 * k - cap * 1.02
    left, a = outline(ANTON, 'BLOODS', size, 0, top + cap)
    x = a + gap
    right, b = outline(ANTON, 'CKET', size, x + 30 * k + gap, top + cap)
    save(f'name-{theme}.svg', x + 30 * k + gap + b, 42 * k, 'BloodSocket',
         f'<path fill="{ink}" d="{left}{right}"/><path fill="{BLOOD}" transform="translate({num(x - k)}) scale({k:.4f})" d="{DROP}"/>')


def memory(theme, c):
    """A bar for each server. They all grow at the same speed, like the glasses of the trailer."""
    left, full, high, step, most = 170, 530, 24, 44, max(mib for _, mib in ROWS)
    body, css = [], []
    for i, (server, mib) in enumerate(ROWS):
        y, w, ours = 14 + i * step, mib / most * full, i == 0
        body += [
            text(MONO, server, 16, left - 16, y + 17.5, c['us'] if ours else c['ink'], 1),
            f'<path class="b b{i}" fill="{BLOOD if ours else "url(#d)"}" d="M{left} {y}h{num(w)}v{high}H{left}z"/>',
            text(ANTON, f'{mib:,}', 22, left + w + 12, y + 21.5, c['us'] if ours else c['ink'], 0, f' class="v v{i}"'),
        ]
        css.append(f'.b{i}{{animation-duration:{3 * mib / most:.2f}s}}.v{i}{{animation-delay:{3 * mib / most:.2f}s}}')
    y = 30 + len(ROWS) * step
    body.append(text(MONO, 'MiB of memory with 100,000 people connected. Average of 4 runs.', 13, left, y, c['mid']))
    save(f'memory-{theme}.svg', 800, y + 12, 'MiB of memory with 100,000 people connected: ' + ', '.join(f'{s} {m:,}' for s, m in ROWS),
         f'<style>.b{{transform-origin:{left}px 0;animation:g 1s linear both}}.v{{animation:s .2s both}}{"".join(css)}'
         f'@keyframes g{{from{{transform:scaleX(0)}}}}@keyframes s{{from{{opacity:0}}}}{STILL}</style>'
         f'<pattern id="d" width="8" height="8" patternUnits="userSpaceOnUse"><path fill="{c["bar"]}" d="M0 0h8v8H0z"/>'
         f'<path fill="{c["dot"]}" d="M0 0h2v2H0zM4 4h2v2H4z"/></pattern>{"".join(body)}')


def flow(theme, c):
    """One message goes in, and everyone gets it."""
    rows = (32, 110, 188)
    wire = lambda d, first='': (f'<path fill="none" stroke="{c["wire"]}" stroke-width="2" d="{d}"/><path class="m{first}" fill="none" '
                                f'stroke="{BLOOD}" stroke-width="9" stroke-dasharray="24 500" pathLength="400" d="{d}"/>')
    box = lambda x, y, w, h: f'<path fill="none" stroke="{c["ink"]}" stroke-width="2" d="M{x} {y}h{w}v{h}h-{w}z"/>'
    body = [wire('M214 110H352', ' a')]
    body += [wire('M448 110H590' if y == 110 else f'M448 110C520 110 520 {y} 590 {y}') for y in rows]
    body += [box(54, 76, 160, 68), text(ANTON, 'YOUR APP', 26, 134, 120, c['ink'], .5), text(MONO, 'sends one message', 13, 134, 170, c['mid'], .5)]
    body += [box(590, y - 22, 64, 44) + f'<path fill="{c["ink"]}" d="M590 {y - 22}h64v9h-64z"/>' for y in rows]
    body += [text(MONO, 'everyone', 16, 672, 105, c['ink']), text(MONO, 'who is online', 13, 672, 125, c['mid'])]
    body += [f'<path fill="{BLOOD}" transform="translate(354.3 39) scale(2.857)" d="{DROP}"/>', text(MONO, 'BloodSocket', 14, 400, 196, c['us'], .5)]
    save(f'flow-{theme}.svg', 800, 224, 'Your app sends one message to BloodSocket, which passes it on to everyone who is online',
         f'<style>.m{{stroke-dashoffset:25;animation:o 3s linear infinite}}.a{{animation-name:i}}@keyframes i{{0%{{stroke-dashoffset:25}}'
         f'30%,100%{{stroke-dashoffset:-401}}}}@keyframes o{{0%,36%{{stroke-dashoffset:25}}66%,100%{{stroke-dashoffset:-401}}}}{STILL}</style>{"".join(body)}')


def colors():
    tiles = [('Night', NIGHT, BONE), ('Bone', BONE, NIGHT), ('Ash', ASH, NIGHT), ('Blood', BLOOD, BONE), ('Fresh', FRESH, NIGHT)]
    body = ''.join(f'<path fill="{fill}" d="M{i * 160} 0h160v130H{i * 160}z"/>' + text(ANTON, who.upper(), 28, i * 160 + 16, 92, ink)
                   + text(MONO, fill, 14, i * 160 + 16, 114, ink) for i, (who, fill, ink) in enumerate(tiles))
    save('colors.svg', 800, 130, ', '.join(f'{who} {fill}' for who, fill, _ in tiles),
         body + '<path fill="none" stroke="#808080" stroke-opacity=".4" d="M.5.5h799v129H.5z"/>')


save('mark.svg', 32, 42, 'BloodSocket', f'<path fill="{BLOOD}" d="{DROP}"/>')
save('icon.svg', 64, 64, 'BloodSocket', f'<path fill="{BLOOD}" d="M0 0h64v64H0z"/><path fill="{BONE}" transform="translate(16 9)" d="{DROP}"/>')
for theme, palette in THEMES.items():
    name(theme, palette['ink'])
    memory(theme, palette)
    flow(theme, palette)
colors()
