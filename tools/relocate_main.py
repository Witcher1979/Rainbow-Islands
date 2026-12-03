import sys,struct
m=bytearray(open(sys.argv[1],'rb').read())   # loaded at $d200
HDR=0x1c;BASE=0x1000
size=struct.unpack('>I',m[2:6])[0]+struct.unpack('>I',m[6:10])[0]
img=bytearray(m[HDR:HDR+size]);rt=HDR+size
a0=struct.unpack('>I',m[rt:rt+4])[0];p=rt+4;n=0
def add(o):
    global n
    v=struct.unpack('>I',img[o:o+4])[0];img[o:o+4]=struct.pack('>I',(v+BASE)&0xffffffff);n+=1
add(a0)
while True:
    d=m[p];p+=1
    if d==0:break
    if d==1:a0+=0xfe;continue
    a0+=d;add(a0)
# replicate the header fields the relocator at $E3A0 writes into the image before the move
text=struct.unpack('>I',m[2:6])[0];data=struct.unpack('>I',m[6:10])[0];bss=struct.unpack('>I',m[14:18])[0]
img[26:28]=b'\0\0'                                   # clr.w (26,a5)
img[4:6]=struct.pack('>H',0x2c00)                     # (4,a5) = VHPOSR at boot (random seed; fixed here)
img[10:14]=struct.pack('>I',BASE+text+data)           # (10,a5) end of text+data
img[14:18]=struct.pack('>I',bss)                      # (14,a5) bss size
img[18:22]=struct.pack('>I',BASE+text+data+bss)       # (18,a5) first free address
open(sys.argv[2],'wb').write(img)
print('image %d bytes at $%x, %d relocations, reloc table %d bytes, trailing after table %d bytes'%(len(img),BASE,n,p-rt,len(m)-p))
