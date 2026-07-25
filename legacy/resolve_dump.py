import struct, os, sys

def u32(b,o): return struct.unpack_from("<I", b, o)[0]
def u16(b,o): return struct.unpack_from("<H", b, o)[0]
def u64(b,o): return struct.unpack_from("<Q", b, o)[0]

_EXP={}
def exports(dllpath):
    if dllpath in _EXP: return _EXP[dllpath]
    funcs=[]
    try:
        pe=open(dllpath,"rb").read()
        e=u32(pe,0x3c)
        if pe[e:e+4]!=b"PE\x00\x00": _EXP[dllpath]=funcs; return funcs
        nsec=u16(pe,e+6); opt_size=u16(pe,e+20); opt=e+24
        dd0=opt+(112 if u16(pe,opt)==0x20b else 96)
        exp_rva=u32(pe,dd0)
        if exp_rva:
            sec=e+24+opt_size; secs=[]
            for i in range(nsec):
                s=sec+i*40; secs.append((u32(pe,s+12),u32(pe,s+8),u32(pe,s+20),u32(pe,s+16)))
            def r2f(r):
                for va,vsz,praw,rsz in secs:
                    if va<=r<va+max(vsz,rsz): return r-va+praw
                return None
            eo=r2f(exp_rva)
            if eo:
                nn=u32(pe,eo+24); an=u32(pe,eo+32); ao=u32(pe,eo+36)
                af_o=r2f(u32(pe,eo+28)); an_o=r2f(an); ao_o=r2f(ao)
                if None not in (af_o,an_o,ao_o):
                    for i in range(nn):
                        nrva=u32(pe,an_o+i*4); ordv=u16(pe,ao_o+i*2); frva=u32(pe,af_o+ordv*4)
                        no=r2f(nrva); nm=pe[no:pe.index(b"\x00",no)].decode("ascii","replace") if no else "?"
                        funcs.append((frva,nm))
        funcs.sort()
    except Exception as ex:
        pass
    _EXP[dllpath]=funcs; return funcs

def nearest(dllpath,rva):
    fs=exports(dllpath)
    best="(?)"
    for frva,nm in fs:
        if frva<=rva: best="%s+0x%X"%(nm,rva-frva)
        else: break
    return best

def parse(path):
    data=open(path,"rb").read()
    ns=u32(data,8); dr=u32(data,12); streams={}; off=dr
    for i in range(ns):
        streams[u32(data,off)]=(u32(data,off+4),u32(data,off+8)); off+=12
    res={}
    if 6 in streams:
        _,er=streams[6]; res["tid"]=u32(data,er); res["code"]=u32(data,er+8)
        res["addr"]=u64(data,er+24); res["tk"]=u64(data,er+40); res["tgt"]=u64(data,er+48)
    mods=[]
    if 4 in streams:
        _,mr=streams[4]; nm=u32(data,mr); mo=mr+4
        for i in range(nm):
            base=u64(data,mo); size=u32(data,mo+8); nr=u32(data,mo+20)
            nlen=u32(data,nr); name=data[nr+4:nr+4+nlen].decode("utf-16-le","replace")
            mods.append((base,size,name)); mo+=108
    res["mods"]=mods
    def maddr(a):
        for base,size,name in mods:
            if base<=a<base+size: return (name,a-base)
        return ("?",a)
    res["em"]=maddr(res["addr"]) if "addr" in res else None
    if 3 in streams and "tid" in res:
        _,tr=streams[3]; nt=u32(data,tr); to=tr+4; seen=[]
        for i in range(nt):
            tid=u32(data,to)
            if tid==res["tid"]:
                sd=u32(data,to+32); sr=u32(data,to+36)
                if sd>0 and sr>0:
                    sb=data[sr:sr+sd]
                    for p in range(0,len(sb)-7,8):
                        v=u64(sb,p)
                        for base,size,name in mods:
                            if base<=v<base+size:
                                t=(name,v-base)
                                if not seen or seen[-1]!=t: seen.append(t)
                                break
                break
            to+=48
        res["stack"]=seen
    return res

p=sys.argv[1] if len(sys.argv)>1 else sorted([os.path.join(os.environ.get("LOCALAPPDATA",""),"CrashDumps",f) for f in os.listdir(os.path.join(os.environ.get("LOCALAPPDATA",""),"CrashDumps")) if f.startswith("Rainmeter.exe.")], key=os.path.getmtime)[-1]
r=parse(p)
print(os.path.basename(p), "(%d bytes)"%os.path.getsize(p))
if "code" in r:
    nm,off=r["em"]
    print("EXC code=0x%08X kind=%d target=0x%X"%(r["code"],r["tk"],r["tgt"]))
    print("    @ %s+0x%X  -> %s"%(nm,off,nearest(nm,off)))
print("STACK (recent->older, resolved):")
for nm,off in r.get("stack",[])[:40]:
    print("    %s+0x%X -> %s"%(os.path.basename(nm),off,nearest(nm,off)))