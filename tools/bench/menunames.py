# menunames.py DIR: DIR has the menu pages and packages before (.old) and after our edits (.new), from a start with KZ_MENU_DUMP=DIR. The engine finds menu items by name and hands those of one page on to the next, so a name we add must not stand on another
# page of the same menu (issue 201): the main menu's (its package and the pages that are files of their own) or the pause menu's. Prints every such name with its pages.
import re,sys,glob,os,collections
LANG=dict(Danish="da",Dutch="nl",English_UK="en",English="en",Finnish="fi",French="fr",German="de",Italian="it",Japanese="ja",Korean="ko",Norwegian="no",Polish="pl",Portuguese="pt",Russian="ru",Spanish="es",Swedish="sv",Chinese_Simplified="ch",Chinese_Traditional="zh")
def split(t,name):
    at=[m.start() for m in re.finditer('<SVML> <PAGEID name="',t)]+[len(t)]; out=collections.defaultdict(list)
    for a,b in zip(at,at[1:]): out[re.match('<SVML> <PAGEID name="([^"]*)',t[a:b]).group(1)]+=re.findall(r'<_\w+ name="([^"!]+)"',t[a:b])
    return out
menus=collections.defaultdict(lambda:collections.defaultdict(set)) # menu -> name -> pages it is on
ours=collections.defaultdict(set); count=collections.Counter()
for f in sorted(glob.glob(sys.argv[1]+'/*.new')):
    n=os.path.basename(f)[:-4]; m=re.match(r'(.*?)(?:Lumps|SVML)\+([^+]+)\+(.*)',n); lang=LANG.get(m.group(2),m.group(2)) if m else "other"; menu='pause menu of a mission' if 'IngameSP' in n or 'campaign+options' in n else 'pause menu of a match' if 'IngameMP' in n or 'online+game+options' in n else 'main menu'
    k=(lang,menu); new,old=[split(open(f[:-4]+e,'rb').read().decode('latin1'),n) for e in ('.new','.old')]; count[k]+=len(new)
    for p,names in new.items():
        for x in names: menus[k][x].add(p)
        add=[x for x in names if x not in old.get(p,())]; ours[k]|=set(add); t=sorted({x for x in add if names.count(x)>1})
        if t: print(k,p,'twice on the page:',t[:10]); count['bad']+=1
# A language's package and its pages have different folder names: what is in both counts once, by PAGEID
for k in sorted(menus):
    print(*k,count[k],'pages,',len(ours[k]),'names of ours'); hit=collections.defaultdict(list)
    for x in ours[k]:
        if len(menus[k][x])>1: hit[tuple(sorted(menus[k][x]))].append(x)
    for w,x in hit.items(): count['bad']+=1; print('   on more than one page:',sorted(x)[:12],len(x),[p.replace('kin-preparsed_menu_','') for p in w])
sys.exit(count['bad']>0)
