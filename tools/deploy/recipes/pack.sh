source $RECIPE/env.sh; F=$O/sp01b
python3 - <<'P'
import pathlib,os,struct
s=pathlib.Path.cwd(); f=s/'out/sp01b'
def link(p,q):
    q.parent.mkdir(parents=True,exist_ok=True)
    if q.exists():
        if p.read_bytes()==q.read_bytes(): return
        assert p.suffix=='.vtex',(p,q)
        x,y=p.read_bytes(),q.read_bytes()
        small,big=(x,y) if len(x)<len(y) else (y,x)
        i=struct.unpack_from('<I',small,24+struct.unpack_from('<H',small,14)[0])[0]
        assert small[:8]==big[:8] and big.endswith(small[i:]),(p,q)
        if len(x)>len(y): q.unlink(); os.link(p,q)  # keep the full mip chain
        return
    os.link(p,q)
def merge(d,t):
    for p in d.rglob('*'):
        if p.is_file(): link(p,t/p.relative_to(d))
merge(s/'graph/sp01b/E0',f/'E0'); merge(s/'graph/sp01b/textures',f/'textures'); merge(s/'graph/sp01b/screens',f/'screens')
for n in range(1,9):
    assert (s/f'zone{n}/sp01b/E{n}/scene/Escape_p.vsc.vsl').is_file(); merge(s/f'zone{n}/sp01b',f)
P
: > packs.log
for zones in '0 2' '3 4' '5 6' '7 8'; do set -- $zones; $H/me_pack_textures --shared "$F/textures" "$F/E$1/scene/Escape_p.vsc" "$F/E$2/scene/Escape_p.vsc" >>packs.log 2>&1; done
$H/me_pack_textures --shared "$F/textures" "$F/E1/scene/Escape_p.vsc" >>packs.log 2>&1
cp $V/eboot.bin $V/me_vita.vpk $O/
python3 -B "$RECIPE/relink.py" --tests > relink-tests.log 2>&1 || { tail -20 relink-tests.log; exit 1; }
