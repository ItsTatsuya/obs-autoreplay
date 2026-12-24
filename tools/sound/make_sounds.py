"""Makes the save sounds in plugin/data/sounds (needs numpy). Usage: python make_sounds.py [out_dir]"""
import os,sys,wave
import numpy as np
OUT=sys.argv[1] if len(sys.argv)>1 else os.path.join(os.path.dirname(os.path.abspath(__file__)),"../../plugin/data/sounds")
R=44100; rng=np.random.default_rng(11)
T=lambda ms: np.arange(int(R*ms/1000))/R
def filt(y,lo=0,hi=20000,o=2):
    n=len(y)+4096; F=np.fft.rfft(y,n); f=np.fft.rfftfreq(n,1/R); H=1/np.sqrt(1+(f/hi)**(2*o))
    if lo: H=H/np.sqrt(1+(lo/np.maximum(f,1))**(2*o))
    return np.fft.irfft(F*H,n)[:len(y)]
def att(y,ms): n=max(2,int(R*ms/1000)); y=y.copy(); y[:n]*=.5-.5*np.cos(np.pi*np.arange(n)/n); return y
def bar(f,ms,d,bright=1.):  # struck wooden/metal bar: tuned 1:4:10 modes, high ones die fast, plus a felt mallet
    t=T(ms)*1000; y=0
    for r,g,k in((1,1,1),(2,.05,.6),(3.98,.20*bright,.22),(9.9,.06*bright,.07)):
        if f*r<15000: y=y+g*np.exp(-t/(d*k))*np.sin(2*np.pi*f*r*T(ms))
    return att(y,1.2)+.10*bright*filt(att(rng.standard_normal(len(t))*np.exp(-t/5),.5),300,2600)
def ep(f,ms,d,idx=1.3):  # electric piano: FM whose brightness fades, two slightly detuned layers
    t=T(ms); m=t*1000; o=0
    for c in(-1.5,1.5):
        g=f*2**(c/1200); I=idx*np.exp(-m/(d*.35)); o=o+np.exp(-m/d)*np.sin(2*np.pi*g*t+I*np.sin(2*np.pi*g*t))+.05*np.exp(-m/18)*np.sin(2*np.pi*g*7*t)
    return att(o/2,2.5)
def air(ms,lo,hi,pk): t=np.linspace(0,1,int(R*ms/1000)); return filt(rng.standard_normal(len(t)),lo,hi)*np.where(t<pk,(t/pk)**2,((1-t)/(1-pk))**2.5)
def tick(hi=5000,d=3.): t=T(40)*1000; return filt(att(rng.standard_normal(len(t))*np.exp(-t/d),.3),900,hi)
def thud(f0,f1,ms,d): t=T(ms); f=f1+(f0-f1)*np.exp(-t*1000/14); return att(np.sin(2*np.pi*np.cumsum(f)/R)*np.exp(-t*1000/d),2)
def mix(ms,*p,wet=.16,room=130):
    n=int(R*ms/1000); o=np.zeros((2,n))
    for at,g,pan,y in p:
        i=int(R*at/1000); m=min(len(y),n-i)
        for c,q in((0,np.sqrt(.5-.5*pan)),(1,np.sqrt(.5+.5*pan))): o[c,i:i+m]+=g*q*y[:m]
    t=np.arange(int(R*room*4/1000)); N=n+len(t); out=[]
    for c in(0,1):  # smooth, dark, decorrelated room with a short gap before it
        ir=filt(rng.standard_normal(len(t))*np.exp(-t/R*1000/room*1.6),250,3800,1); ir[:int(R*.009)]=0; ir=ir/np.sqrt((ir**2).sum())
        out.append(o[c]+wet*np.fft.irfft(np.fft.rfft(o.mean(0)*1.4,N)*np.fft.rfft(ir,N),N)[:n])
    y=np.array(out); f=int(n*.3); y[:,-f:]*=.5+.5*np.cos(np.pi*np.arange(f)/f); return y
D5,E5,G5,A5,B5,D6,E6=587.33,659.26,783.99,880,987.77,1174.66,1318.5
sw=mix(420,(0,1,0,bar(A5,400,120)),(0,.5,0,ep(D5,400,130)),wet=.5)[:,:int(R*.17)][:,::-1]*np.linspace(0,1,int(R*.17))**1.6
rw=mix(780,(150,.8,-.15,bar(D5,600,130)),(150,.75,.15,bar(A5,600,130)),(150,.3,0,tick()),wet=.2); rw[:,:sw.shape[1]]+=.55*sw
def tape():
    t=T(620); b=mix(620,(0,.6,-.2,ep(D5,600,240)),(0,.5,.2,ep(A5,600,240)),(0,.25,0,ep(D5/2,600,200)),wet=.15)
    u=t*1000; pos=np.cumsum(np.where(u<130,1,np.maximum(.35,1-(u-130)/420)))
    return np.array([np.interp(pos,np.arange(b.shape[1]),c) for c in b])*np.exp(-np.maximum(0,u-250)/110)
S=[
("captured","Captured","A light shutter tick that opens into two warm notes going up.",mix(760,(0,.55,0,tick(5500)),(28,.35,0,tick(3500,5)),(34,.8,-.2,bar(D5,650,120)),(118,1,.2,bar(A5,620,150)))),
("pulled_back","Pulled back","A short backwards swell that lands on a clean note, like time rewinding.",rw),
("tape_stop","Tape stop","A soft chord that bends down as it fades, like a tape slowing to a halt.",tape()),
("rec_light","Rec light","Two round, muted beeps. The camcorder idea without the harshness.",mix(560,(0,.8,-.08,ep(B5,110,60,.5)),(105,1,.08,ep(B5,420,95,.5)),(0,.18,0,thud(240,150,80,20)),wet=.14)),
("locked_in","Locked in","A low tap and a tiny bright tick together. You feel it more than hear it.",mix(360,(0,1,0,thud(260,118,300,48)),(0,.5,0,tick(6500,2.2)),(4,.28,0,bar(E5,300,45,.6)),wet=.1,room=70)),
("soft_stop","Soft stop","Two electric piano notes stepping down, calm and final.",mix(820,(0,.75,-.2,ep(A5,420,130)),(105,.95,.2,ep(E5,700,190)))),
("three_frames","Three frames","Three very quick light notes, like frames ticking past.",mix(700,(0,.6,-.35,bar(D5,400,60)),(52,.7,0,bar(G5,400,70)),(104,1,.35,bar(D6,560,120,.7)))),
("lens","Lens","A breath of air sliding into one glassy note, like a lens closing.",mix(760,(0,.42,-.2,air(150,900,5200,.55)),(58,1,.05,bar(E6/2*1.5,680,140,.8)),(58,.35,.1,ep(E5,640,150)),wet=.22)),
]
for k,n,d,y in S:
    m=y.mean(0); F=np.fft.rfft(m); f=np.fft.rfftfreq(len(m),1/R); z=np.fft.irfft(F/(1+(300/np.maximum(f,1))**2),len(m))**2; w=int(R*.06)
    y=y*(.11/np.sqrt(np.convolve(z,np.ones(w)/w).max())); pk=abs(y).max(); y=np.tanh(y*1.0) if pk<1 else np.tanh(y/pk*1.1)
    c=(np.abs(F)**2*f).sum()/(np.abs(F)**2).sum()
    print(f'{k:13s} peak {pk:.2f}  {y.shape[1]/R*1000:.0f} ms  centre {c:.0f} Hz  end {abs(y[:,-50:]).max():.5f}')
    v=wave.open(os.path.join(OUT,k+'.wav'),'wb'); v.setnchannels(2); v.setsampwidth(2); v.setframerate(R); v.writeframes((y.T*32767).astype('<i2').tobytes()); v.close()
