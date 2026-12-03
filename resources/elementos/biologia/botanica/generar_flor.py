import sys,math,random
random.seed(3)
lab=len(sys.argv)>2
W,H=800,900
S=[];a=S.append
a(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{"-330 0 1460 900" if lab else f"0 0 {W} {H}"}" width="{1460 if lab else W}" height="900">')
if lab: a('<rect x="-330" y="0" width="1460" height="900" fill="#fff"/>')
a('''<defs>
<linearGradient id="tallo" x1="0" x2="1"><stop offset="0" stop-color="#4f9a3c"/><stop offset=".45" stop-color="#8ccf5a"/><stop offset="1" stop-color="#3f8030"/></linearGradient>
<linearGradient id="sepalo" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="#9bd66a"/><stop offset="1" stop-color="#3f8a32"/></linearGradient>
<linearGradient id="petalo" x1="0" y1="1" x2="0" y2="0"><stop offset="0" stop-color="#d9387a"/><stop offset=".55" stop-color="#f27aa8"/><stop offset="1" stop-color="#ffc2d8"/></linearGradient>
<linearGradient id="petalof" x1="0" y1="1" x2="0" y2="0"><stop offset="0" stop-color="#b8286a"/><stop offset="1" stop-color="#f59cc0"/></linearGradient>
<radialGradient id="ovario" cx=".4" cy=".35" r=".75"><stop offset="0" stop-color="#e9f8c8"/><stop offset=".7" stop-color="#b9e07a"/><stop offset="1" stop-color="#7fb64a"/></radialGradient>
<radialGradient id="ovulo" cx=".35" cy=".3" r=".8"><stop offset="0" stop-color="#fffbe6"/><stop offset="1" stop-color="#f0c95a"/></radialGradient>
<radialGradient id="antera" cx=".35" cy=".3" r=".8"><stop offset="0" stop-color="#fff2a0"/><stop offset=".6" stop-color="#f6c22c"/><stop offset="1" stop-color="#c98a0c"/></radialGradient>
<linearGradient id="estilo" x1="0" x2="1"><stop offset="0" stop-color="#9fd36a"/><stop offset=".5" stop-color="#d7f0a8"/><stop offset="1" stop-color="#8cc45a"/></linearGradient>
<radialGradient id="sombra" cx=".5" cy=".5" r=".5"><stop offset="0" stop-color="#000" stop-opacity=".18"/><stop offset="1" stop-color="#000" stop-opacity="0"/></radialGradient>
</defs>''')
cx=400
a(f'<ellipse cx="{cx}" cy="880" rx="120" ry="12" fill="url(#sombra)"/>')
# tallo / pedúnculo
a(f'<path d="M{cx-14},880 C{cx-16},780 {cx-10},700 {cx-18},630 L{cx+18},630 C{cx+12},700 {cx+16},780 {cx+14},880 Z" fill="url(#tallo)" stroke="#2f6a24" stroke-width="2.5"/>')
# hoja en el tallo
a(f'<path d="M{cx+12},790 C{cx+60},740 {cx+150},735 {cx+200},760 C{cx+150},800 {cx+70},815 {cx+12},800 Z" fill="url(#sepalo)" stroke="#2f6a24" stroke-width="2.5"/>')
a(f'<path d="M{cx+14},796 C{cx+80},770 {cx+140},765 {cx+196},760" fill="none" stroke="#2f6a24" stroke-width="1.8" opacity=".7"/>')
# pétalos traseros (fondo)
for sgn in (-1,1):
    a(f'<path d="M{cx+sgn*20},590 C{cx+sgn*40},470 {cx+sgn*120},300 {cx+sgn*95},200 C{cx+sgn*60},230 {cx+sgn*30},330 {cx+sgn*8},590 Z" fill="url(#petalof)" stroke="#9c2258" stroke-width="2.2" opacity=".9"/>')
# pétalos principales (cortados)
for sgn in (-1,1):
    x=lambda d:cx+sgn*d
    a(f'<path d="M{x(40)},600 C{x(70)},560 {x(120)},520 {x(170)},440 C{x(230)},350 {x(300)},300 {x(330)},230 C{x(280)},215 {x(220)},240 {x(190)},280 C{x(150)},330 {x(110)},420 {x(70)},500 C{x(55)},540 {x(45)},570 {x(30)},600 Z" fill="url(#petalo)" stroke="#9c2258" stroke-width="2.5" stroke-linejoin="round"/>')
    for (ex_,ey_,c1,c2) in ((235,285,110,470),(270,262,130,460),(300,245,150,455)):
        a(f'<path d="M{x(46)},585 Q{x(c1)},{c2} {x(ex_)},{ey_}" fill="none" stroke="#b02a62" stroke-width="1.3" opacity=".35"/>')
# sépalos
for sgn in (-1,1):
    x=lambda d:cx+sgn*d
    a(f'<path d="M{x(20)},625 C{x(60)},630 {x(120)},610 {x(175)},560 C{x(130)},560 {x(80)},575 {x(40)},595 Z" fill="url(#sepalo)" stroke="#2f6a24" stroke-width="2.5" stroke-linejoin="round"/>')
    a(f'<path d="M{x(28)},615 C{x(80)},600 {x(130)},580 {x(170)},562" fill="none" stroke="#2f6a24" stroke-width="1.4" opacity=".6"/>')
# receptáculo
a(f'<path d="M{cx-60},600 C{cx-62},640 {cx-25},650 {cx},648 C{cx+25},650 {cx+62},640 {cx+60},600 Z" fill="#7cbf4a" stroke="#2f6a24" stroke-width="2.5"/>')
# estambres
anch={}
for sgn in (-1,1):
    for j,(bx,tx,ty) in enumerate(((42,105,330),(34,150,370),(28,70,300))):
        x=lambda d:cx+sgn*d
        a(f'<path d="M{x(bx)},598 C{x(bx+10)},520 {x(tx-15)},{ty+120} {x(tx)},{ty+18}" fill="none" stroke="#e9d9a0" stroke-width="5" stroke-linecap="round"/>')
        a(f'<path d="M{x(bx)},598 C{x(bx+10)},520 {x(tx-15)},{ty+120} {x(tx)},{ty+18}" fill="none" stroke="#fff8dc" stroke-width="2" stroke-linecap="round"/>')
        ang=sgn*15
        a(f'<g transform="translate({x(tx)},{ty}) rotate({ang})"><ellipse cx="-6" cy="0" rx="8" ry="20" fill="url(#antera)" stroke="#a06a08" stroke-width="2"/><ellipse cx="6" cy="0" rx="8" ry="20" fill="url(#antera)" stroke="#a06a08" stroke-width="2"/></g>')
        if sgn==-1 and j==0: anch["antera"]=(x(tx)-4,ty-4); anch["filamento"]=(x(tx-28),ty+120)
        if sgn==1 and j==1: anch["estambre"]=(x(tx),ty+60)
# polen
for i in range(14):
    px=cx+random.uniform(-180,180); py=random.uniform(250,330)
    a(f'<circle cx="{px:.0f}" cy="{py:.0f}" r="{random.uniform(2,3.5):.1f}" fill="#f6c22c" stroke="#b07a08" stroke-width=".8"/>')
# pistilo: ovario cortado + estilo + estigma
a(f'<path d="M{cx-12},480 C{cx-10},400 {cx-9},340 {cx-11},290 L{cx+11},290 C{cx+9},340 {cx+10},400 {cx+12},480 Z" fill="url(#estilo)" stroke="#4e8a2c" stroke-width="2.2"/>')
a(f'<path d="M{cx-30},292 C{cx-40},270 {cx-22},250 {cx-10},262 C{cx-6},242 {cx+6},242 {cx+10},262 C{cx+22},250 {cx+40},270 {cx+30},292 C{cx+15},300 {cx-15},300 {cx-30},292 Z" fill="#c8e86a" stroke="#4e8a2c" stroke-width="2.2"/>')
for i in range(9): a(f'<circle cx="{cx-24+i*6}" cy="{276+3*math.sin(i)}" r="2" fill="#e8f7b0"/>')
a(f'<path d="M{cx-12},470 C{cx-62},490 {cx-70},560 {cx-50},605 L{cx+50},605 C{cx+70},560 {cx+62},490 {cx+12},470 Z" fill="url(#ovario)" stroke="#4e8a2c" stroke-width="2.5"/>')
a(f'<path d="M{cx-2},495 C{cx-30},505 {cx-42},555 {cx-32},595 L{cx+32},595 C{cx+42},555 {cx+30},505 {cx+2},495 Z" fill="#f4fbe2" stroke="#7fb64a" stroke-width="1.6"/>')
a(f'<line x1="{cx}" y1="500" x2="{cx}" y2="595" stroke="#7fb64a" stroke-width="2"/>')
for (ox,oy) in ((-18,520),(-24,548),(-22,576),(18,520),(24,548),(22,576)):
    a(f'<line x1="{cx}" y1="{oy}" x2="{cx+ox*0.6}" y2="{oy}" stroke="#9cc46a" stroke-width="1.5"/>')
    a(f'<ellipse cx="{cx+ox}" cy="{oy}" rx="8" ry="10" fill="url(#ovulo)" stroke="#b08a20" stroke-width="1.6"/>')
anch.update({"estigma":(cx+18,272),"estilo":(cx,380),"ovario":(cx+48,500),"ovulo":(cx-24,548),"petalo":(cx-200,360),
  "sepalo":(cx+130,575),"receptaculo":(cx+30,630),"pedunculo":(cx,740),"pistilo":(cx-8,330),"hoja":(cx+130,770)})
if lab:
    L=[("Antera","antera"),("Filamento","filamento"),("Pétalo","petalo"),("Óvulo","ovulo"),("Receptáculo","receptaculo"),("Pedúnculo","pedunculo")]
    R=[("Estigma","estigma"),("Estilo","estilo"),("Estambre","estambre"),("Ovario","ovario"),("Sépalo","sepalo"),("Hoja","hoja")]
    a('<g font-family="Inter, Noto Sans, DejaVu Sans, sans-serif" font-size="24" font-weight="600" fill="#2b2140">')
    for side,lst in ((-1,L),(1,R)):
        lst=sorted(lst,key=lambda t:anch[t[1]][1]); n=len(lst)
        for i,(name,k) in enumerate(lst):
            ly=160+i*(600/(n-1)); ex=-60 if side<0 else 860
            tx,ty=anch[k]
            a(f'<path d="M{tx},{ty} L{ex},{ly:.0f}" stroke="#2b2140" stroke-width="1.8" fill="none"/><circle cx="{tx}" cy="{ty}" r="5" fill="#fff" stroke="#2b2140" stroke-width="2.2"/>')
            a(f'<text x="{ex+side*10}" y="{ly+8:.0f}" text-anchor="{"end" if side<0 else "start"}">{name}</text>')
    # llaves de grupo
    a('</g>')
a('</svg>')
open(sys.argv[1],'w').write("\n".join(S))
