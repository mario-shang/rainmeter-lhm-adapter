import struct, sys, os

def u32(b,o): return struct.unpack_from("<I", b, o)[0]
def u64(b,o): return struct.unpack_from("<Q", b, o)[0]

def parse_module_name(data, name_rva):
    nlen = u32(data, name_rva)
    raw = data[name_rva+4 : name_rva+4+nlen]
    return raw.decode("utf-16-le", "replace")

def parse_dump(path):
    with open(path,"rb") as f: data = f.read()
    if data[0:4] != b"MDMP":
        return {"err":"not minidump"}
    num_streams = u32(data,8); dir_rva = u32(data,12)
    streams = {}
    off = dir_rva
    for i in range(num_streams):
        st = u32(data,off); dsize=u32(data,off+4); drva=u32(data,off+8)
        streams[st]=(dsize,drva); off+=12
    res = {}
    # Exception stream (6)
    if 6 in streams:
        _,er = streams[6]
        res["tid"]=u32(data,er)
        res["code"]=u32(data,er+8)
        res["flags"]=u32(data,er+12)
        res["exc_addr"]=u64(data,er+24)
        res["nparam"]=u32(data,er+32)
        res["info0"]=u64(data,er+40)   # 0=read 1=write 2=exec
        res["info1"]=u64(data,er+48)   # target address
    # Module list (4)
    mods=[]
    if 4 in streams:
        _,mr=streams[4]; nm=u32(data,mr); mo=mr+4
        for i in range(nm):
            base=u64(data,mo); size=u32(data,mo+8); name_rva=u32(data,mo+20)
            mods.append((base,size,parse_module_name(data,name_rva))); mo+=108
    res["mods"]=mods
    # map addr -> module
    def map_addr(a):
        for base,size,name in mods:
            if base<=a<base+size:
                return (name,a-base)
        return ("?",a)
    if "exc_addr" in res:
        res["exc_mod"]=map_addr(res["exc_addr"])
    if "info1" in res:
        res["info1_mod"]=map_addr(res["info1"])
    # Thread list (3) -> find exception thread stack
    stack_hits=[]
    if 3 in streams and "tid" in res:
        _,tr=streams[3]; nt=u32(data,tr); to=tr+4
        for i in range(nt):
            tid=u32(data,to)
            sdsize=u32(data,to+32); srva=u32(data,to+36)
            if tid==res["tid"] and sdsize>0 and srva>0:
                sbytes=data[srva:srva+sdsize]
                seen=[]
                for p in range(0, len(sbytes)-7, 8):
                    v=u64(sbytes,p)
                    for base,size,name in mods:
                        if base<=v<base+size:
                            tup=(name,v-base)
                            if not seen or seen[-1]!=tup: seen.append(tup)
                            break
                stack_hits=seen
                break
            to+=48
    res["stack"]=stack_hits
    return res

def near_export(dllpath, rva):
    try:
        with open(dllpath,"rb") as f: pe=f.read()
    except Exception as e:
        return f"(pe-read-fail: {e})"
    e_lf=u32(pe,0x3c); pe_off=e_lf
    if pe[pe_off:pe_off+4]!=b"PE\x00\x00": return "(no PE sig)"
    nsec=u16(pe,pe_off+6); opt_size=u16(pe,pe_off+20)
    opt=pe_off+24; magic=u16(pe,opt)
    if magic==0x20b: dd0=opt+112   # PE32+
    else: dd0=opt+96              # PE32
    exp_rva=u32(pe,dd0); exp_size=u32(pe,dd0+4)
    if exp_rva==0: return "(no exports)"
    # sections to map rva->file
    sec_off=opt+opt_size
    secs=[]
    for i in range(nsec):
        s=sec_off+i*40
        va=u32(pe,s+12); vsz=u32(pe,s+8); praw=u32(pe,s+20); rsz=u32(pe,s+16)
        secs.append((va,vsz,praw,rsz))
    def r2f(r):
        for va,vsz,praw,rsz in secs:
            if va<=r<va+max(vsz,rsz): return r-va+praw
        return None
    eo=r2f(exp_rva)
    if eo is None: return "(exp-rva-no-section)"
    nf=u32(pe,eo+20); nn=u32(pe,eo+24)
    af=u32(pe,eo+28); an=u32(pe,eo+32); ao=u32(pe,eo+36)
    af_o=r2f(af); an_o=r2f(an); ao_o=r2f(ao)
    if None in (af_o,an_o,ao_o): return "(exp-table-no-section)"
    funcs=[]
    for i in range(nn):
        nrva=u32(pe,an_o+i*4); ordv=u16(pe,ao_o+i*2); frva=u32(pe,af_o+ordv*4)
        no=r2f(nrva)
        nm="?"
        if no is not None:
            end=pe.index(b"\x00",no); nm=pe[no:end].decode("ascii","replace")
        funcs.append((frva,nm))
    funcs.sort()
    best="(none)"
    for frva,nm in funcs:
        if frva<=rva: best=f"{nm}+0x{rva-frva:x}"
        else: break
    return best

def u16(b,o): return struct.unpack_from("<H", b, o)[0]

def main():
    cd=os.path.join(os.environ.get("LOCALAPPDATA",""),"CrashDumps")
    args=sys.argv[1:]
    if not args:
        import glob
        args=sorted(glob.glob(os.path.join(cd,"Rainmeter.exe.*.dmp")), key=os.path.getmtime)
    kind={0:"read",1:"WRITE",2:"exec"}
    print("="*78)
    for p in args:
        r=parse_dump(p)
        if "err" in r: print(f"{os.path.basename(p)}: {r['err']}"); continue
        print(f"{os.path.basename(p)}  (size={os.path.getsize(p)})")
        if "code" in r:
            addr=r.get("exc_addr",0)
            mn,mo=r.get("exc_mod",("?",0))
            extra=""
            low=os.path.basename(mn).lower()
            if low in ("kernel32.dll","ntdll.dll","kernelbase.dll","msvcrt.dll"):
                syspath=os.path.join(os.environ.get("SystemRoot",r"C:\Windows"),"System32",mn)
                extra=" -> "+near_export(syspath,mo)
            tgt=r.get("info1",0); tk=r.get("info0",-1)
            tmod,toff=r.get("info1_mod",("?",0))
            textra=""
            if os.path.basename(tmod).lower() in ("kernel32.dll","ntdll.dll","kernelbase.dll","msvcrt.dll"):
                syspath=os.path.join(os.environ.get("SystemRoot",r"C:\Windows"),"System32",tmod)
                textra=" -> "+near_export(syspath,toff)
            print(f"  code=0x{r['code']:08X}  {kind.get(tk,'?')}(tk={tk})  target=0x{tgt:X} ({tmod}+0x{toff:X}{textra})")
            print(f"  exc_addr=0x{addr:X} = {mn}+0x{mo:X}{extra}  tid={r.get('tid')}  nparam={r.get('nparam')}")
        # stack summary: distinct modules in order of appearance (recent first)
        seen_mods=[]
        for nm,off in r.get("stack",[]):
            if not seen_mods or seen_mods[-1]!=nm: seen_mods.append(nm)
        print(f"  stack modules (recent->older): {' > '.join(seen_mods[:18])}")
        print(f"  stack ret-addr frames (first 16):")
        for nm,off in r.get("stack",[])[:16]:
            ex=""
            if os.path.basename(nm).lower() in ("kernel32.dll","ntdll.dll","kernelbase.dll"):
                syspath=os.path.join(os.environ.get("SystemRoot",r"C:\Windows"),"System32",nm)
                ex=" -> "+near_export(syspath,off)
            print(f"     {nm}+0x{off:X}{ex}")
        print("-"*78)

if __name__=="__main__":
    main()