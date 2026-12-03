import sys,struct,os
def crc16(b):
    c=0
    for x in b:
        c^=x
        for _ in range(8): c=(c>>1)^0xA001 if c&1 else c>>1
    return c
class BR:
    def __init__(s,d): s.d=d;s.p=0
    def bits(s,n):
        v=0
        for _ in range(n):
            byte=s.d[s.p>>3] if (s.p>>3)<len(s.d) else 0
            v=(v<<1)|((byte>>(7-(s.p&7)))&1); s.p+=1
        return v
def mk(lens):
    t={};code=0
    for L in range(1,17):
        for sym,l in enumerate(lens):
            if l==L: t[(L,code)]=sym;code+=1
        code<<=1
    return t
def dec(br,t,single):
    if single is not None: return single
    c=0;L=0
    while True:
        c=(c<<1)|br.bits(1);L+=1
        if (L,c) in t: return t[(L,c)]
        if L>16: raise ValueError('bad code')
def read_pt(br,nn,nbit,sp):
    n=br.bits(nbit)
    if n==0: return None,br.bits(nbit)
    lens=[0]*nn;i=0
    while i<n:
        c=br.bits(3)
        if c==7:
            while br.bits(1): c+=1
        lens[i]=c;i+=1
        if i==sp:
            k=br.bits(2)
            for _ in range(k): lens[i]=0;i+=1
    return mk(lens),None
def read_c(br,pt,pts):
    n=br.bits(9)
    if n==0: return None,br.bits(9)
    lens=[0]*510;i=0
    while i<n:
        c=dec(br,pt,pts)
        if c<=2:
            k=1 if c==0 else (br.bits(4)+3 if c==1 else br.bits(9)+20)
            i+=k
        else: lens[i]=c-2;i+=1
    return mk(lens),None
def lh5(data,size):
    br=BR(data);out=bytearray()
    while len(out)<size:
        bs=br.bits(16)
        pt,pts=read_pt(br,19,5,3)
        ct,cts=read_c(br,pt,pts)
        pp,pps=read_pt(br,14,4,-1)
        for _ in range(bs):
            c=dec(br,ct,cts)
            if c<256: out.append(c)
            else:
                ln=c-253
                j=dec(br,pp,pps)
                if j: j=(1<<(j-1))+br.bits(j-1)
                st=len(out)-j-1
                for k in range(ln): out.append(out[st+k])
            if len(out)>=size: break
    return bytes(out[:size])
d=open(sys.argv[1],'rb').read();od=sys.argv[2];p=0
while p<len(d) and d[p]:
    hs=d[p];m=d[p+2:p+7].decode();cs,us=struct.unpack('<II',d[p+7:p+15])
    nl=d[p+21];name=d[p+22:p+22+nl].decode('latin1');crc=struct.unpack('<H',d[p+22+nl:p+24+nl])[0]
    hdr=hs+2
    while True:
        n=struct.unpack('<H',d[p+hdr-2:p+hdr])[0]
        if not n:break
        cs-=n;hdr+=n
    raw=d[p+hdr:p+hdr+cs]
    out=lh5(raw,us) if m=='-lh5-' else raw
    ok=crc16(out)==crc
    fn=os.path.join(od,name)
    while os.path.exists(fn): fn+='_drawer'
    open(fn,'wb').write(out)
    print(f'{name:22}{us:8}  crc {"OK" if ok else "BAD"}')
    p+=hdr+cs
