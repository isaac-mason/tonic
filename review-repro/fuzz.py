import random,subprocess,sys,os,time,struct
T,seed,secs,nopre=sys.argv[1],int(sys.argv[2]),float(sys.argv[3]),int(sys.argv[4]); random.seed(seed)
A=[b'''1 DIALOGEX 0, 0, 200, 100, 5
STYLE 0x10L | WS_X
EXSTYLE 2
CAPTION "cap\\x41"
MENU 7
CLASS "c"
LANGUAGE 9,1
FONT 8, "MS Shell Dlg", 400, 0, 1
BEGIN
 PUSHBUTTON "OK", 1, 10,10,50,14
 CONTROL "x", 2, "static", 0x50000000L, 1,2,3,4, 5, 6 { 1, 2L, "abc", L"def" }
 EDITTEXT 3, 1,1,1,1
 ICON 5, 6, 1, 1
END
''',b'''2 MENU
BEGIN
 POPUP "&File"
 BEGIN
  MENUITEM "a\\tb", 1, CHECKED, GRAYED
  MENUITEM SEPARATOR
 END
END
3 MENUEX { POPUP "a", 1, 2, 3, 4 { MENUITEM "b", 3 } }
''',b'''STRINGTABLE
LANGUAGE 7, 1
BEGIN
 1 "hello\\n" 2, L"wide\\x1234"
 17 "a""b"
END
''',b'''1 VERSIONINFO
FILEVERSION 1,2,3,4
PRODUCTVERSION 1,2
FILEFLAGSMASK 0x3fL
FILETYPE 1
{ BLOCK "StringFileInfo" { BLOCK "040904b0" { VALUE "a", "b" "c", 1L } } BLOCK "VarFileInfo" { VALUE "Translation", 0x409, 1200 } }
''',b'''1 ACCELERATORS { "^C", 1  VK_F1, 2, VIRTKEY, ALT, SHIFT  65, 3, ASCII NOINVERT }
2 RCDATA { "abc", L"d", 0x1234, 99999L, (1+2)*3, ~4, -5 }
NAME 256 { 1 }
''',b'''#pragma code_page(65001)
1 ICON "i.ico"
2 BITMAP "b.bmp"
3 CURSOR i.ico
4 FONT "s.rc"
5 24 "s.rc"
6 DLGINIT { 1,2 }
7 TOOLBAR 16, 15 { BUTTON 1 SEPARATOR BUTTON 2 }
#line 5 "x\\"y"
8 RCDATA "b.bmp"
''']
TOK=[b'"',b'L"',b'\\',b'\\x',b'\xff',b'\x00',b'\x1a',b'{',b'}',b'BEGIN',b'END',b',',b'(',b')',b'~',b'-',b'|',b'NOT ',b'0x',b'4294967296',b'65536',b'#pragma code_page(1252)\n',b'#pragma code_page(65001)\n',b'#pragma code_page(',b'#line 1 "',b'#line 99999999999999999999 "a"\n',b'\r',b'\n',b'\xef\xbb\xbf',b'\xff\xfe',b'\xc3',b'/*',b'*/',b'//',b'LANGUAGE ',b'\t',b'\x7f',b'\xe2\x80']
ico=struct.pack('<HHH',0,1,1)+struct.pack('<BBBBHHII',16,16,0,0,1,32,40,22)+struct.pack('<IiiHHIIiiII',40,16,32,1,32,0,0,0,0,0,0)
bmp=b'BM'+struct.pack('<IHHI',58,0,0,54)+struct.pack('<IiiHHIIiiII',40,1,1,1,24,0,4,0,0,0,0)+b'abcd'
def mut(b):
    b=bytearray(b)
    for _ in range(random.randint(1,4)):
        k=random.random(); i=random.randrange(len(b)+1)
        if k<.35: b[i:i]=random.choice(TOK)
        elif k<.6: j=min(len(b),i+random.randint(1,20)); del b[i:j]
        elif k<.8 and i<len(b): b[i]=random.randrange(256)
        else: j=random.randrange(len(b)+1); b[i:i]=b[j:j+random.randint(1,30)]
        if not b: b=bytearray(b' ')
    return bytes(b)
d="f%d"%seed; os.makedirs(d,exist_ok=True); os.chdir(d); open("s.rc","wb").write(b"xx")
n=0; t=time.time(); kinds={}; slow=0
while time.time()-t<secs:
    s=mut(random.choice(A)); open("in.rc","wb").write(s)
    open("i.ico","wb").write(mut(ico)); open("b.bmp","wb").write(mut(bmp))
    try: r=subprocess.run([T,"rc"]+(["/:no-preprocess"] if nopre else [])+["/:output-format","coff","/fo","o.obj","in.rc"],capture_output=True,timeout=8); c=r.returncode; e=r.stderr
    except subprocess.TimeoutExpired: c="hang"; e=b""
    n+=1
    if c not in (0,1) or b"Stack dump" in e:
        kinds[c]=kinds.get(c,0)+1; b="../crash/%d_%d_%s"%(seed,n,c); open(b+".rc","wb").write(s); open(b+".ico","wb").write(open("i.ico","rb").read()); open(b+".bmp","wb").write(open("b.bmp","rb").read()); open(b+".err","wb").write(e)
print(seed,n,"runs",kinds)
