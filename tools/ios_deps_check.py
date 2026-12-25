#!/usr/bin/env python3
"""Check the five third-party dylibs built for iOS against the re-targeted 469e executable and the iPhoneOS SDK (I04).

  ios_deps_check.py [--exe build/ut/ios/UnrealTournament] [--dir build/ut/ios]
                    [--sdk build/tools/ios-sdk/iPhoneOS16.5.sdk] [--tbd src/ios/shim/tbd]

For each of libSDL2-2.0.0, libopenal.1, libxmp.4, libmpg123 and libsndfile.1 (found in --dir under the file name of the
executable's load command): thin arm64 dylib, LC_BUILD_VERSION iOS minos 15.0, install name and versions against the
executable's load command, every import the executable takes from it exported, every dependency present in the SDK (a .tbd)
or among the built dylibs, every import of the dylib exported by the library its ordinal names (the SDK's .tbd files read
with their re-exported libraries), an LC_UUID, macho.py's selftest, no build-machine paths; then what each library is
built for (SDL2's UIKit, Metal, touch, audio and GameController parts; OpenAL Soft's CoreAudio backend; the three plain C
libraries depending on libSystem alone), and libUTShim.dylib's SDL2 import against the real libSDL2 and the shim's
hand-written tbd stub. A missing code signature is printed as a note, not counted (signing is a step of the app bundle).
Every check reads the files with macho.py and the .tbd text (standard library only); nothing runs. Prints one line per
check and a count; exit status 1 when one fails.
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(1, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'tools'))      # tools/macho.py (the shared folder)
import macho  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..', '..'))
MINOS = '15.0.0'
# the imports the executable takes from each library (M03), and what each was built from (build-ios-deps.sh)
LIBS = [('@rpath/libSDL2-2.0.0.dylib', 87, 'SDL 2.30.1'), ('@rpath/libopenal.1.dylib', 56, 'OpenAL Soft 1.22.2'),
        ('@rpath/libxmp.4.dylib', 13, 'libxmp 4.7.4'), ('@rpath/libmpg123.dylib', 11, 'mpg123 1.32.12'),
        ('@rpath/libsndfile.1.dylib', 3, 'libsndfile 1.2.2')]
OURS = ('@rpath/libUTShim.dylib', '@rpath/libfmod.dylib')
SDL = '@rpath/libSDL2-2.0.0.dylib'
LIBSYSTEM = '/usr/lib/libSystem.B.dylib'
FW = '/System/Library/Frameworks/%s.framework/%s'


def vt(s):
    return tuple(int(x) for x in s.split('.'))


# ---------------------------------------------------------------- the SDK's text-based stubs
class Sdk:
    """The .tbd files of an SDK, read on demand: install name -> (current, compat, exported symbols, re-exported libs)."""
    KINDS = {'symbols': ('%s',), 'weak-symbols': ('%s',), 'weak-def-symbols': ('%s',), 'thread-local-symbols': ('%s',),
             'objc-classes': ('_OBJC_CLASS_$_%s', '_OBJC_METACLASS_$_%s'), 'objc-eh-types': ('_OBJC_EHTYPE_$_%s',),
             'objc-ivars': ('_OBJC_IVAR_$_%s',)}

    def __init__(self, root, target='arm64-ios', arch='arm64'):
        self.root, self.target, self.arch = root, target, arch
        self.docs = {}; self.files = set(); self._closure = {}

    def tbd_path(self, name):
        base = name[:-len('.dylib')] if name.endswith('.dylib') else name
        return os.path.join(self.root, base.lstrip('/') + '.tbd')

    def _items(self, body):
        return [x.strip().strip('\'"') for x in body.replace('\n', ' ').split(',') if x.strip()]

    def _entries(self, text):
        """the '- ' entries of a section: [{key: [items]}]"""
        out = []
        for chunk in re.split(r'^\s*-\s+', text, flags=re.M)[1:]:
            out.append({k: self._items(v) for k, v in re.findall(r'([a-z-]+):\s*\[(.*?)\]', chunk, re.S)})
        return out

    def _ours(self, e, platform):
        if 'targets' in e:
            return self.target in e['targets']
        return 'archs' in e and self.arch in e['archs'] and platform == 'ios'

    def load(self, path):
        if path in self.files or not os.path.isfile(path):
            return
        self.files.add(path)
        text = open(path, encoding='utf-8', errors='replace').read()
        for doc in re.split(r'^--- !tapi-tbd(?:-v\d)?[ \t]*$', text, flags=re.M)[1:]:
            name = re.search(r'^install-name:\s*[\'"]?([^\'"\n]+)', doc, re.M).group(1).strip()
            cur = re.search(r'^current-version:\s*([\d.]+)', doc, re.M)
            cmp_ = re.search(r'^compatibility-version:\s*([\d.]+)', doc, re.M)
            plat = re.search(r'^platform:\s*(\S+)', doc, re.M)
            plat = plat.group(1) if plat else None
            sections = {}
            for m in re.finditer(r'^([a-z-]+):[^\n]*\n((?:[ \t-][^\n]*\n?)*)', doc, re.M):
                sections[m.group(1)] = m.group(2)
            syms, reexp = set(), []
            for sec in ('exports', 'reexports'):                 # v4 'reexports': symbols this library re-exports
                for e in self._entries(sections.get(sec, '')):
                    if not self._ours(e, plat):
                        continue
                    for k, fmts in self.KINDS.items():
                        for s in e.get(k, []):
                            syms.update(f % s for f in fmts)
                    reexp += e.get('re-exports', [])               # v3
            for e in self._entries(sections.get('reexported-libraries', '')):
                if self._ours(e, plat):
                    reexp += e.get('libraries', [])
            norm = lambda v: '.'.join((v.group(1).split('.') + ['0', '0'])[:3]) if v else '1.0.0'
            self.docs.setdefault(name, (norm(cur), norm(cmp_), syms, reexp))

    def get(self, name):
        if name not in self.docs:
            self.load(self.tbd_path(name))
        return self.docs.get(name)

    def exports(self, name, seen=None):
        """the symbols a client bound to `name` finds there: its own and those of the libraries it re-exports"""
        if name in self._closure:
            return self._closure[name]
        seen = seen if seen is not None else set()
        doc = self.get(name)
        if doc is None or name in seen:
            return set()
        seen.add(name)
        out = set(doc[2])
        for r in doc[3]:
            out |= self.exports(r, seen)
        self._closure[name] = out
        return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--exe', default=os.path.join(ROOT, 'build/ut/ios/UnrealTournament'))
    ap.add_argument('--dir', default=os.path.join(ROOT, 'build/ut/ios'))
    ap.add_argument('--sdk', default=os.path.join(ROOT, 'build/tools/ios-sdk/iPhoneOS16.5.sdk'))
    ap.add_argument('--tbd', default=os.path.join(ROOT, 'src/ios/shim/tbd'))
    a = ap.parse_args()
    res = []

    def chk(name, ok, detail):
        res.append((name, bool(ok), detail))
        print('%-4s %-62s %s' % ('ok' if ok else 'FAIL', name, detail))

    exe = macho.MachO(a.exe)
    sdk = Sdk(a.sdk)
    cmds = {d[1]: d for d in exe.dylibs}
    ords = {d[1]: i for i, d in enumerate(exe.dylibs, 1)}
    rpath_names = [n for n in cmds if n.startswith('@rpath/')]
    present = [n for n in rpath_names if os.path.isfile(os.path.join(a.dir, n[len('@rpath/'):]))]
    chk('executable: every @rpath dylib it loads is in %s' % os.path.relpath(a.dir, ROOT), present == rpath_names,
        '%d of %d: %s' % (len(present), len(rpath_names), ', '.join(n[7:] for n in present)))
    want = {n for n, _, _ in LIBS}
    chk('executable: the five third-party load commands', want <= set(cmds) and set(rpath_names) == want | set(OURS),
        '%d @rpath load commands = 5 + %s' % (len(rpath_names), ', '.join(OURS)))
    libs = {}
    for name, _, _ in LIBS:
        p = os.path.join(a.dir, name[len('@rpath/'):])
        if os.path.isfile(p):
            libs[name] = macho.MachO(p)
    built = {n: set(m.exports) for n, m in libs.items()}
    for n in OURS:
        p = os.path.join(a.dir, n[len('@rpath/'):])
        if os.path.isfile(p):
            built[n] = set(macho.MachO(p).exports)

    for name, nimp, what in LIBS:
        base = name[len('@rpath/'):]
        lib = libs.get(name)
        if lib is None:
            chk('%s: built' % base, False, 'missing'); continue
        cmd = exe.dylibs[ords[name] - 1]
        chk('%s: thin arm64 (%s)' % (base, what), len(lib.slices) == 1 and lib.arch == 'arm64' and
            lib.cputype == 0x0100000c and lib.cpusubtype & 0xff == 0,
            '%d slice(s), %s, cputype 0x%x, subtype %d' % (len(lib.slices), lib.arch, lib.cputype, lib.cpusubtype & 0xff))
        chk('%s: a dylib, two-level namespace, no undefineds' % base, lib.filetype == 6 and lib.flags & 0x80 and
            lib.flags & 0x1, 'filetype %d, flags 0x%x' % (lib.filetype, lib.flags))
        chk('%s: platform iOS, minos %s' % (base, MINOS[:-2]), lib.build and lib.build[0] == 2 and lib.build[1] == MINOS
            and lib.version_min is None, 'platform %s, minos %s, sdk %s' % lib.build[:3] if lib.build else 'none')
        chk('%s: install name = the executable\'s load command' % base, lib.id_dylib and lib.id_dylib[1] == name,
            '%s (load command %s)' % (lib.id_dylib[1] if lib.id_dylib else None, cmd[1]))
        cur, compat = lib.id_dylib[2], lib.id_dylib[3]
        chk('%s: compatibility version >= the executable\'s' % base, vt(compat) >= vt(cmd[3]),
            'compatibility %s, recorded %s' % (compat, cmd[3]))
        chk('%s: current version >= that compatibility version' % base, vt(cur) >= vt(cmd[3]) and vt(cur) >= vt(compat),
            'current %s (the executable recorded current %s)' % (cur, cmd[2]))
        chk('%s: has an LC_UUID' % base, lib.uuid, lib.uuid)
        st = macho.selftest(lib)
        chk('%s: macho.py selftest' % base, all(r[1] for r in st), '%d checks, %d failed' % (
            len(st), sum(1 for r in st if not r[1])))
        imps = sorted(i.name for i in exe.imports if i.ordinal == ords[name])
        miss = [n for n in imps if n not in lib.exports]
        chk('executable -> %s: its imports there are exported' % base, not miss and len(imps) == nimp,
            '%d of %d (M03: %d)%s' % (len(imps) - len(miss), len(imps), nimp, (', missing ' + ', '.join(miss)) if miss else ''))
        deps = [d[1] for d in lib.dylibs]
        bad = [d for d in deps if not (d in built or (d.startswith('/') and sdk.get(d)))]
        chk('%s: every dependency in the SDK or built here' % base, not bad, '%d dependencies (%d weak), %d without a '
            'tbd%s' % (len(deps), sum(1 for d in lib.dylibs if d[0] == 'LOAD_WEAK_DYLIB'), len(bad),
                       (': ' + ', '.join(bad)) if bad else ''))
        unres, weak_unres, flat = [], [], []
        for i in lib.imports:
            if i.ordinal <= 0:
                flat.append(i.name); continue
            dn = lib.dylib_name(i.ordinal)
            have = built[dn] if dn in built else sdk.exports(dn)
            if i.name not in have:
                (weak_unres if i.name in lib.weak_imports else unres).append('%s (%s)' % (i.name, dn.rsplit('/', 1)[-1]))
        chk('%s: every import exported by its dylib (SDK tbd)' % base, not unres and not flat,
            '%d imports (%d weak), %d not found%s%s' % (
                len(lib.imports), len(lib.weak_imports), len(unres) + len(weak_unres),
                (': ' + ', '.join(unres + weak_unres)) if unres or weak_unres else '',
                ('; %d flat lookups: %s' % (len(flat), ', '.join(flat))) if flat else ''))
        data = open(lib.path, 'rb').read()
        hits = [s for s in (ROOT.encode(), os.path.abspath(a.dir).encode(), b'/home/') if s in data]
        chk('%s: no build-machine paths' % base, not hits, 'repository path, build folder, /home/: %d found' % len(hits))
        if 'CODE_SIGNATURE' not in lib.linkedit:
            print('note %-62s %s' % ('%s: code signature' % base, 'none (lld signs ad hoc only for macOS and simulators; '
                                                                  'the app bundle step signs)'))
        else:
            print('note %-62s %s' % ('%s: code signature' % base, 'LC_CODE_SIGNATURE +0x%x' % lib.linkedit['CODE_SIGNATURE'][1]))

    uu = [m.uuid for m in libs.values()]
    chk('the five UUIDs differ', len(set(uu)) == len(uu) == 5, '%d distinct of %d' % (len(set(uu)), len(uu)))

    # ---- what each library is built for
    sdl = libs.get(SDL)
    if sdl:
        deps = {d[1]: d[0] for d in sdl.dylibs}
        need = ['_SDL_UIKitRunApp', '_SDL_Metal_CreateView', '_SDL_Metal_GetLayer', '_SDL_Metal_GetDrawableSize',
                '_SDL_GameControllerOpen', '_SDL_IsGameController', '_SDL_GetTouchFinger', '_SDL_GetNumTouchDevices']
        miss = [n for n in need if n not in sdl.exports]
        chk('libSDL2: exports the UIKit entry, Metal, controller, touch API', not miss, '%d of %d%s' % (
            len(need) - len(miss), len(need), (', missing ' + ', '.join(miss)) if miss else ''))
        mains = sorted(n for n in sdl.exports if n in ('_main', '_SDL_main') or 'SDLmain' in n)
        chk('libSDL2: no SDLmain inside (the shim is the entry)', not mains, 'exported main-like names: %s' % (
            ', '.join(mains) or 'none'))
        fws = {'UIKit': 'LOAD_DYLIB', 'Metal': 'LOAD_DYLIB', 'QuartzCore': 'LOAD_DYLIB', 'CoreAudio': 'LOAD_DYLIB',
               'AudioToolbox': 'LOAD_DYLIB', 'AVFoundation': 'LOAD_DYLIB', 'GameController': 'LOAD_WEAK_DYLIB',
               'CoreHaptics': 'LOAD_WEAK_DYLIB', 'CoreMotion': 'LOAD_DYLIB'}
        got = ['%s%s' % (f, ' (weak)' if deps.get(FW % (f, f)) == 'LOAD_WEAK_DYLIB' else '') for f in fws
               if deps.get(FW % (f, f)) == fws[f]]
        chk('libSDL2: links UIKit, Metal, audio, GameController frameworks', len(got) == len(fws), ', '.join(got))
        gles = [d for d in deps if 'OpenGLES' in d or 'GLKit' in d]
        chk('libSDL2: no OpenGL ES', not gles, '%d OpenGL ES dependencies' % len(gles))
        classes = {c[0]: c for c in sdl.objc_classes()}
        need_cls = ['SDLUIKitDelegate', 'SDL_uikitview', 'SDL_uikitmetalview', 'SDL_uikitviewcontroller']
        chk('libSDL2: UIKit classes (app delegate, view, Metal view)', all(c in classes for c in need_cls),
            '%d classes; %s' % (len(classes), ', '.join(c for c in need_cls if c in classes)))
        sels = {s for c in classes.values() for ml in (c[3], c[4]) for s, _, _ in ml}
        touch = ['touchesBegan:withEvent:', 'touchesMoved:withEvent:', 'touchesEnded:withEvent:',
                 'touchesCancelled:withEvent:']
        tv = classes.get('SDL_uikitview')
        tsel = {s for s, _, _ in tv[3]} if tv else set()
        chk('libSDL2: SDL_uikitview takes touches', all(t in tsel for t in touch), '%d of %d touch methods' % (
            sum(t in tsel for t in touch), len(touch)))
        gc = sorted(i.name for i in sdl.imports if sdl.dylib_name(i.ordinal) == FW % ('GameController', 'GameController'))
        chk('libSDL2: binds GCController from GameController (MFi, Xbox, PlayStation pads)',
            '_OBJC_CLASS_$_GCController' in gc, '%d GameController imports' % len(gc))
        lay = '_OBJC_CLASS_$_CAMetalLayer' in {i.name for i in sdl.imports}
        chk('libSDL2: binds CAMetalLayer (Metal view)', lay and 'layerClass' in sels, 'CAMetalLayer import %s, '
            '+layerClass %s' % (lay, 'layerClass' in sels))
        au = {i.name for i in sdl.imports} & {'_AudioQueueNewOutput', '_AudioQueueStart'}
        chk('libSDL2: CoreAudio playback through AudioQueue', len(au) == 2, ', '.join(sorted(au)))
    al = libs.get('@rpath/libopenal.1.dylib')
    if al:
        imp = {i.name: al.dylib_name(i.ordinal) for i in al.imports}
        need = ['_AudioComponentFindNext', '_AudioComponentInstanceNew', '_AudioOutputUnitStart', '_AudioUnitSetProperty']
        chk('libopenal: the CoreAudio backend (RemoteIO audio unit)', all(n in imp for n in need),
            '%d of %d AudioToolbox calls bound' % (sum(n in imp for n in need), len(need)))
        efx = ['_alGenEffects', '_alGenAuxiliaryEffectSlots', '_alGenFilters', '_alcGetProcAddress']
        chk('libopenal: EFX exported', all(n in al.exports for n in efx), '%d of %d' % (
            sum(n in al.exports for n in efx), len(efx)))
    for name in ('@rpath/libxmp.4.dylib', '@rpath/libmpg123.dylib', '@rpath/libsndfile.1.dylib'):
        m = libs.get(name)
        if m:
            deps = [d[1] for d in m.dylibs]
            chk('%s: depends on libSystem alone (no codec libraries)' % name[7:], deps == [LIBSYSTEM], ', '.join(deps))

    # ---- the shim's SDL2 import against the real library and its own tbd stub
    sp = os.path.join(a.dir, 'libUTShim.dylib')
    if sdl and os.path.isfile(sp):
        shim = macho.MachO(sp)
        sc = [d for d in shim.dylibs if d[1] == SDL]
        so = [i for i, d in enumerate(shim.dylibs, 1) if d[1] == SDL]
        simps = sorted(i.name for i in shim.imports if so and i.ordinal == so[0])
        chk('libUTShim -> libSDL2: _SDL_UIKitRunApp now exported by the real library',
            simps == ['_SDL_UIKitRunApp'] and all(n in sdl.exports for n in simps),
            '%d import(s) at ordinal %s: %s' % (len(simps), so[0] if so else None, ', '.join(simps)))
        if sc:
            chk('libUTShim -> libSDL2: versions', vt(sdl.id_dylib[3]) >= vt(sc[0][3]) and vt(sdl.id_dylib[2]) >= vt(sc[0][3]),
                'shim records current %s, compatibility %s; libSDL2 is %s (%s)' % (sc[0][2], sc[0][3], sdl.id_dylib[2],
                                                                                     sdl.id_dylib[3]))
        tp = os.path.join(a.tbd, 'libSDL2.tbd')
        if os.path.isfile(tp):
            st = Sdk(a.tbd, target='arm64-ios'); st.load(tp)
            doc = st.docs.get(SDL)
            ok = doc and doc[0] == sdl.id_dylib[2] and doc[1] == sdl.id_dylib[3] and doc[2] <= set(sdl.exports)
            chk('shim tbd libSDL2.tbd agrees with the real libSDL2', ok, 'tbd %s current %s compat %s, %d symbol(s) '
                'exported by the dylib' % (SDL if doc else None, doc[0] if doc else '-', doc[1] if doc else '-',
                                           len(doc[2] & set(sdl.exports)) if doc else 0))

    bad = sum(1 for r in res if not r[1])
    print('ios_deps_check: %d checks, %d failed' % (len(res), bad))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
