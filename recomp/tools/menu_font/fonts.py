import atlas, langtext, numpy as np, os, shutil
atlas.TEXT.update(langtext.TEXT)
atlas.TEXT['m4']={'menu04':[('ABCDEFGHIJKLMNOPQR',0,256),("STUVWXYZ!&'?.-",0,256),('0123456789',0,256)]}
os.makedirs('L/m4',exist_ok=True); shutil.copy('L/en/menu04.png','L/m4/menu04.png')
G={l:atlas.build(l)[0] for l in ['en','fr','ge','it','sp','m4']}
def weight(gl):
    v=[img[:,:,3].astype(float).sum()/255/(w*12) for ch in 'AENORST' for img,off,w in gl.get(ch,[])]
    return float(np.mean(v))
W={l:weight(g) for l,g in G.items()}
def font(lang):
    gl=dict(G[lang]); src={k:lang for k in gl}
    for ch in set(k for g in G.values() for k in g):
        if ch in gl: continue
        cands=[l for l in ['en','fr','ge','it','sp'] if ch in G[l]] or ['m4']
        best=min(cands,key=lambda l:abs(W[l]-W[lang])); gl[ch]=G[best][ch]; src[ch]=best
    for d in '0123456789?!': gl[d]=G['m4'][d]; src[d]='m4'
    return gl,src
