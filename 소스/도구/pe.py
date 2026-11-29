# 작은 PE 분석기 (pefile 없이)
import struct, sys, re
class PE:
    def __init__(s, path):
        s.path=path; s.d=open(path,'rb').read(); d=s.d
        e=struct.unpack_from('<I',d,0x3c)[0]; s.e=e
        assert d[e:e+4]==b'PE\0\0'
        s.mach,s.nsec,s.ts=struct.unpack_from('<HHI',d,e+4)
        s.optsz=struct.unpack_from('<H',d,e+20)[0]; s.ch=struct.unpack_from('<H',d,e+22)[0]
        o=e+24; s.magic=struct.unpack_from('<H',d,o)[0]; s.p64=s.magic==0x20b
        s.entry=struct.unpack_from('<I',d,o+16)[0]
        if s.p64:
            s.base=struct.unpack_from('<Q',d,o+24)[0]; s.imgsz=struct.unpack_from('<I',d,o+56)[0]; s.cks=struct.unpack_from('<I',d,o+64)[0]; dd=o+112
        else:
            s.base=struct.unpack_from('<I',d,o+28)[0]; s.imgsz=struct.unpack_from('<I',d,o+56)[0]; s.cks=struct.unpack_from('<I',d,o+64)[0]; dd=o+96
        s.dirs=[struct.unpack_from('<II',d,dd+8*i) for i in range(16)]
        so=o+s.optsz; s.secs=[]
        for i in range(s.nsec):
            n,vs,va,rs,ra=struct.unpack_from('<8sIIII',d,so+40*i); ch=struct.unpack_from('<I',d,so+40*i+36)[0]
            s.secs.append((n.rstrip(b'\0').decode('latin1'),va,vs,ra,rs,ch))
    def off(s,rva):
        for n,va,vs,ra,rs,ch in s.secs:
            if va<=rva<va+max(vs,rs): 
                return ra+rva-va if rva-va<rs else None
        return rva if rva<len(s.d) else None
    def cstr(s,rva):
        o=s.off(rva); 
        if o is None: return None
        e=s.d.index(b'\0',o); return s.d[o:e].decode('latin1')
    def exports(s):
        rva,sz=s.dirs[0]
        if not rva: return None,[]
        o=s.off(rva); 
        if o is None: return None,[]
        name_rva,base,nf,nn,af,an,ao=struct.unpack_from('<IIIIIII',s.d,o+12)
        name=s.cstr(name_rva); out=[]
        for i in range(nn):
            nr=struct.unpack_from('<I',s.d,s.off(an)+4*i)[0]; ordi=struct.unpack_from('<H',s.d,s.off(ao)+2*i)[0]
            fr=struct.unpack_from('<I',s.d,s.off(af)+4*ordi)[0]
            fwd = s.cstr(fr) if rva<=fr<rva+sz else None
            out.append((s.cstr(nr),fr,fwd))
        return name,out
    def imports(s):
        rva,sz=s.dirs[1]; res={}
        if not rva: return res
        o=s.off(rva)
        while True:
            oft,ts,fc,nm,ft=struct.unpack_from('<IIIII',s.d,o)
            if nm==0: break
            dll=s.cstr(nm); fns=[]
            t=oft or ft; to=s.off(t)
            while to is not None:
                v=struct.unpack_from('<Q' if s.p64 else '<I',s.d,to)[0]
                if v==0: break
                if v>>(63 if s.p64 else 31): fns.append('#%d'%(v&0xffff))
                else: fns.append(s.cstr((v&0x7fffffff)+2))
                to+=8 if s.p64 else 4
            res[dll]=fns; o+=20
        # delay imports
        rva,sz=s.dirs[13]
        if rva:
            o=s.off(rva)
            while o is not None:
                at,nm,hm,iat,int_,biat,uiat,ts=struct.unpack_from('<8I',s.d,o)
                if nm==0: break
                dll=s.cstr(nm); fns=[]; to=s.off(int_)
                while to is not None:
                    v=struct.unpack_from('<Q',s.d,to)[0]
                    if v==0: break
                    fns.append('#%d'%(v&0xffff) if v>>63 else s.cstr((v&0x7fffffff)+2)); to+=8
                res['(delay) '+dll]=fns; o+=32
        return res
    def pdb(s):
        rva,sz=s.dirs[6]
        if not rva: return None
        o=s.off(rva); out=[]
        for i in range(sz//28):
            ch,ts,ma,mi,typ,dsz,drva,dptr=struct.unpack_from('<IIHHIIII',s.d,o+28*i)
            if typ==2 and s.d[dptr:dptr+4]==b'RSDS':
                e=s.d.index(b'\0',dptr+24); out.append(s.d[dptr+24:e].decode('utf8','replace'))
        return out
    def verinfo(s):
        out={}
        for m in re.finditer(rb'((?:[A-Z][\x00][a-zA-Z][\x00]){1}(?:[a-zA-Z][\x00])+)\x00\x00', s.d):
            pass
        for key in ['CompanyName','FileDescription','FileVersion','InternalName','OriginalFilename','ProductName','ProductVersion','LegalCopyright']:
            k=key.encode('utf-16le')+b'\0\0'
            i=s.d.find(k)
            if i>=0:
                j=i+len(k)
                while j%4: j+=1
                e=s.d.find(b'\0\0',j)
                while e>=0 and (e-j)%2: e=s.d.find(b'\0\0',e+1)
                out[key]=s.d[j:e].decode('utf-16le','replace')
        return out
def strings(d,minlen=6):
    a=[m.group().decode() for m in re.finditer(rb'[\x20-\x7e]{%d,}'%minlen,d)]
    w=[m.group().decode('utf-16le') for m in re.finditer(rb'(?:[\x20-\x7e]\x00){%d,}'%minlen,d)]
    return a,w
if __name__=='__main__':
    import datetime
    for p in sys.argv[1:]:
        try: x=PE(p)
        except Exception as ex: print(p,'ERR',ex); continue
        print('=====',p.split('/')[-1],'size',len(x.d))
        print(' ts=%08x (%s) imgsz=%x 64=%s base=%x'%(x.ts,datetime.datetime.utcfromtimestamp(x.ts).strftime('%Y-%m-%d'),x.imgsz,x.p64,x.base))
        print(' pdb:',x.pdb()); vi=x.verinfo(); 
        if vi: print(' ver:',vi)
        n,ex=x.exports(); print(' export name:',n,'count',len(ex))
        for nm,fr,fw in ex[:60]: print('   ',nm, ('-> '+fw) if fw else '')
        for dll,fns in x.imports().items():
            print('  imp',dll,len(fns),':',', '.join(fns[:25])+(' ...' if len(fns)>25 else ''))
