# Extracts the label textures this tool reads into L/<lang>/<name>.png, from the
# game's own files copied off the player's disc (not part of the repository):
#   python extract.py <folder with en/ fr/ ge/ it/ sp/ jp/ each holding opening.res and gl_pack.res>
import sys, os, shutil
from res import entries
from gim import to_png
src = sys.argv[1]
for l in ['en', 'fr', 'ge', 'it', 'sp', 'jp']:
    os.makedirs(f'L/{l}', exist_ok=True)
    for f, names in [('opening.res', ['key_c00', 'key_c02', 'menu01', 'press00']), ('gl_pack.res', ['menu04', 'save00'])]:
        d = open(os.path.join(src, l, f), 'rb').read()
        for e in entries(d):
            if e[0] in names and e[1] == 'gim':
                to_png(d[e[3]:e[3] + e[2]], f'L/{l}/{e[0]}.png')
os.makedirs('L/m4', exist_ok=True)
shutil.copy('L/en/menu04.png', 'L/m4/menu04.png')
print('done')
