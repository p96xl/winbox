"""Drags the inner.c window and reads one screen row at a time: how far is the bar from its place?
usage: inner_shift.py LABEL"""
import ctypes as C, subprocess, sys, time
X=C.CDLL("libX11.so.6"); X.XOpenDisplay.restype=X.XGetImage.restype=C.c_void_p; X.XDefaultRootWindow.restype=C.c_ulong
d=C.c_void_p(X.XOpenDisplay(None)); root=C.c_ulong(X.XDefaultRootWindow(d))
class Im(C.Structure): _fields_=[("w",C.c_int),("h",C.c_int),("xo",C.c_int),("fmt",C.c_int),("data",C.POINTER(C.c_ubyte))]
o=subprocess.run(["wmctrl","-lG"],capture_output=True,text=True).stdout
l=[x.split() for x in o.splitlines() if "inner-main" in x]
if not l: sys.exit(sys.argv[1]+": no window")
wid,x0,y0=l[0][0],int(l[0][2]),int(l[0][3])
sw=X.XDisplayWidth(d,0); row=y0+150
drag=subprocess.Popen([sys.executable,__file__.replace("inner_shift","follow_lag"),wid,wid,"drag"],stdout=subprocess.DEVNULL)
n=bad=black=0; worst=0; off={}
while drag.poll() is None:
    p=X.XGetImage(d,root,0,row,sw,1,C.c_ulong(0xffffffff),2); im=C.cast(p,C.POINTER(Im)).contents
    b=C.string_at(im.data,sw*4); X.XDestroyImage(C.c_void_p(p))
    red=b.find(b"\0\0\xff\xff"*12) if b"\0\0\xff\xff"*12 in b else b.find(b"\0\0\xff\0"*12)
    if red<0: continue
    while red%4: red+=1
    bar=-1
    for i in range(red,min(red+4*800,len(b)-12),4):
        if b[i:i+3]==b"\xff\xff\xff" and b[i+8:i+11]==b"\xff\xff\xff": bar=i; break
    n+=1
    if bar<0: black+=1; continue
    s=(bar-red)//4; off[s]=off.get(s,0)+1
home=max(off,key=off.get) if off else 0
bad=sum(v for k,v in off.items() if abs(k-home)>1); worst=max((abs(k-home) for k in off),default=0)
print(f"{sys.argv[1]:26} samples {n}, bar at {home}, shifted in {bad}, worst {worst} px, bar missing in {black}")
