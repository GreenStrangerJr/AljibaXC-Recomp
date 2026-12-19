# The CONTROL METHOD screen's descriptions (opening.res key_c02, 256x128: the
# analog stick's in rows 0-63, the directional buttons' in 64-127), cut into
# letters so the third choice (ANALOG + BUTTONS) gets its own: the analog
# description with one line rewritten (EDIT) in the same language's letters.
# Used by gen_table.py (coordinates only).
import numpy as np, collections
from PIL import Image
LINES={   # (top, bottom) rows of each line and its text
 'en':[((9,23),'Use analog stick'),((24,36),'for character'),((39,54),'and menu options.'),
       ((75,87),'Use directional buttons'),((90,102),'for character'),((105,120),'and menu options.')],
 'fr':[((17,31),'Utiliser le pad analogique pour'),((33,47),'les persos et les options de menu.'),
       ((83,97),'Utiliser les touches directionnelles. pour'),((99,113),'les persos et les options de menu.')],
 'ge':[((16,30),'Analog-Pad zur Auswahl'),((30,45),'von Charakteren und Menüoptionen.'),
       ((82,96),'Richtungstasten zur Auswahl'),((96,111),'von Charakteren und Menüoptionen.')],
 'it':[((16,30),'Usa il pad analogico per'),((31,45),'opzioni caratteri e menu.'),
       ((82,96),'Usa tasti direzionali per opzioni'),((97,111),'per caratteri e menu.')],
 'sp':[((16,35),'Usa el pad analógico para los'),((35,50),'personajes y el menú.'),
       ((83,98),'Usa los botones direccionales'),((98,116),'para los personajes y el menú.')],
 'jp':[((9,22),'メニュー選択や、'),((23,37),'プレイヤーの操作に、'),((38,52),'アナログパッドを使用します。'),
       ((75,88),'メニュー選択や、'),((89,103),'プレイヤーの操作に、'),((105,118),'方向キーを使用します。')],
}
# The line of the analog description that changes, and its new text.
EDIT={'en':(0,'Use both control methods'),
      'fr':(0,'Utiliser le pad et les touches pour'),
      'ge':(0,'Pad und Richtungstasten zur Auswahl'),
      'it':(0,'Usa pad analogico e tasti per'),
      'sp':(0,'Usa pad y botones para los'),
      'jp':(2,'パッド、方向キーを使用します。')}
DESC=set('gjpqy,')
def bg_level(a): return collections.Counter(a[0:8].ravel().tolist()).most_common(1)[0][0]
def split(m, n):
    c=m.any(0); out=[]; x=0
    while x<len(c):
        if c[x]:
            s=x
            while x<len(c) and c[x]: x+=1
            out.append([s,x])
        x+=1
    return out
def cut(lang, base='L'):
    im=np.array(Image.open(f'{base}/{lang}/key_c02.png').convert('RGBA')); a=im[:,:,3].astype(int)
    ink=bg_level(a)+15
    gl=collections.defaultdict(list); gaps=[]; spaces=[]; lines=[]
    prev=-1
    for (y0,y1),txt in LINES[lang]:
        letters=[c for c in txt if c!=' ']
        while y0-1>prev and (a[y0-1]>ink).any(): y0-=1   # faint tops under the line's box
        prev=y1-1
        m=a[y0:y1]>ink
        if lang=='jp':
            # the letters touch: cut the line where the columns hold the least
            # ink, each letter about as wide as it should be (punctuation narrow)
            col=m.sum(0); cols=np.nonzero(col)[0]; x0,x1=int(cols[0]),int(cols[-1])+1
            n=len(letters); want=[5 if c in '、。' else 14 for c in letters]
            INF=float('inf'); best={(x0,0):0.0}; back={}
            for k in range(n):
                for (x,kk),v in list(best.items()):
                    if kk!=k: continue
                    for w in range(3,19):
                        e=x+w
                        if e>x1: break
                        if k==n-1 and e!=x1: continue
                        c=v+(0 if k==n-1 else 3*int(col[e-1] if e-1<len(col) else 0)+3*int(col[e] if e<len(col) else 0))+0.3*(w-want[k])**2
                        if c<best.get((e,k+1),INF): best[(e,k+1)]=c; back[(e,k+1)]=x
            if (x1,n) not in best: raise SystemExit(f'desccut: jp "{txt}" cannot be cut')
            sp=[]; x=x1
            for k in range(n,0,-1):
                px=back[(x,k)]; sp.append([px,x]); x=px
            sp.reverse()
            for q in sp:                                  # trim to the ink
                c=np.nonzero(col[q[0]:q[1]])[0]
                if len(c): q[1]=q[0]+int(c[-1])+1; q[0]=q[0]+int(c[0])
        else:
            sp=None
            for th in range(ink,256,6):
                s=split(a[y0:y1]>th,0)
                if len(s)==len(letters): sp=s; break
            if sp is None:
                raise SystemExit(f'desccut: {lang} "{txt}": {len(split(m,0))} pieces for {len(letters)} letters')
        bottoms=[]
        for (s,e),ch in zip(sp,letters):
            rows=np.nonzero(m[:,s:e].any(1))[0]
            if ch.isalpha() and ch not in DESC and lang!='jp': bottoms.append(y0+int(rows[-1]))
        base_y=collections.Counter(bottoms).most_common(1)[0][0] if bottoms else y1-1
        lines.append(dict(top=y0,bottom=y1,base=base_y))
        k=0
        for wi,w in enumerate(txt.split(' ')):
            for j,ch in enumerate(w):
                s,e=sp[k+j]
                l=s if k+j==0 else (sp[k+j-1][1]+s)//2
                r=e if k+j==len(sp)-1 else (e+sp[k+j+1][0])//2
                gl[ch].append(dict(x=l,y=y0,h=y1-y0,dy=y0-base_y,w=r-l,off=s-l,core=e-s))
                if j+1<len(w): gaps.append(sp[k+j+1][0]-e)
            k+=len(w)
            if k<len(sp) and wi+1<len(txt.split(' ')): spaces.append(sp[k][0]-sp[k-1][1])
    gap=int(np.median(gaps)) if gaps else 0
    space=int(np.median(spaces)) if spaces else 0
    return gl,gap,space,ink,lines
def med(v):
    ws=sorted(g['core'] for g in v); m=ws[len(ws)//2]
    return next(g for g in v if g['core']==m)
if __name__=='__main__':
    for l in LINES:
        gl,gap,space,ink,lines=cut(l,'/home/claude/menu/L')
        need=set(EDIT[l][1])-set(gl)-{' '}
        print(l,'gap',gap,'space',space,'ink',ink,'missing',need,[x['base'] for x in lines])
