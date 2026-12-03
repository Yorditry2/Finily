import math, random, sys
random.seed(11)
S=0.574           # aplastamiento por perspectiva (elevación ~35°)
OX,OY=500,430     # centro del corte
R=400             # radio de la célula
def P(u,v,z=0): return (OX+u, OY+v*S-z)
def lerp(c1,c2,t):
    a=[int(c1[i:i+2],16) for i in (1,3,5)]; b=[int(c2[i:i+2],16) for i in (1,3,5)]
    return "#"+"".join(f"{round(x+(y-x)*t):02x}" for x,y in zip(a,b))
def poly(p): return "M"+" L".join(f"{x:.1f},{y:.1f}" for x,y in p)
out=[]; a=out.append
anch={}
a('<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" viewBox="70 150 860 740" width="860" height="740">')
a('''<defs>
<radialGradient id="shell" cx="30%" cy="10%" r="95%" fx="30%" fy="5%"><stop offset="0" stop-color="#8fb8e6"/><stop offset=".45" stop-color="#3d6ea8"/><stop offset="1" stop-color="#16294a"/></radialGradient>
<radialGradient id="floor" cx="45%" cy="40%" r="65%"><stop offset="0" stop-color="#fffbea"/><stop offset=".75" stop-color="#f6ecc8"/><stop offset="1" stop-color="#e8d9a6"/></radialGradient>
<radialGradient id="gshadow"><stop offset="0" stop-color="#1a2233" stop-opacity=".35"/><stop offset="1" stop-color="#1a2233" stop-opacity="0"/></radialGradient>
<radialGradient id="nucTop" cx="40%" cy="35%" r="70%"><stop offset="0" stop-color="#e9c9f2"/><stop offset="1" stop-color="#b77cd0"/></radialGradient>
<radialGradient id="nlTop" cx="40%" cy="35%" r="70%"><stop offset="0" stop-color="#8a4fb0"/><stop offset="1" stop-color="#3e1660"/></radialGradient>
<linearGradient id="nucSide" x1="0" y1="0" x2="1" y2="0"><stop offset="0" stop-color="#e27ccb"/><stop offset=".6" stop-color="#b2449a"/><stop offset="1" stop-color="#6e1f60"/></linearGradient>
<linearGradient id="mitSide" x1="0" y1="0" x2="1" y2="0"><stop offset="0" stop-color="#e5764f"/><stop offset="1" stop-color="#8a2a16"/></linearGradient>
<linearGradient id="rerSide" x1="0" y1="0" x2="1" y2="0"><stop offset="0" stop-color="#8a98cf"/><stop offset="1" stop-color="#404c86"/></linearGradient>
<linearGradient id="golSide" x1="0" y1="0" x2="1" y2="0"><stop offset="0" stop-color="#d9509f"/><stop offset="1" stop-color="#7a1a5a"/></linearGradient>
<linearGradient id="serSide" x1="0" y1="0" x2="1" y2="0"><stop offset="0" stop-color="#f5a742"/><stop offset="1" stop-color="#b0601a"/></linearGradient>
<radialGradient id="lys" cx="35%" cy="30%" r="75%"><stop offset="0" stop-color="#fff6c4"/><stop offset=".5" stop-color="#f5cc3a"/><stop offset="1" stop-color="#b88a0a"/></radialGradient>
<radialGradient id="ves" cx="35%" cy="30%" r="75%"><stop offset="0" stop-color="#ffe0f0"/><stop offset=".5" stop-color="#f08cc4"/><stop offset="1" stop-color="#a8336f"/></radialGradient>
<radialGradient id="per" cx="35%" cy="30%" r="75%"><stop offset="0" stop-color="#eefad8"/><stop offset=".5" stop-color="#9fd35a"/><stop offset="1" stop-color="#4f8a1a"/></radialGradient>
<linearGradient id="cenH" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#e6eef7"/><stop offset=".5" stop-color="#9fb2c8"/><stop offset="1" stop-color="#5b6f88"/></linearGradient>
<linearGradient id="cenV" x1="0" y1="0" x2="1" y2="0"><stop offset="0" stop-color="#e6eef7"/><stop offset=".5" stop-color="#9fb2c8"/><stop offset="1" stop-color="#5b6f88"/></linearGradient>
<radialGradient id="hl"><stop offset="0" stop-color="#fff" stop-opacity=".9"/><stop offset="1" stop-color="#fff" stop-opacity="0"/></radialGradient>
</defs>''')
# sombra en el suelo
a(f'<ellipse cx="{OX+20}" cy="{OY+R+12}" rx="330" ry="34" fill="url(#gshadow)"/>')
# casco exterior (hemisferio inferior)
a('<g id="membrana-plasmatica">')
a(f'<path d="M{OX-R},{OY} A{R},{R} 0 0 0 {OX+R},{OY} A{R},{R*S} 0 0 0 {OX-R},{OY}Z" fill="url(#shell)"/>')
# brillo suave
a(f'<path d="M{OX-R+18},{OY+20} A{R-18},{R-18} 0 0 0 {OX-60},{OY+R-22}" fill="none" stroke="#bcd8f7" stroke-width="26" stroke-linecap="round" opacity=".12"/>')
a(f'<path d="M{OX-R+28},{OY+30} A{R-28},{R-28} 0 0 0 {OX-150},{OY+R-50}" fill="none" stroke="#e4f0fd" stroke-width="6" stroke-linecap="round" opacity=".18"/>')
# proteinas de membrana en la superficie
pr=[]
for i in range(70):
    phi=math.radians(random.uniform(15,165)); lam=math.radians(random.uniform(4,62))
    u=R*math.cos(lam)*math.cos(phi); v=R*math.cos(lam)*math.sin(phi); z=-R*math.sin(lam)
    x,y=OX+u, OY+v*S-z*0.819
    r=random.uniform(3,6.5)*(0.6+0.4*math.cos(lam))
    pr.append(f'<ellipse cx="{x:.1f}" cy="{y:.1f}" rx="{r:.1f}" ry="{r*.75:.1f}" fill="#9fc3ec" stroke="#2c4e7d" stroke-width="1" opacity=".85"/>')
    if random.random()<.35:
        pr.append(f'<path d="M{x:.1f},{y:.1f} l{random.uniform(-4,4):.1f},{random.uniform(6,11):.1f} m0,-4 l4,3 m-4,-3 l-4,3" stroke="#6fa0d8" stroke-width="1.4" fill="none" stroke-linecap="round"/>')
a("".join(pr))
# borde cortado (bicapa)
a(f'<ellipse cx="{OX}" cy="{OY}" rx="{R}" ry="{R*S}" fill="#f3e3a8" stroke="#2c4e7d" stroke-width="1.5"/>')
hd=[]
for rr,col,st in ((R-3,"#a9c7ec","#3a5f93"),(R-12,"#a9c7ec","#3a5f93")):
    n=int(2*math.pi*rr/6.2)
    for i in range(n):
        t=2*math.pi*i/n; x,y=P(rr*math.cos(t),rr*math.sin(t))
        hd.append(f'<ellipse cx="{x:.1f}" cy="{y:.1f}" rx="3" ry="2.3"/>')
a('<g fill="#a9c7ec" stroke="#3a5f93" stroke-width=".8">'+"".join(hd)+'</g>')
a('</g>')
FR=R-16
a(f'<g id="citoplasma"><ellipse cx="{OX}" cy="{OY}" rx="{FR}" ry="{FR*S}" fill="url(#floor)" stroke="#b9a66a" stroke-width="1.2"/></g>')
anch["citoplasma"]=P(-225,-5)
anch["membrana"]=P((R-6)*math.cos(math.radians(160)),(R-6)*math.sin(math.radians(160)))
# citoesqueleto y ribosomas libres en el suelo
cs=[]
for i in range(40):
    t=random.uniform(0,2*math.pi); r0=random.uniform(60,340)
    u,v=r0*math.cos(t),r0*math.sin(t); h=random.uniform(0,6.3); pts=[]
    for k in range(8):
        h+=random.uniform(-.35,.35); u+=14*math.cos(h); v+=14*math.sin(h)
        if math.hypot(u,v)>FR-10: break
        pts.append(P(u,v))
    if len(pts)>2: cs.append(f'<path d="{poly(pts)}"/>')
a('<g id="citoesqueleto" fill="none" stroke="#cbb780" stroke-width="1.3" opacity=".7" stroke-linecap="round">'+"".join(cs)+'</g>')
NU,NV,NR=-80,-70,135
rib=[]
for i in range(240):
    t=random.uniform(0,2*math.pi); r0=math.sqrt(random.uniform(0,1))*(FR-20)
    u,v=r0*math.cos(t),r0*math.sin(t)
    if math.hypot(u-NU,v-NV)<NR+105: continue
    x,y=P(u,v); rib.append(f'<ellipse cx="{x:.1f}" cy="{y:.1f}" rx="2.3" ry="1.6"/>')
for i in range(7):
    x,y=P(205+i*6,-25+5*math.sin(i*1.3)); rib.append(f'<ellipse cx="{x:.1f}" cy="{y:.1f}" rx="2.6" ry="1.9"/>')
anch["polis"]=P(223,-25+5*math.sin(3.9))
a('<g id="ribosomas-libres" fill="#3b3f6e">'+"".join(rib)+'</g>')
anch["ribosomas"]=None
# ---------- utilidades de extrusión ----------
def tf(u,v,rot,k,z): X,Y=P(u,v,z); return f'translate({X:.1f},{Y:.1f}) scale(1,{S}) rotate({rot}) scale({k:.3f})'
def extrude(u,v,rot,Z,ktop,side,top,shadow,step=1.4):
    o=[f'<g transform="{tf(u+7,v+10,rot,1,0)}" opacity=".35">{shadow}</g>']
    n=max(2,int(Z/step))
    for i in range(n):
        t=i/n; k=1-(1-ktop)*t*t
        o.append(f'<g transform="{tf(u,v,rot,k,Z*t)}">{side}</g>')
    o.append(f'<g transform="{tf(u,v,rot,ktop,Z)}">{top}</g>')
    return "".join(o)
items=[]
# ---------- núcleo ----------
def nucleus():
    Z=58; kt=.86
    side=f'<circle r="{NR}" fill="url(#nucSide)"/>'
    shadow=f'<circle r="{NR}" fill="#8f7a3e"/>'
    ch=[]
    for i in range(22):
        r0=random.uniform(10,100); t0=random.uniform(0,6.3); x,y=r0*math.cos(t0),r0*math.sin(t0); h=random.uniform(0,6.3); pts=[]
        for k in range(9):
            h+=random.uniform(-1.1,1.1); x+=8*math.cos(h); y+=8*math.sin(h)
            if math.hypot(x,y)>NR-22: h+=math.pi
            pts.append((x,y))
        ch.append(f'<path d="{poly(pts)}"/>')
    pores="".join(f'<circle cx="{(NR-4)*math.cos(t):.1f}" cy="{(NR-4)*math.sin(t):.1f}" r="4.2" fill="#f6e3c0" stroke="#6e1f60" stroke-width="1.5"/>' for t in [2*math.pi*j/26 for j in range(26)])
    top=(f'<circle r="{NR}" fill="#a83a8e"/><circle r="{NR-6}" fill="#f6d2ec"/><circle r="{NR-10}" fill="url(#nucTop)" stroke="#8e2f7c" stroke-width="2"/>'
         f'{pores}<g fill="none" stroke="#7d3aa0" stroke-width="3.2" stroke-linecap="round" stroke-linejoin="round" opacity=".45">{"".join(ch)}</g>'
         f'<circle cx="-12" cy="-8" r="44" fill="url(#nlTop)" stroke="#2e0f4a" stroke-width="2"/>'
         + "".join(f'<circle cx="{-12+random.uniform(-28,28):.1f}" cy="{-8+random.uniform(-28,28):.1f}" r="{random.uniform(2.5,5):.1f}" fill="#b07ad0" opacity=".6"/>' for _ in range(10))
         + f'<ellipse cx="-30" cy="-26" rx="14" ry="9" fill="url(#hl)" opacity=".7"/>')
    o=extrude(NU,NV,0,Z,kt,side,top,shadow)
    # poros en el costado frontal
    for j in range(12):
        t=math.radians(12+j*13.5); zz=Z*.45; k=1-(1-kt)*.2
        x,y=P(NU+NR*k*math.cos(t),NV+NR*k*math.sin(t),zz)
        o+=f'<ellipse cx="{x:.1f}" cy="{y:.1f}" rx="4.6" ry="3.4" fill="#5a1450"/><ellipse cx="{x-1:.1f}" cy="{y-1:.1f}" rx="2" ry="1.4" fill="#e59bd4"/>'
    anch["nucleo"]=P(NU+NR*kt*math.cos(math.radians(200))*.98,NV+NR*kt*math.sin(math.radians(200)),Z)
    anch["envoltura"]=P(NU+NR*kt*math.cos(math.radians(-130)),NV+NR*kt*math.sin(math.radians(-130)),Z)
    anch["poro"]=P(NU+NR*.98*math.cos(math.radians(161)),NV+NR*.98*math.sin(math.radians(161)),Z*.45)
    anch["nucleolo"]=P(NU-12*kt,NV-8*kt,Z)
    anch["cromatina"]=P(NU+60*kt,NV+30*kt,Z)
    return '<g id="nucleo">'+o+'</g>'
# ---------- RER ----------
def rer():
    o=['<g id="reticulo-endoplasmatico-rugoso">']
    Z=20
    for idx,(dr,a0,a1) in enumerate(((24,-55,108),(46,-48,104),(68,-40,98),(90,-30,90))):
        Rr=NR+dr; pts=[]
        for i in range(61):
            t=math.radians(a0+(a1-a0)*i/60); r=Rr+4*math.sin(6*t+idx)
            pts.append((r*math.cos(t),r*math.sin(t)))
        d=poly(pts)
        if idx==0:
            d+=f" M{(NR)*math.cos(math.radians(a0)):.1f},{(NR)*math.sin(math.radians(a0)):.1f} L{pts[0][0]:.1f},{pts[0][1]:.1f} M{(NR)*math.cos(math.radians(a1)):.1f},{(NR)*math.sin(math.radians(a1)):.1f} L{pts[-1][0]:.1f},{pts[-1][1]:.1f}"
        else:
            pr_=NR+dr-22
            d+=f" M{pr_*math.cos(math.radians(a0)):.1f},{pr_*math.sin(math.radians(a0)):.1f} L{pts[0][0]:.1f},{pts[0][1]:.1f}"
        side=f'<path d="{d}" fill="none" stroke="url(#rerSide)" stroke-width="15" stroke-linecap="round" stroke-linejoin="round"/>'
        shadow=f'<path d="{d}" fill="none" stroke="#8f7a3e" stroke-width="15" stroke-linecap="round"/>'
        rb=[]
        for sgn in (-1,1):
            for i in range(0,61,1):
                t=math.radians(a0+(a1-a0)*i/60); r=Rr+4*math.sin(6*t+idx)+sgn*8.5
                if i%1==0: rb.append(f'<circle cx="{r*math.cos(t):.1f}" cy="{r*math.sin(t):.1f}" r="2.6"/>')
        top=(f'<path d="{d}" fill="none" stroke="#3f4a85" stroke-width="15" stroke-linecap="round" stroke-linejoin="round"/>'
             f'<path d="{d}" fill="none" stroke="#aab6e6" stroke-width="11" stroke-linecap="round" stroke-linejoin="round"/>'
             f'<path d="{d}" fill="none" stroke="#e3e9ff" stroke-width="3" stroke-linecap="round" opacity=".8" transform="translate(-1.5,-2)"/>'
             f'<g fill="#262a56">{"".join(rb)}</g>')
        # extrusión centrada en el núcleo
        oo=[f'<g transform="{tf(NU+6,NV+9,0,1,0)}" opacity=".3">{shadow}</g>']
        for i in range(int(Z/1.4)):
            oo.append(f'<g transform="{tf(NU,NV,0,1,Z*i/int(Z/1.4))}">{side}</g>')
        oo.append(f'<g transform="{tf(NU,NV,0,1,Z)}">{top}</g>')
        o.append("".join(oo))
    t=math.radians(20); anch["rer"]=P(NU+(NR+68)*math.cos(t),NV+(NR+68)*math.sin(t),20)
    t=math.radians(-20); anch["ribosomas"]=P(NU+(NR+90+8.5)*math.cos(t),NV+(NR+90+8.5)*math.sin(t)+1,20)
    o.append('</g>'); return "".join(o)
# ---------- mitocondria ----------
def mito(u,v,rot,L=132,Wd=58,key=None):
    Z=22; kt=.9
    cap=lambda f,s="none",w=0,ins=0: f'<rect x="{-L/2+ins}" y="{-Wd/2+ins}" width="{L-2*ins}" height="{Wd-2*ins}" rx="{Wd/2-ins}" fill="{f}" stroke="{s}" stroke-width="{w}"/>'
    fp=[]
    for j in range(8):
        fx=-L/2+Wd/2-8+(L-Wd+16)*j/7
        fp.append(f'M{fx:.1f},{-Wd/2+7} L{fx+3:.1f},{Wd*.16:.1f}' if j%2==0 else f'M{fx:.1f},{Wd/2-7} L{fx-3:.1f},{-Wd*.16:.1f}')
    f=" ".join(fp)
    top=(cap("#d9653f","#7a2412",2.4)+cap("#f6b08c","#7a2412",2,7)
         +f'<path d="{f}" stroke="#7a2412" stroke-width="8" stroke-linecap="round" fill="none"/><path d="{f}" stroke="#ffd9c2" stroke-width="4" stroke-linecap="round" fill="none"/>'
         +f'<ellipse cx="{-L*.15:.1f}" cy="{-Wd*.28:.1f}" rx="{L*.28:.1f}" ry="6" fill="url(#hl)" opacity=".6"/>')
    if key: anch[key]=P(u,v,Z)
    return extrude(u,v,rot,Z,kt,cap("url(#mitSide)"),top,cap("#8f7a3e"))
# ---------- Golgi ----------
def golgi(u,v,rot):
    Z=18; ds=[];ends=[]
    for i in range(5):
        Rg=58+i*19; sp=58-i*6; pts=[]
        for k in range(41):
            t=math.radians(-sp+2*sp*k/40); pts.append((-112+Rg*math.cos(t),Rg*math.sin(t)+2*math.sin(k)))
        ds.append(poly(pts)); ends+= [pts[0],pts[-1]]
    d=" ".join(ds)
    bul=lambda f,r: "".join(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{r}" fill="{f}"/>' for x,y in ends)
    side=f'<path d="{d}" fill="none" stroke="url(#golSide)" stroke-width="13" stroke-linecap="round"/>'+bul("#a02a74",9)
    shadow=f'<path d="{d}" fill="none" stroke="#8f7a3e" stroke-width="13" stroke-linecap="round"/>'+bul("#8f7a3e",9)
    top=(f'<path d="{d}" fill="none" stroke="#7a1a5a" stroke-width="13" stroke-linecap="round"/>'+bul("#7a1a5a",9.5)
         +f'<path d="{d}" fill="none" stroke="#f285c4" stroke-width="9" stroke-linecap="round"/>'+bul("#f285c4",7)
         +f'<path d="{d}" fill="none" stroke="#ffd3ec" stroke-width="2.5" stroke-linecap="round" transform="translate(-1.5,-1.5)"/>')
    anch["golgi"]=P(u+(-112+96)*math.cos(math.radians(rot)),v+(-112+96)*math.sin(math.radians(rot)),Z)
    return '<g id="aparato-de-golgi">'+extrude(u,v,rot,Z,1,side,top,shadow)+'</g>'
# ---------- REL ----------
def ser(u,v,rot):
    Z=16
    d=("M-70,-10 C-50,-45 -20,-20 0,-40 S40,-60 60,-30 M0,-40 C10,-10 -15,10 5,35 S40,50 65,30 "
       "M-70,-10 C-80,20 -50,40 -40,60 M60,-30 C80,-10 70,15 65,30 M-40,60 C-10,70 -5,40 5,35")
    side=f'<path d="{d}" fill="none" stroke="url(#serSide)" stroke-width="12" stroke-linecap="round" stroke-linejoin="round"/>'
    shadow=f'<path d="{d}" fill="none" stroke="#8f7a3e" stroke-width="12" stroke-linecap="round"/>'
    top=(f'<path d="{d}" fill="none" stroke="#9a4e10" stroke-width="12" stroke-linecap="round" stroke-linejoin="round"/>'
         f'<path d="{d}" fill="none" stroke="#ffc062" stroke-width="8" stroke-linecap="round" stroke-linejoin="round"/>'
         f'<path d="{d}" fill="none" stroke="#fff0c9" stroke-width="2.5" stroke-linecap="round" transform="translate(-1,-1.5)"/>')
    anch["rel"]=P(u+60*math.cos(math.radians(rot))+30*math.sin(-math.radians(rot)),v+60*math.sin(math.radians(rot))-30*math.cos(math.radians(rot)),Z)
    return '<g id="reticulo-endoplasmatico-liso">'+extrude(u,v,rot,Z,1,side,top,shadow)+'</g>'
def sphere(u,v,r,grad,st,key=None,dots=None):
    X,Y=P(u,v); cy=Y-r*.85
    o=f'<ellipse cx="{X+r*.45:.1f}" cy="{Y+1:.1f}" rx="{r*1.05:.1f}" ry="{r*.5:.1f}" fill="#6b5a2a" opacity=".3"/>'
    o+=f'<circle cx="{X:.1f}" cy="{cy:.1f}" r="{r}" fill="url(#{grad})" stroke="{st}" stroke-width="1.5"/>'
    if dots: o+="".join(f'<circle cx="{X+dx*r:.1f}" cy="{cy+dy*r:.1f}" r="{r*.13:.1f}" fill="{dots}" opacity=".7"/>' for dx,dy in ((-.3,.1),(.25,.3),(.3,-.2),(-.05,.45),(0,-.05)))
    o+=f'<ellipse cx="{X-r*.35:.1f}" cy="{cy-r*.4:.1f}" rx="{r*.38:.1f}" ry="{r*.25:.1f}" fill="#fff" opacity=".8"/>'
    if key: anch[key]=(X,cy)
    return o
def centrosome(u,v):
    X,Y=P(u,v); o=['<g id="centrosoma">']
    rays=[]
    for i in range(14):
        t=2*math.pi*i/14+.2; x2,y2=P(u+70*math.cos(t),v+70*math.sin(t))
        rays.append(f'M{X:.1f},{Y:.1f} L{x2:.1f},{y2:.1f}')
    o.append(f'<path d="{" ".join(rays)}" stroke="#9aa9bd" stroke-width="1.6" opacity=".8"/>')
    # centriolo tumbado
    x0,y0=X-40,Y-20
    o.append(f'<ellipse cx="{x0+34}" cy="{y0+24}" rx="38" ry="7" fill="#6b5a2a" opacity=".3"/>')
    o.append(f'<rect x="{x0}" y="{y0}" width="54" height="22" fill="url(#cenH)" stroke="#475a73" stroke-width="1.4"/>')
    o.append("".join(f'<line x1="{x0+6+j*8}" y1="{y0+1}" x2="{x0+6+j*8}" y2="{y0+21}" stroke="#475a73" stroke-width="2"/>' for j in range(6)))
    o.append(f'<ellipse cx="{x0}" cy="{y0+11}" rx="6" ry="11" fill="#cdd9e8" stroke="#475a73" stroke-width="1.4"/><ellipse cx="{x0}" cy="{y0+11}" rx="2.5" ry="5" fill="#7d8ea6"/>')
    # centriolo de pie
    x1,y1=X+18,Y-58
    o.append(f'<ellipse cx="{x1+18}" cy="{y1+52}" rx="20" ry="6" fill="#6b5a2a" opacity=".3"/>')
    o.append(f'<rect x="{x1}" y="{y1}" width="22" height="50" fill="url(#cenV)" stroke="#475a73" stroke-width="1.4"/>')
    o.append("".join(f'<line x1="{x1+1}" y1="{y1+7+j*8}" x2="{x1+21}" y2="{y1+7+j*8}" stroke="#475a73" stroke-width="2"/>' for j in range(5)))
    o.append(f'<ellipse cx="{x1+11}" cy="{y1+50}" rx="11" ry="4" fill="#7d8ea6" stroke="#475a73" stroke-width="1.4"/>')
    o.append(f'<ellipse cx="{x1+11}" cy="{y1}" rx="11" ry="4.5" fill="#cdd9e8" stroke="#475a73" stroke-width="1.4"/><ellipse cx="{x1+11}" cy="{y1}" rx="5" ry="2" fill="#7d8ea6"/>')
    o.append('</g>'); anch["centrosoma"]=(x1+11,y1+20); anch["centriolo"]=(x0+20,y0+11)
    return "".join(o)
# --------- escena (orden atrás → adelante por v) ---------
items+=[(-300, lambda: mito(-40,-300,10,key="mito1")),
        (-230, lambda: '<g id="lisosomas">'+sphere(130,-230,17,"lys","#8a6400","lys1","#a87a00")+'</g>'),
        (-160, lambda: mito(-250,-160,-50)),
        (-130, lambda: ser(240,-120,-20)),
        (-120, lambda: '<g id="peroxisomas">'+sphere(330,-110,13,"per","#3f7012","per1","#3f7012")+'</g>'),
        (-70,  lambda: nucleus()+rer()),
        (20,   lambda: mito(300,25,85,key="mito2")),
        (60,   lambda: mito(-290,60,80,key="mito3")),
        (95,   lambda: '<g id="vesiculas">'+sphere(105,100,9,"ves","#8a2a5c","ves1")+'</g>'),
        (110,  lambda: '<g id="lisosomas">'+sphere(-205,120,15,"lys","#8a6400",None,"#a87a00")+'</g>'),
        (140,  lambda: golgi(185,145,39)),
        (170,  lambda: '<g id="vesiculas">'+sphere(270,150,9,"ves","#8a2a5c","ves2")+sphere(250,205,11,"ves","#8a2a5c")+sphere(290,190,7,"ves","#8a2a5c")+'</g>'),
        (175,  lambda: '<g id="peroxisomas">'+sphere(-300,175,12,"per","#3f7012",None,"#3f7012")+'</g>'),
        (215,  lambda: mito(-165,220,15,key="mito4")),
        (240,  lambda: centrosome(-55,250)),
        (275,  lambda: mito(70,280,-5,key="mito5")),
        (300,  lambda: '<g id="lisosomas">'+sphere(200,280,15,"lys","#8a6400","lys2","#a87a00")+'</g>')]
for _,f in sorted(items,key=lambda t:t[0]): a(f())
# --------- etiquetas ---------
if len(sys.argv)>2:
    out[0]='<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" viewBox="-230 130 1460 780" width="1460" height="780">'
    out.insert(2,'<rect x="-230" y="130" width="1460" height="780" fill="#ffffff"/>')
    L=[("Nucléolo","nucleolo"),("Envoltura nuclear","envoltura"),("Núcleo","nucleo"),("Cromatina","cromatina"),("Mitocondria","mito3"),("Poro nuclear","poro"),
       ("Centrosoma","centrosoma"),("Centriolos","centriolo"),("Citoplasma","citoplasma"),("Membrana plasmática","membrana")]
    Rr=[("Lisosoma","lys1"),("Retículo endoplasmático|rugoso","rer"),("Ribosomas","polis"),("Retículo endoplasmático|liso","rel"),
        ("Peroxisoma","per1"),("Aparato de Golgi","golgi"),("Vesículas de secreción","ves2"),("Mitocondria","mito5")]
    o=['<g id="etiquetas" font-family="Inter, Noto Sans, DejaVu Sans, sans-serif" font-size="20" fill="#1f2340" font-weight="600">']
    for side,lst in ((-1,L),(1,Rr)):
        lst=sorted(lst,key=lambda t:anch[t[1]][1])
        n=len(lst); ex0=60 if side<0 else 940
        slots=[175+i*(690/(n-1)) for i in range(n)]
        def cross(p1,p2,p3,p4):
            d=lambda a,b,c:(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0])
            return d(p1,p2,p3)*d(p1,p2,p4)<0 and d(p3,p4,p1)*d(p3,p4,p2)<0
        def ncross(l):
            segs=[(anch[k],(ex0,slots[i])) for i,(_,k) in enumerate(l)]
            return sum(cross(*segs[i],*segs[j]) for i in range(n) for j in range(i+1,n))
        improved=True
        while improved:
            improved=False
            for i in range(n):
                for j in range(i+1,n):
                    m=lst[:]; m[i],m[j]=m[j],m[i]
                    if ncross(m)<ncross(lst): lst=m; improved=True
        for i,(name,key) in enumerate(lst):
            ly=175+i*(690/(n-1)); tx,ty=anch[key]
            ex=60 if side<0 else 940
            o.append(f'<path d="M{tx:.1f},{ty:.1f} L{ex},{ly:.0f}" stroke="#1f2340" stroke-width="1.5" fill="none"/>')
            o.append(f'<circle cx="{tx:.1f}" cy="{ty:.1f}" r="4.5" fill="#fff" stroke="#1f2340" stroke-width="2"/>')
            parts=name.split("|")
            for j,pt in enumerate(parts):
                o.append(f'<text x="{ex+side*10}" y="{ly+7+j*23-(len(parts)-1)*11.5:.0f}" text-anchor="{"end" if side<0 else "start"}">{pt}</text>')
    o.append('</g>'); out.extend(o)
a('</svg>')
open(sys.argv[1],"w").write("\n".join(out))
