# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
#
# hosted-paint-150.py FRAME.ppm: counts the light-grey, black and magenta pixels of a grim frame (see hosted-paint-150.sh)
import sys
d=open(sys.argv[1],'rb').read(); h=d.split(b'\n',3); w,hh=map(int,h[1].split()); px=h[3]
ed=bl=mg=0
for i in range(0,len(px),3):
    r,g,b=px[i],px[i+1],px[i+2]
    if r==g==b and 240<=r<=252: ed+=1
    elif r==g==b==0: bl+=1
    elif r>=235 and g<=25 and b>=235: mg+=1
print('%dx%d editor-grey %d black %d magenta %d'%(w,hh,ed,bl,mg))
