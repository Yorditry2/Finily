import sys
lab=len(sys.argv)>2
S=[];a=S.append
a(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{"-300 20 1500 900" if lab else "60 20 860 900"}" width="{1500 if lab else 860}" height="900">')
if lab: a('<rect x="-300" y="20" width="1500" height="900" fill="#fff"/>')
a('''<defs>
<linearGradient id="azul" x1="0" x2="1"><stop offset="0" stop-color="#2a5f9e"/><stop offset=".4" stop-color="#4f93d6"/><stop offset="1" stop-color="#2a5f9e"/></linearGradient>
<linearGradient id="azulh" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#2a5f9e"/><stop offset=".4" stop-color="#4f93d6"/><stop offset="1" stop-color="#2a5f9e"/></linearGradient>
<linearGradient id="rojo" x1="0" x2="1"><stop offset="0" stop-color="#b8352c"/><stop offset=".4" stop-color="#e8574a"/><stop offset="1" stop-color="#b8352c"/></linearGradient>
<linearGradient id="rojoh" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#b8352c"/><stop offset=".4" stop-color="#e8574a"/><stop offset="1" stop-color="#b8352c"/></linearGradient>
<radialGradient id="pared" cx=".42" cy=".35" r=".75"><stop offset="0" stop-color="#f7a98a"/><stop offset=".7" stop-color="#ec8466"/><stop offset="1" stop-color="#d0634a"/></radialGradient>
<radialGradient id="cavd" cx=".4" cy=".3" r=".9"><stop offset="0" stop-color="#e2eefa"/><stop offset="1" stop-color="#9fc5ea"/></radialGradient>
<radialGradient id="cavi" cx=".4" cy=".3" r=".9"><stop offset="0" stop-color="#ffe3d8"/><stop offset="1" stop-color="#f5aa92"/></radialGradient>
<radialGradient id="sombra" cx=".5" cy=".5" r=".5"><stop offset="0" stop-color="#000" stop-opacity=".16"/><stop offset="1" stop-color="#000" stop-opacity="0"/></radialGradient>
</defs>''')
OL='stroke="#7a2e22" stroke-width="3" stroke-linejoin="round"'
def tubo(d,grad,w,col):
    base,hi=("#3f7fc4","#8fc0ee") if "azul" in grad else ("#d8463a","#f6907f")
    a(f'<path d="{d}" fill="none" stroke="{col}" stroke-width="{w+6}" stroke-linecap="butt"/>')
    a(f'<path d="{d}" fill="none" stroke="{base}" stroke-width="{w}" stroke-linecap="butt"/>')
    a(f'<path d="{d}" fill="none" stroke="{hi}" stroke-width="{w*0.28:.0f}" stroke-linecap="butt" opacity=".55" transform="translate({-w*0.18:.0f},0)"/>')
OA,OB="#1f3f6a","#7a2420"
a('<ellipse cx="460" cy="890" rx="260" ry="14" fill="url(#sombra)"/>')
# detrás: aorta descendente, VCI, arteria pulmonar derecha
tubo("M640,240 L640,470","rojo",56,OB)
tubo("M250,540 L250,880","azul",58,OA)
tubo("M470,300 C380,300 260,290 150,300","azulh",36,OA)
# vena cava superior
tubo("M262,90 L262,450","azul",62,OA)
# aorta (arco) y ramas
for x0,y0,x1 in ((505,185,478),(558,160,556),(608,172,632)):
    tubo(f"M{x0},{y0} L{x1},55","rojo",26,OB)
tubo("M490,470 C490,330 470,200 540,165 C600,140 645,170 640,250","rojo",64,OB)
# venas pulmonares
tubo("M640,430 L790,405","rojoh",30,OB); tubo("M645,490 L795,505","rojoh",30,OB)
# silueta del corazón
a(f'<path d="M200,430 C170,560 220,680 330,760 C400,810 460,840 510,850 C580,810 660,720 690,600 C715,490 690,420 620,390 C520,345 290,350 200,430 Z" fill="url(#pared)" {OL}/>')
# cavidades (aurícula + ventrículo en una sola pieza por lado)
a('<path d="M225,440 C210,500 222,560 285,585 C270,598 262,610 262,620 C280,700 345,770 462,805 C468,760 468,700 466,620 C466,580 456,520 452,452 L394,452 C392,500 385,550 365,585 C385,540 385,450 360,425 C320,400 255,410 225,440 Z" fill="url(#cavd)" stroke="#a24a38" stroke-width="2" stroke-linejoin="round"/>')
a('<path d="M472,445 L512,445 C514,490 525,535 548,560 C525,520 515,455 528,415 C552,392 600,385 645,405 C668,425 672,500 628,560 C640,572 648,588 648,600 C635,690 585,770 522,812 C515,760 500,690 494,600 C488,540 474,490 472,445 Z" fill="url(#cavi)" stroke="#a24a38" stroke-width="2" stroke-linejoin="round"/>')
# válvulas AV (valvas + cuerdas tendinosas + músculos papilares)
def valva(x,y,dx,h):
    a(f'<path d="M{x},{y} C{x+dx*0.2},{y+h*0.6} {x+dx*0.6},{y+h} {x+dx},{y+h} C{x+dx*0.7},{y+h*0.6} {x+dx*0.5},{y+h*0.2} {x+dx*0.45},{y} Z" fill="#fffaf2" stroke="#9a6a50" stroke-width="2"/>')
    return (x+dx,y+h)
pap=[]
for (x,y,dx,h,px,py) in ((285,585,38,55,320,700),(365,585,-36,50,360,690)):
    t=valva(x,y,dx,h); a(f'<path d="M{t[0]},{t[1]} L{px},{py}" stroke="#fffaf2" stroke-width="1.6"/><path d="M{t[0]-6},{t[1]-6} L{px},{py}" stroke="#fffaf2" stroke-width="1.2"/>'); pap.append((px,py))
for (x,y,dx,h,px,py) in ((548,560,40,58,575,720),(628,560,-38,55,610,705)):
    t=valva(x,y,dx,h); a(f'<path d="M{t[0]},{t[1]} L{px},{py}" stroke="#fffaf2" stroke-width="1.6"/><path d="M{t[0]-6},{t[1]-6} L{px},{py}" stroke="#fffaf2" stroke-width="1.2"/>'); pap.append((px,py))
for px,py in pap: a(f'<path d="M{px-14},{py+30} Q{px},{py-14} {px+14},{py+30} Z" fill="#e07658" stroke="#a24a38" stroke-width="2"/>')
# válvulas semilunares
def semilunar(x0,x1,y):
    m=(x0+x1)/2
    a(f'<path d="M{x0},{y} Q{(x0+m)/2},{y+22} {m},{y} Q{(m+x1)/2},{y+22} {x1},{y}" fill="#fffaf2" stroke="#9a6a50" stroke-width="2"/>')
# tronco pulmonar (por delante de la aorta)
tubo("M423,470 L423,360 C423,300 470,280 530,280 C600,280 680,260 760,255","azul",58,OA)
semilunar(396,450,456)
semilunar(474,510,450)
# brillo
a('<path d="M235,470 C230,560 260,650 330,720" fill="none" stroke="#fff" stroke-width="10" stroke-linecap="round" opacity=".18"/>')
anch={"aorta":(530,170),"pulmonar":(600,276),"vcs":(262,200),"vci":(250,840),"vp":(730,420),"ad":(300,490),"ai":(590,450),
 "vd":(330,670),"vi":(570,650),"tric":(310,615),"mit":(600,600),"vpul":(423,460),"vao":(492,455),"tabique":(484,720),"ramas":(410,80)}
if lab:
    L=[("Vena cava superior","vcs"),("Aurícula derecha","ad"),("Válvula pulmonar","vpul"),("Válvula tricúspide","tric"),("Ventrículo derecho","vd"),("Vena cava inferior","vci")]
    R=[("Aorta","aorta"),("Arteria pulmonar","pulmonar"),("Venas pulmonares","vp"),("Aurícula izquierda","ai"),("Válvula aórtica","vao"),("Válvula mitral","mit"),("Ventrículo izquierdo","vi"),("Tabique interventricular","tabique")]
    a('<g font-family="Inter, Noto Sans, DejaVu Sans, sans-serif" font-size="24" font-weight="600" fill="#2b2140">')
    for side,lst in ((-1,L),(1,R)):
        lst=sorted(lst,key=lambda t:anch[t[1]][1]); n=len(lst)
        for i,(name,k) in enumerate(lst):
            ly=110+i*(740/(n-1)); ex=60 if side<0 else 860
            tx,ty=anch[k]
            a(f'<path d="M{tx},{ty} L{ex},{ly:.0f}" stroke="#2b2140" stroke-width="1.8" fill="none"/><circle cx="{tx}" cy="{ty}" r="5" fill="#fff" stroke="#2b2140" stroke-width="2.2"/>')
            a(f'<text x="{ex+side*10}" y="{ly+8:.0f}" text-anchor="{"end" if side<0 else "start"}">{name}</text>')
    a('</g>')
a('</svg>')
open(sys.argv[1],'w').write("\n".join(S))
