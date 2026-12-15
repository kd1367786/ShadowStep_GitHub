import sys
import numpy as np
from PIL import Image, ImageFilter
src,dst=sys.argv[1],sys.argv[2]
im=Image.open(src).convert('RGB'); a=np.asarray(im).astype(np.float32)/255
H,W,_=a.shape
# bloom from bright parts
br=np.clip((a.max(2,keepdims=True)-0.82)/0.18,0,1)*a
b=Image.fromarray((br*255).astype(np.uint8))
bl=sum(np.asarray(b.filter(ImageFilter.GaussianBlur(r))).astype(np.float32)/255*w for r,w in ((6,0.5),(20,0.4),(50,0.3)))
a=1-(1-a)*(1-np.clip(bl,0,1))
# sunlight wash from upper-left
yy,xx=np.mgrid[0:H,0:W]; d=np.sqrt(((xx/W)-0.0)**2+((yy/H)+0.1)**2*0.8)
glow=np.clip(1-d/0.95,0,1)[...,None]**2*np.array([1.0,0.95,0.8])*0.22
a=1-(1-a)*(1-glow)
# airy lift + slight saturation
g=a.mean(2,keepdims=True); a=np.clip(g+(a-g)*1.08,0,1); a=a*0.97+0.03
# soft vignette
v=np.sqrt(((xx/W)-0.5)**2+((yy/H)-0.5)**2); a*= (1-np.clip(v-0.45,0,1)*0.45)[...,None]
Image.fromarray((np.clip(a,0,1)*255).astype(np.uint8)).save(dst,quality=93)
