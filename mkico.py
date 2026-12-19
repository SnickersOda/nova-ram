import struct, zlib
def render(N):
    SS=3; px=bytearray(N*N*4)
    def rr(x,y,x0,y0,x1,y1,r):
        cx=min(max(x,x0+r),x1-r); cy=min(max(y,y0+r),y1-r)
        return (x-cx)**2+(y-cy)**2<=r*r and x0<=x<=x1 and y0<=y<=y1
    for j in range(N):
        for i in range(N):
            acc=[0,0,0,0]
            for sj in range(SS):
                for si in range(SS):
                    x=(i+(si+.5)/SS)/N; y=(j+(sj+.5)/SS)/N
                    c=None
                    if rr(x,y,.04,.04,.96,.96,.24):
                        c=(0xE8,0x83,0x3A)
                        # three white bars (ram level glyph)
                        for bx,top in ((.24,.52),(.43,.34),(.62,.22)):
                            if rr(x,y,bx,top,bx+.14,.78,.05): c=(0x0C,0x0C,0x0D)
                    if c: acc[0]+=c[0];acc[1]+=c[1];acc[2]+=c[2];acc[3]+=1
            n=SS*SS; k=(j*N+i)*4
            if acc[3]:
                px[k]=acc[0]//acc[3];px[k+1]=acc[1]//acc[3];px[k+2]=acc[2]//acc[3];px[k+3]=255*acc[3]//n
    raw=b''.join(b'\x00'+bytes(px[j*N*4:(j+1)*N*4]) for j in range(N))
    def ch(t,d): 
        c=struct.pack('>I',len(d))+t+d; return c+struct.pack('>I',zlib.crc32(t+d)&0xffffffff)
    return b'\x89PNG\r\n\x1a\n'+ch(b'IHDR',struct.pack('>IIBBBBB',N,N,8,6,0,0,0))+ch(b'IDAT',zlib.compress(raw,9))+ch(b'IEND',b'')
sizes=[16,24,32,48,64,256]; imgs=[render(s) for s in sizes]
out=struct.pack('<HHH',0,1,len(sizes)); off=6+16*len(sizes)
for s,d in zip(sizes,imgs):
    out+=struct.pack('<BBBBHHII',s%256,s%256,0,0,1,32,len(d),off); off+=len(d)
open('nova.ico','wb').write(out+b''.join(imgs))
