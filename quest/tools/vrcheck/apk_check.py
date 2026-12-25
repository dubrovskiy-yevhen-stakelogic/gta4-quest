"""Host check of an APK's packaging:
1. the native libs the Java side loads at start are present: DriverBridge System.load(libvulkan.so) + its libadrenotools
   hook libs, libSDL3 / libmain etc.;
2. every `native` method SDLActivity declares (taken from the SDLActivity.java the dex is compiled from) is in the dex
   (method name string) and in libSDL3.so's RegisterNatives tables (name string AND its JNI signature string).
usage: python -I apk_check.py SDLActivity.java APK [APK ...]"""
import re
import sys
import zipfile

REQUIRED = ['libSDL3.so', 'libc++_shared.so', 'libmain.so', 'librexruntime.so', 'librexgpu-gta4-native.so',
            'librexgpu-xenos.so', 'libopenxr_loader.so', 'libliberty_install.so',
            'libvulkan.so', 'libmain_hook.so', 'libhook_impl.so', 'libc11_threads_compat.so']
JT = {'boolean': 'Z', 'byte': 'B', 'char': 'C', 'short': 'S', 'int': 'I', 'long': 'J', 'float': 'F', 'double': 'D',
      'void': 'V', 'String': 'Ljava/lang/String;', 'Object': 'Ljava/lang/Object;', 'Surface': 'Landroid/view/Surface;'}


def jsig(t):
    t = t.strip()
    dims = t.count('[]')
    base = t.replace('[]', '').strip()
    return '[' * dims + JT.get(base, None or 'L?;')


def natives(java):
    src = open(java, encoding='utf-8').read()
    out = []
    for m in re.finditer(r'\bnative\s+([\w\[\]]+)\s+(\w+)\s*\(([^)]*)\)', src):
        ret, name, args = m.groups()
        params = [a.strip().rsplit(None, 1)[0] for a in args.split(',') if a.strip()]
        sig = '(' + ''.join(jsig(p) for p in params) + ')' + jsig(ret)
        out.append((name, sig))
    return out


def check(java, apk):
    z = zipfile.ZipFile(apk)
    names = {i.filename.split('/')[-1] for i in z.infolist() if i.filename.startswith('lib/arm64-v8a/')}
    missing = [l for l in REQUIRED if l not in names]
    dex = b''.join(z.read(n) for n in z.namelist() if re.match(r'classes\d*\.dex$', n))
    sdl = z.read('lib/arm64-v8a/libSDL3.so') if 'libSDL3.so' in names else b''
    nat = natives(java)
    no_dex = [n for n, _ in nat if n.encode() not in dex]
    no_reg = [n for n, s in nat if b'\0' + n.encode() + b'\0' not in sdl]
    no_sig = [(n, s) for n, s in nat if 'L?;' not in s and b'\0' + s.encode() + b'\0' not in sdl]
    ok = not missing and not no_dex and not no_reg and not no_sig
    print('%s %s: libs %d (missing %s); SDLActivity natives %d: not in dex %s, name not in libSDL3 %s, signature '
          'not in libSDL3 %s' % ('PASS' if ok else 'FAIL', apk, len(names), missing or '-', len(nat), no_dex or '-',
                                 no_reg or '-', no_sig or '-'))
    return ok


if __name__ == '__main__':
    java, apks = sys.argv[1], sys.argv[2:]
    print('SDLActivity natives:', ' '.join('%s%s' % x for x in natives(java)))
    for a in apks:
        if not check(java, a):
            sys.exit(1)
