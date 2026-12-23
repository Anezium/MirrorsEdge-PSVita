"""Link the tools that read LZO textures of the PC game. The host build has no LZO."""
import shlex,subprocess as sp,pathlib as p,os
s=p.Path.cwd()
h=s.parent/'host'
dep=os.environ['DATA_ROOT']+'/deps/usr'
def commands(target):
 return sp.check_output(['ninja','-C',h,'-t','commands',target],encoding='utf8').splitlines()
def run(cmd):
 print(shlex.join(cmd),flush=True)
 sp.run(cmd,cwd=h,check=True)
out=s/'lzo'
out.mkdir(exist_ok=True)
obj=str(out/'texture.o')
cmd=shlex.split(next(c for c in commands('me_sp01_cook') if '/src/core/texture.cpp ' in c+' ' and ' -c ' in c))
run(cmd[:cmd.index('-MD')]+['-I'+dep+'/include','-DME_TEXTURE_LZO','-o',obj,'-c',cmd[-1]])
for target in ['me_sp01_cook','me_cook_scene','me_cook_characters','me_cook_ui','amr_unit_tests']:
 cmd=shlex.split(commands(target)[-1])[2:-2]
 cmd[cmd.index('-o')+1]=str(out/target)
 cmd.insert(cmd.index('libamr_core.a'),obj)
 run(cmd+[dep+'/lib/x86_64-linux-gnu/liblzo2.a'])
for name in ['amr_scene_lod_build','me_pack_textures','me_cook_audio','amr_body_cook','me_cook_collision']:
 (out/name).symlink_to(h/name)
