#!/usr/bin/env python3.11
"""The screening track for reforce-milk-screen: 40 s of synthetic 124 BPM dance music (kick, bass, hats, chords; a
break every 16 s), so screenings can be repeated anywhere.  make_track.py OUT.wav"""
import sys
import math, struct, wave, random
sr=44100; dur=40; bpm=124; beat=60/bpm
random.seed(3)
n=sr*dur; out=[0.0]*n
for i in range(n):
    t=i/sr; b=t/beat; ph=b%1
    kick = math.sin(2*math.pi*(50+120*math.exp(-ph*30))*ph*beat)*math.exp(-ph*8)*0.9
    bar=int(b//4)
    bassf=[55,55,65.4,49][bar%4]
    off=(b+0.5)%1
    bass = math.sin(2*math.pi*bassf*t)*math.exp(-off*4)*0.35
    hat = (random.random()*2-1)*math.exp(-((b*2)%1)*40)*0.25
    chord = sum(math.sin(2*math.pi*f*t) for f in (220*[1,1.26,1.5][k] for k in range(3)))*0.06*(0.5+0.5*math.sin(t*0.7))
    build = 1.0 if (t%16)<12 else 0.4
    out[i]=max(-1,min(1,(kick+bass+hat+chord)*build))
with wave.open(sys.argv[1],"wb") as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(sr)
    w.writeframes(b''.join(struct.pack('<h',int(x*32000)) for x in out))
