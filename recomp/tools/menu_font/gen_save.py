# Appends the save-message font and texts to native_menu_glyphs.inc (run after gen_table.py).
import savecut, savetext, os
order=['en','fr','ge','it','sp']
def cesc(ch):
    if ch=="'": return "\\'"
    if ch=='\\': return '\\\\'
    return ch if ord(ch)<128 else '\\u%04X'%ord(ch)
def sesc(t): return ''.join(c if ord(c)<128 else ''.join('\\%03o'%b for b in c.encode('utf-8')) for c in t.replace('\\','\\\\').replace('"','\\"'))
lines=['','// The save messages (gl_pack.res save00, 4-bit, 480x512): each language\'s own font,',
       '// letters 15 rows tall; and the new texts ("=y": the original line at row y, kept).',
       'struct SaveFont { const char *lang; int gap, space; std::vector<Glyph> glyphs; };',
       'static const SaveFont kSaveFonts[] = {']
for i,l in enumerate(order):
    gl,(gap,space),bad=savecut.build(l)
    lines.append(f'    {{"{l}", {gap}, {space}, {{')
    for ch in sorted(gl):
        v=gl[ch]; ws=sorted(x[2] for x in v); m=ws[len(ws)//2]
        img,off,core,L,y0=next(x for x in v if x[2]==m)
        lines.append(f"        {{U'{cesc(ch)}', {i}, 4, {L}, {y0}, {img.shape[1]}, {off}, {core}}},")
    lines.append('    }},')
lines.append('};')
lines.append('struct SaveText { std::vector<const char *> notice, space; };')
lines.append('static const SaveText kSaveTexts[] = {')
for l in order:
    n,s=savetext.NEW[l]
    lines.append('    {{'+', '.join(f'"{sesc(t)}"' for t in n)+'}, {'+', '.join(f'"{sesc(t)}"' for t in s)+'}},  // '+l)
lines.append('};')
p=os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','..','host','native_menu_glyphs.inc')
if not os.path.exists(p): p='/home/claude/w/aljibaxc/recomp/host/native_menu_glyphs.inc'
txt=open(p).read()
i=txt.find('\n// The save messages'); txt=txt if i<0 else txt[:i]
open(p,'w').write(txt.rstrip('\n')+'\n'+'\n'.join(lines)+'\n')
print('ok',len(lines))
