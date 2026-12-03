import sys,math,random
random.seed(5)
lab=len(sys.argv)>2
S=[];a=S.append
a(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{"-300 -40 1600 640" if lab else "0 0 1000 560"}" width="{1600 if lab else 1000}" height="{640 if lab else 560}">')
if lab: a('<rect x="-300" y="-40" width="1600" height="640" fill="#fff"/>')
a('''<defs>
<linearGradient id="cuerpo" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#2f6f9e"/><stop offset=".38" stop-color="#5aa6cf"/><stop offset=".62" stop-color="#bfe3ef"/><stop offset="1" stop-color="#f4fbfd"/></linearGradient>
<linearGradient id="aleta" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="#f6b04a"/><stop offset="1" stop-color="#e0702a"/></linearGradient>
<linearGradient id="aletav" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#f6b04a"/><stop offset="1" stop-color="#e0702a"/></linearGradient>
<radialGradient id="ojo" cx=".4" cy=".35" r=".7"><stop offset="0" stop-color="#3a3a4a"/><stop offset="1" stop-color="#0d0d16"/></radialGradient>
<radialGradient id="sombra" cx=".5" cy=".5" r=".5"><stop offset="0" stop-color="#000" stop-opacity=".16"/><stop offset="1" stop-color="#000" stop-opacity="0"/></radialGradient>
</defs>''')
a('<ellipse cx="500" cy="520" rx="330" ry="16" fill="url(#sombra)"/>')
# contorno del cuerpo: función de semialtura
def _t(x): return min(max((x-120)/680,0),1)
def top(x):
    t=_t(x); return 285-(440*math.sqrt(t)*(1-t)**1.2+30*t*t)
def bot(x):
    t=_t(x); return 285+(360*t**0.6*(1-t)**1.3+30*t*t)
xs=[120+i*4 for i in range(171)]
body="M"+" L".join(f"{x},{top(x):.1f}" for x in xs)+" L"+" L".join(f"{x},{bot(x):.1f}" for x in reversed(xs))+" Z"
def fin(pts,rays,grad="aleta",op=1):
    d="M"+" ".join(f"{x:.0f},{y:.0f}" if i==0 else f"{x:.0f},{y:.0f}" for i,(x,y) in enumerate(pts))
    a(f'<path d="{pts_path(pts)}" fill="url(#{grad})" stroke="#b5521c" stroke-width="2.4" stroke-linejoin="round" opacity="{op}"/>')
    for (x1,y1,x2,y2) in rays: a(f'<line x1="{x1:.0f}" y1="{y1:.0f}" x2="{x2:.0f}" y2="{y2:.0f}" stroke="#b5521c" stroke-width="1.4" opacity=".55"/>')
def pts_path(p):
    s=f"M{p[0][0]:.0f},{p[0][1]:.0f} "
    for i in range(1,len(p)-1,2): s+=f"Q{p[i][0]:.0f},{p[i][1]:.0f} {p[i+1][0]:.0f},{p[i+1][1]:.0f} "
    return s+"Z"
anch={}
# aleta caudal
cxp=800
a('<path d="M785,258 C830,240 880,180 950,120 C935,190 915,240 900,285 C915,330 935,380 950,450 C880,390 830,330 785,312 Z" fill="url(#aleta)" stroke="#b5521c" stroke-width="2.4" stroke-linejoin="round"/>')
for (ex_,ey_) in ((935,145),(915,200),(898,250),(893,285),(898,320),(915,370),(935,425)):
    a(f'<path d="M795,285 Q{(795+ex_)/2+10:.0f},{(285+ey_)/2:.0f} {ex_},{ey_}" fill="none" stroke="#b5521c" stroke-width="1.3" opacity=".5"/>')
anch["caudal"]=(905,200)
# aleta dorsal (radios espinosos)
dx0,dx1=320,640
def fh(x): u=(x-dx0)/(dx1-dx0); return 95*(1-u)**0.6*min(1,u*6)+6
xs2=[dx0+i*(dx1-dx0)/60 for i in range(61)]
out=[(x,top(x)-fh(x)+(7*abs(math.sin((x-dx0)/(dx1-dx0)*math.pi*10)) if x<560 else 0)) for x in xs2]
a('<path d="M'+f"{dx0},{top(dx0)+6:.0f} L"+" L".join(f"{x:.0f},{y:.0f}" for x,y in out)+f" L{dx1+20},{top(dx1+20)+6:.0f} Z"+'" fill="url(#aletav)" stroke="#b5521c" stroke-width="2.4" stroke-linejoin="round"/>')
for i in range(1,11):
    x=dx0+i*(dx1-dx0)/11; a(f'<line x1="{x+6:.0f}" y1="{top(x+6)+4:.0f}" x2="{x:.0f}" y2="{top(x)-fh(x)+4:.0f}" stroke="#b5521c" stroke-width="1.5" opacity=".55"/>')
anch["dorsal"]=(450,top(450)-40)
# aleta anal
def finv(x0,x1,h,lean):
    pts=[(x0+(x1-x0)*u+lean*h*math.sin(math.pi*u)**0.5*0.5, bot(x0+(x1-x0)*u)+h*math.sin(math.pi*u)**0.8) for u in [i/30 for i in range(31)]]
    a('<path d="M'+f"{x0},{bot(x0)-6:.0f} L"+" L".join(f"{x:.0f},{y:.0f}" for x,y in pts)+f" L{x1},{bot(x1)-6:.0f} Z"+'" fill="url(#aletav)" stroke="#b5521c" stroke-width="2.4" stroke-linejoin="round"/>')
    for i in range(3,28,4):
        x,y=pts[i]; bx=x0+(x1-x0)*i/30
        a(f'<line x1="{bx:.0f}" y1="{bot(bx):.0f}" x2="{x:.0f}" y2="{y-4:.0f}" stroke="#b5521c" stroke-width="1.3" opacity=".5"/>')
    return pts[15]
p=finv(590,720,70,1); anch["anal"]=(p[0]-5,p[1]-25)
p=finv(380,470,80,0.8); anch["pelvica"]=(p[0],p[1]-25)
# cuerpo
a(f'<path d="{body}" fill="url(#cuerpo)" stroke="#1f4e72" stroke-width="3" stroke-linejoin="round"/>')
# escamas: arcos dentro del cuerpo
sc=[]
for r_ in range(-8,9):
    for c in range(0,40):
        x=300+c*13+(6 if r_%2 else 0); y=280+r_*13
        if x<775 and top(x)+10<y<bot(x)-10 and x>300+abs(r_)*2:
            sc.append(f'M{x},{y-7} A8,8 0 0 1 {x},{y+7}')
a(f'<path d="{" ".join(sc)}" fill="none" stroke="#1f4e72" stroke-width="1.1" opacity=".25"/>')
# línea lateral
ll=[(x,top(x)+(bot(x)-top(x))*0.3) for x in range(300,790,10)]
a('<path d="M'+" L".join(f"{x},{y:.0f}" for x,y in ll)+'" fill="none" stroke="#1f4e72" stroke-width="2.2" stroke-dasharray="2 5" stroke-linecap="round" opacity=".8"/>')
anch["lateral"]=(560,top(560)+(bot(560)-top(560))*0.33)
# opérculo
a(f'<path d="M300,{top(300)+12:.0f} C335,240 340,330 305,{bot(300)-10:.0f}" fill="none" stroke="#1f4e72" stroke-width="3" stroke-linecap="round"/>')
a(f'<path d="M285,{top(285)+20:.0f} C312,250 316,320 288,{bot(285)-16:.0f}" fill="none" stroke="#1f4e72" stroke-width="1.6" opacity=".5" stroke-linecap="round"/>')
anch["operculo"]=(328,280)
# aleta pectoral
a('<path d="M335,300 C380,285 430,300 470,330 C430,345 385,345 335,320 Z" fill="url(#aleta)" stroke="#b5521c" stroke-width="2.2" opacity=".95"/>')
for i in range(5): a(f'<line x1="338" y1="{305+i*3}" x2="{462-i*8}" y2="{322+i*6}" stroke="#b5521c" stroke-width="1.2" opacity=".55"/>')
anch["pectoral"]=(420,318)
# boca y narina
a('<path d="M121,287 Q148,298 172,292" fill="none" stroke="#1f4e72" stroke-width="3" stroke-linecap="round"/>')
anch["boca"]=(132,285)
a('<ellipse cx="172" cy="232" rx="5" ry="3.5" fill="#1f4e72"/>'); anch["narina"]=(172,232)
# ojo
a('<circle cx="220" cy="238" r="24" fill="#f7e9a8" stroke="#1f4e72" stroke-width="2.5"/><circle cx="223" cy="238" r="15" fill="url(#ojo)"/><circle cx="217" cy="232" r="5" fill="#fff" opacity=".9"/>')
anch["ojo"]=(230,243)
# brillo
a('<path d="M230,175 C330,140 520,140 690,215" fill="none" stroke="#fff" stroke-width="7" stroke-linecap="round" opacity=".18"/>')
if lab:
    L=[("Narina","narina"),("Ojo","ojo"),("Boca","boca"),("Opérculo","operculo"),("Aleta pectoral","pectoral"),("Aleta pélvica","pelvica")]
    R=[("Aleta dorsal","dorsal"),("Aleta caudal","caudal"),("Línea lateral","lateral"),("Aleta anal","anal")]
    a('<g font-family="Inter, Noto Sans, DejaVu Sans, sans-serif" font-size="24" font-weight="600" fill="#2b2140">')
    for side,lst in ((-1,L),(1,R)):
        lst=sorted(lst,key=lambda t:anch[t[1]][1]); n=len(lst)
        for i,(name,k) in enumerate(lst):
            ly=40+i*(480/(n-1)); ex=40 if side<0 else 1010
            tx,ty=anch[k]
            a(f'<path d="M{tx:.0f},{ty:.0f} L{ex},{ly:.0f}" stroke="#2b2140" stroke-width="1.8" fill="none"/><circle cx="{tx:.0f}" cy="{ty:.0f}" r="5" fill="#fff" stroke="#2b2140" stroke-width="2.2"/>')
            a(f'<text x="{ex+side*10}" y="{ly+8:.0f}" text-anchor="{"end" if side<0 else "start"}">{name}</text>')
    a('</g>')
a('</svg>')
open(sys.argv[1],'w').write("\n".join(S))
