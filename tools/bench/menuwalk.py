# menuwalk.py NAME "STEPS" [ENV=VALUE ..]: walks through menus, windowless, and after every step looks at the engine's menu items (the GUI at F1CA90, its list at +38): one whose parent is no longer in the list is a dead link that can end the game at the next
# page (issue 201). STEPS: a key, key*n, x/y (a click there), ~s (wait), =word (a note and a picture); "n( .. )" repeats. Starts at the main menu. EXE, SAVE, SETTINGS, RULES, CONTROLS, PADFILE as in skirrules.py.
import os,sys,time,subprocess,shutil,re,glob,struct
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','..')); sys.path.insert(0,'tools/bench')
name=sys.argv[1]; r='build/runs/'+name; shutil.rmtree(r,ignore_errors=True); os.makedirs(r+'/shots'); os.makedirs(r+'/userdata'); shutil.copytree(os.environ.get('SAVE','build/runs/usr/userdata')+'/dev_hdd0',r+'/userdata/dev_hdd0')
for k,f in (('RULES','skirmish.txt'),('SETTINGS','port_settings.txt'),('PADFILE','controller.txt'),('CONTROLS','controls.txt')):
    if os.environ.get(k): open(r+'/userdata/'+f,'w').write(os.environ[k].replace(';','\n')+'\n')
env=dict(os.environ,KZ_GPU_CACHE='build/cache_svc',KZ_HEIGHT='720',KZ_FPS=os.environ.get('FPS','60'),KZ_NO_WINDOW='1',KZ_MUTE='1',KZ_KBM_LIVE=r+'/kbm.txt',KZ_KBM_LOG='1',KZ_LOG_TIME='1',KZ_SHOT='6',KZ_SHOT_DIR=r+'/shots')
for a in sys.argv[3:]: k,v=a.split('=',1); env[k]=v
open(r+'/kbm.txt','w').close(); p=subprocess.Popen([os.path.abspath(os.environ.get('EXE','build/on_svc/kz2.exe')),os.environ.get('GAME','../BCES00081/USRDIR/EBOOT.elf'),r+'/userdata'],stdout=open(r+'/log.txt','wb'),stderr=subprocess.STDOUT,env=env); open(r+'/pid.txt','w').write(str(p.pid))
text=lambda:open(r+'/log.txt',errors='ignore').read()
def put(s):
    for _ in range(200):
        try: open(r+'/kbm.new','w').write(s); os.replace(r+'/kbm.new',r+'/kbm.txt'); return
        except OSError: time.sleep(.005)
def key(w,a=.11): put(w); time.sleep(.09); put(''); time.sleep(a)
def wait(s,l):
    t=time.time()
    while time.time()-t<l:
        if p.poll() is not None or s in text(): return
        time.sleep(.05)
    print(name,'never:',s)
def items(g):
    gui=g.r32(0xF1CA90); l=g.r32(gui+56); n=g.r32(l+20); a=g.r32(l+24)
    if not 0<n<20000: return {}
    out={}
    for w in struct.unpack('>%dI'%n,g.rd(a,4*n)):
        d=g.rd(w,176)
        if len(d)<176: continue
        u=lambda o:struct.unpack('>I',d[o:o+4])[0]; out[w]=dict(cls=u(0),ref=u(4),s=u(12),par=u(120),kids=u(108),flag=d[105],dirty=d[148])
    return out
def nm(g,w): s=g.r32(w+12); return g.rd(s+16,40).split(b'\0')[0].decode('latin1') if s else '?'
LO,HI=0xFAA790,0xFAE7C0 # the classes of menu items
def chain(g,w): # why the way up from an item is broken, or None. Lists keep their rows in an inner item that is not in the GUI's list, so each step has to be true both ways
    seen_=set()
    while True:
        d=g.rd(w,176)
        if len(d)<176: return 'unmapped %X'%w
        u=lambda o:struct.unpack('>I',d[o:o+4])[0]
        if not LO<=u(0)<HI: return 'no item any more: %X class %X'%(w,u(0))
        if not 0<u(4)<1000: return 'freed: %X refs %d'%(w,u(4))
        q=u(120)
        if not q: return None
        if w in seen_: return 'loop'
        seen_.add(w); e=g.rd(q,176)
        if len(e)<176: return 'parent unmapped %X'%q
        v,k=struct.unpack('>II',e[:8])
        if not LO<=v<HI or not 0<k<1000: return 'its parent %X is gone (now %X %X)'%(q,v,k)
        w=q
def look(g,step):
    bad={}
    for _ in range(4): # only what stands still counts: the game goes on meanwhile
        m=items(g); was=bad; bad={w:c for w,c in ((w,chain(g,w)) for w in m) if c}
        if not bad or bad==was: break
        time.sleep(.05)
    new=[w for w in bad if (w,bad[w]) not in seen]; [seen.add((w,bad[w])) for w in new]
    if new: print('%-12s %d items, %d broken, new:'%(step,len(m),len(bad)),*['%X %s class %X flag %d refs %d: %s'%(w,nm(g,w),m[w]['cls'],m[w]['flag'],m[w]['ref'],bad[w]) for w in new[:12]],sep='\n    '); sys.stdout.flush()
    elif os.environ.get('ALL'): print('%-12s %d items, %d broken'%(step,len(m),len(bad))); sys.stdout.flush()
    if os.environ.get('LEFT') and st_names is not None: # items of the pages before that are still there
        c={}
        now={nm(g,w) for w in m}; global first_; first_=first_ or now; print('   beyond the first look:',sorted(now-first_)[:60])
st_names=1; first_=None
def expand(s):
    while True:
        m=re.search(r'(\d+)\(([^()]*)\)',s)
        if not m: return s.split()
        s=s[:m.start()]+(' '+m.group(2)+' ')*int(m.group(1))+s[m.end():]
seen=set(); k=0
try:
    wait('lets the film be skipped',90); key('escape',.5); key('enter',0); wait('movie: closed',10); time.sleep(1.5); key('enter',2.5); from mem import Guest; g=Guest(name); look(g,'main menu')
    for st in expand(sys.argv[2]):
        if p.poll() is not None: break
        k+=1; w,_,n=st.partition('*')
        if w[0]=='=':
            time.sleep(.4); f=sorted(glob.glob(r+'/shots/[0-9]*.bmp')); len(f)>1 and shutil.copy(f[-2],r+'/%03d%s.bmp'%(k,w[1:])); [os.remove(x) for x in f[:-8]]; continue
        if w[0]=='~': time.sleep(float(w[1:])); look(g,'%d %s'%(k,st)); continue
        if '/' in w: put('cursor/'+w); time.sleep(.25); put('cursor/'+w+' mouse1'); time.sleep(.09); put('cursor/'+w); time.sleep(.3)
        else: [key(w) for _ in range(int(n or 1))]
        look(g,'%d %s'%(k,st)); f=sorted(glob.glob(r+'/shots/[0-9]*.bmp')); [os.remove(x) for x in f[:-8]]
finally:
    if p.poll() is not None: print(name,'had ended',p.returncode,re.findall('FATAL.*|guest stack.*',text())[:2])
    else: print(name,'alive after',k,'steps')
    put('quit'); time.sleep(.3)
    try: p.wait(12)
    except subprocess.TimeoutExpired: p.kill()
    shutil.rmtree(r+'/shots',ignore_errors=True)
