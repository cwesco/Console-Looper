import json,sys
from PIL import Image, ImageDraw, ImageFont
src,dst=sys.argv[1],sys.argv[2]
d=json.load(open(src)); S=2
W,H=d['w']*S,d['h']*S
img=Image.new('RGB',(W,H),(0,0,0)); g=ImageDraw.Draw(img)
def col(c): return ((c>>16)&255,(c>>8)&255,c&255)
def font(h,b):
    p='/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf' if b else '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'
    try: return ImageFont.truetype(p,int(h*S*0.8))
    except Exception: return ImageFont.load_default()
for o in d['ops']:
    t=o['t']
    if t=='r': g.rectangle([o['x0']*S,o['y0']*S,o['x1']*S-1,o['y1']*S-1],fill=col(o['c']))
    elif t=='e': g.ellipse([o['x0']*S,o['y0']*S,o['x1']*S,o['y1']*S],fill=col(o['c']))
    elif t=='l': g.line([o['x0']*S,o['y0']*S,o['x1']*S,o['y1']*S],fill=col(o['c']),width=max(1,o['w']*S))
    elif t=='s':
        f=font(o['h'],o['b']); fl=o['fl']; s=o['s']
        x0,y0,x1,y1=[o[k]*S for k in('x0','y0','x1','y1')]
        tw=g.textlength(s,font=f); th=f.size
        x=x0; y=y0
        if fl&1: x=x0+(x1-x0-tw)/2
        elif fl&2: x=x1-tw
        if fl&4: y=y0+(y1-y0-th)/2
        g.text((x,y),s,font=f,fill=col(o['c']))
img.save(dst)
