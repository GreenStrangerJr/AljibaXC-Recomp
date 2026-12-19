from PIL import Image
import numpy as np, json, sys
def rows_of(a):
    r=(a>24).any(1); spans=[];y=0
    while y<len(r):
        if r[y]:
            s=y
            while y<len(r) and r[y]: y+=1
            spans.append((s,y))
        y+=1
    return spans
def cols(a,y0,y1,x0,x1):
    c=(a[y0:y1,x0:x1]>24).any(0); out=[];x=0
    while x<len(c):
        if c[x]:
            s=x
            while x<len(c) and c[x]: x+=1
            out.append((x0+s,x0+x))
        x+=1
    return out
