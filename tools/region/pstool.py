# AljibaXC region analysis: PS.ELF disassembly helpers (capstone) used to find the
# Symphony functions by hand. Reads eu_disc/ and us_disc/ under the current folder.
import sys,struct; sys.path.insert(0,__import__('os').path.dirname(__import__('os').path.abspath(__file__)))
from psmap import load,funcs
from capstone import *
md=Cs(CS_ARCH_MIPS, CS_MODE_MIPS32+CS_MODE_LITTLE_ENDIAN); md.skipdata=True
E=load('eu_disc/files/PSP_GAME/USRDIR/res/ps/PS.ELF'); U=load('us_disc/files/PSP_GAME/USRDIR/res/ps/PS.ELF')
def ins(X):
    t0,tsz=X['secs']['.text']
    return list(md.disasm(bytes(X['data'][t0-X['va']:t0-X['va']+tsz]),t0))
def dis(X,lo,hi):
    for i in md.disasm(bytes(X['data'][lo-X['va']:hi-X['va']]),lo): print('  %x: %s %s'%(i.address,i.mnemonic,i.op_str))
def owner(F,a):
    for s,n in F:
        if s<=a<n: return s,n
