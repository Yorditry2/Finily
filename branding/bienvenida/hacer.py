# Une la vista previa en un solo archivo: python3 hacer.py /ruta/bienvenida.html
import base64,json,os,sys
b=lambda p:base64.b64encode(open(p,'rb').read()).decode()
os.chdir(os.path.dirname(os.path.abspath(__file__)))
R='../../'
im={}
for k,f in dict(pluma='pluma',boli='boli',resal='resal',azul='azul',elem2='elem2',app='app',appo='app-o',cuad0='cuad0',cuad1='cuad1',cuad2='cuad2',cuad3='cuad3',cuad4='cuad4').items(): im[k]='data:image/png;base64,'+b(f'a/{f}.png')
logo=open(R+'branding/finily-logo-b1.svg').read()
s=open('fuente.html').read().replace('@@IMG@@',json.dumps(im)).replace('@@LOGO@@',logo).replace('@@INTER@@',b(R+'resources/fonts/InterVariable.ttf'))
open(sys.argv[1],'w').write(s)
