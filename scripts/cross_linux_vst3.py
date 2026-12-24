"""Reuse the CMake-generated SDK source list from cross_windows.sh x86_64."""
from pathlib import Path
import subprocess,sys,os,re,shlex
arch=sys.argv[1]
assert arch in ('x86_64','aarch64')
d=Path('build/w-x86_64')
sdk=d/'cpm/vst3sdk'
files=[]
for target in ('base-sdk-vst3','openutau-vst-bridge_vst3-clap-wrapper-vst3-lib'):
    invocation=(d/'CMakeFiles'/(target+'.dir')/'link.txt').read_text()
    for f in re.findall(r'\.dir/([^"]+?\.cpp)\.obj',invocation):
        f=f.replace('main/dllmain.cpp','main/linuxmain.cpp').replace('/os/windows.cpp','/os/linux.cpp')
        files.append(str(d/f) if f.startswith('cpm/') else f)
assert len(files)>20
# Linux filesystem::path uses native UTF-8; avoid the C++20 char8_t return type.
helper=Path('libs/clap-wrapper/src/detail/os/linux.cpp')
compat=Path('build/l-'+arch)/'linux.cpp'
compat.write_text(helper.read_text().replace('.u8string()', '.string()'))
files[files.index(str(helper))]=str(compat)
files += ['libs/clap-wrapper/src/'+s+'.cpp' for s in ('wrapasvst3_export_entry','detail/shared/sha1','detail/shared/util','detail/clap/fsutil','clap_proxy')]
fs=Path('libs/clap-wrapper/src/detail/clap/fsutil.cpp')
fscompat=compat.with_name('fsutil.cpp')
fscompat.write_text(fs.read_text().replace('.u8string()', '.string()'))
files[files.index(str(fs))]=str(fscompat)
args=shlex.split(Path('scripts/cross_linux_clap.sh').read_text().split(' c++ ',1)[1].split(' -o ')[0].replace('\\\n',' ').replace('$arch',arch))
src=next(x for x in args if x.startswith('src/{'))
args.remove(src)
files.extend('src/'+x+'.cpp' for x in src[5:-5].split(','))
out=Path('build/l-'+arch)/'OpenUtau Bridge.so'
subprocess.run([os.getenv('ZIG','build/zigpkg/ziglang/zig'),'c++',*args,'-DCLAP_WRAPPER_BUILD_FOR_VST3=1','-DLIN=1','-DCLAP_WRAPPER_VERSION="0.16.0"','-Ilibs/clap-wrapper/src/detail/clap','-Ilibs/clap-wrapper/src/detail/os','-DRELEASE=1','-I'+str(sdk),'-I'+str(sdk/'public.sdk'),'-I'+str(sdk/'pluginterfaces'),'-Ilibs/clap-wrapper/libs/psl','-Ilibs/clap-wrapper/libs/fmt','-Ilibs/clap-wrapper/src',*files,'-ldl','-o',str(out)],check=True)
