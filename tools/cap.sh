#!/bin/sh
# usage: cap.sh <remote-name> <local-png>
set -e
ssh bb10wireless "/accounts/1000/shared/misc/bb10-wpe/bb10-display-on on >/dev/null 2>&1; /accounts/1000/shared/misc/bb10-wpe/bb10-screenshot /accounts/1000/shared/documents/$1.ppm" >/dev/null
cd /Users/alex/Documents/app-world/weather-app/screenshots
scp -q bb10wireless:/accounts/1000/shared/documents/$1.ppm .
python3 - "$1.ppm" "$2" <<'PY'
import zlib, struct, sys
src,dst=sys.argv[1],sys.argv[2]
data=open(src,'rb').read(); parts=data.split(b'\n',3); w,h=map(int,parts[1].split()); pix=parts[3]
raw=b''.join(b'\x00'+pix[y*w*3:(y+1)*w*3] for y in range(h))
def chunk(t,d): return struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d)&0xffffffff)
png=b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',w,h,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(raw,9))+chunk(b'IEND',b'')
open(dst,'wb').write(png)
PY
