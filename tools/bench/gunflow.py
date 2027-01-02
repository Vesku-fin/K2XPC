# gunflow.py RUN PERIOD: the gun's movement from frame to frame (optical flow on its sight), and its speed by the place in the logic tick
import re,sys,cv2,numpy as np
n,per=sys.argv[1],int(sys.argv[2]); L=open('build/runs/%s/log.txt'%n,errors='ignore').read(); m=np.load('build/runs/%s/marks.npy'%n); S=open('build/runs/%s/steps.txt'%n).read().split()
for k,(a,b) in enumerate(zip(m,m[1:])):
    F=[x[1] for x in re.findall(r'(\d+) \[0\] gpu: wrote \S+/(\d+)\.bmp',L[a:b])]; G=[cv2.cvtColor(cv2.imread('build/runs/%s/shots/%s.bmp'%(n,f)),cv2.COLOR_BGR2GRAY) for f in F]
    if len(G)<per*4: continue
    V=[]; 
    for i in range(1,len(G)):
        mask=np.zeros_like(G[0]); mask[330:640,900:1180]=255; p=cv2.goodFeaturesToTrack(G[i-1],120,.02,6,mask=mask); q,s,e=cv2.calcOpticalFlowPyrLK(G[i-1],G[i],p,None,winSize=(21,21),maxLevel=3); back,s2,_=cv2.calcOpticalFlowPyrLK(G[i],G[i-1],q,None,winSize=(21,21),maxLevel=3)
        ok=(s.ravel()==1)&(s2.ravel()==1)&(np.hypot(*(back-p).reshape(-1,2).T)<.15); d=(q-p).reshape(-1,2)[ok]; V.append(np.median(d,0) if len(d)>12 else [np.nan]*2)
    V=np.array(V); sp=np.hypot(*V.T); A=np.nanmean(np.linalg.norm(np.diff(V,axis=0),axis=1)) # change of speed from frame to frame
    best=max(range(per),key=lambda o:np.nanstd([np.nanmean(sp[o+j::per]) for j in range(per)])); prof=[np.nanmean(sp[j::per]) for j in range(per)]; z=sp-np.nanmean(sp); z[np.isnan(z)]=0; f=np.abs(np.fft.rfft(z*np.hanning(len(z)))); hz=np.fft.rfftfreq(len(z),1/120); pk=hz[5:][np.argsort(f[5:])[::-1][:3]]
    print('%-7s speed %.2f px a frame, change between frames %.2f, strongest rhythms %s Hz; by place in the tick: %s'%(S[k],np.nanmean(sp),A,np.round(pk,1),' '.join('%.2f'%x for x in prof)))
