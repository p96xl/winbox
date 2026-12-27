"""Watches a repaint.c / present.c window and reports steps where the screen shows the wrong picture.
Captures only that window. usage: watch_repaint.py NAME (needs wmctrl)"""
import gi,subprocess,re,time,sys,os
gi.require_version('Gdk','3.0')
from gi.repository import Gdk
col=[(255,0,0),(0,255,0),(0,0,255),(255,255,0),(255,0,255),(0,255,255),(255,128,0),(128,0,255)]
root=Gdk.get_default_root_window(); seen={}; end=time.time()+45; tag=sys.argv[1]; started=0
last=None; since=0
while time.time()<end:
    o=subprocess.run(["wmctrl","-lG"],capture_output=True,text=True).stdout
    m=re.search(r"^\S+\s+\S+\s+(-?\d+)\s+(-?\d+)\s+(\d+)\s+(\d+).*repaint-(\d+)",o,re.M)
    if not m:
        if started: break
        time.sleep(.05); continue
    started=1; st=int(m[5])
    if st!=last: last,since=st,time.time()
    if time.time()-since>0.2 and st not in seen:
        pb=Gdk.pixbuf_get_from_window(root,int(m[1])//1,int(m[2])//1,int(m[3]),int(m[4]))
        px,rs,nc=pb.get_pixels(),pb.get_rowstride(),pb.get_n_channels()
        want={col[st%8],col[(st+4)%8],(255,255,255)}; stale=n=main=0
        # locate the coloured window area by scanning; count pixels with colours from other steps
        for y in range(0,pb.get_height(),4):
            for x in range(0,pb.get_width(),4):
                c=tuple(px[y*rs+x*nc:y*rs+x*nc+3])
                if c in col:
                    n+=1; stale+= c not in want
                    main+= c==col[st%8]
        seen[st]=(n,stale,main)
    time.sleep(.03)
bad={k:v for k,v in seen.items() if v[1] or v[2]<500}
print(tag,"steps",len(seen),"bad",len(bad),bad)
