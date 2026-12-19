# Letter spacing as the game's own labels have it: for each pair of letters side
# by side in a word of the source textures, the gap between their cores (median
# over every place it occurs). Used by gen_table.py.
import atlas, langtext, numpy as np, collections
from PIL import Image
def pair_gaps(lang, base='L'):
    gaps=collections.defaultdict(list)
    for tex,rows in langtext.TEXT[lang].items():
        im=np.array(Image.open(f'{base}/{lang}/{tex}.png')); a=im[:,:,3]
        for i,(txt,x0,x1) in enumerate(rows):
            sp=atlas.split(a,14*i,14*i+14,x0,x1,len(txt))
            if not sp: continue
            words=langtext.WORDS.get(txt,txt).split(' '); k=0
            for w in words:
                for j in range(len(w)-1):
                    gaps[(w[j],w[j+1])].append(sp[k+j+1][0]-sp[k+j][1])
                k+=len(w)
    return gaps
if __name__=='__main__':
    import sys
    g=pair_gaps(sys.argv[1] if len(sys.argv)>1 else 'en', '/home/claude/menu/L')
    allv=[x for v in g.values() for x in v]
    print('median gap',np.median(allv), collections.Counter(allv).most_common(8))
    for p in ['LA','AY','RA','GA','AM','ME','PL','IS','SP','ES','ST','TS','UL','LT','FA','AU','2D','DI','EF','OR','TO','RE']:
        print(p, g.get(tuple(p)))
