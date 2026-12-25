#!/usr/bin/env python3
# Cross-builds the Windows x64 game (native_play.exe + b3render.dll + SDL3.dll) on a Linux host with llvm-mingw
# (clang, x86_64-w64-mingw32), without WSL or the MSYS2 GCC toolchain that tools/native/build_win.sh runs through
# Windows interop. It writes a build.ninja into OUT and runs ninja there.
#
# The source lists and compile flags are the ones tools/native/build_win.sh and tools/render/build_win.sh use (the
# Makefile's CPPFLAGS NATIVE_FLAGS REQFLAGS NGENFLAGS and source lists, read through make), with the generated game code
# from the committed gen/native (NATIVE_FROM=bundle). -O2 without -g.
#
#   tools/native/build_win_cross.py --out <dir> --llvm-mingw <dir> --msys2 <dir with mingw64/> [-j 12] [--remix] [--renderer-only]
#
# --msys2: the unpacked MSYS2 packages mingw-w64-x86_64-sdl3-3.4.2-1 and mingw-w64-x86_64-zlib (the versions and hashes
# tools/render/README.md and tools/toolchain/msys2-packages.sha256 pin). --remix: b3render.dll with the Remix backend
# (docs/remix-backend.md; src/b3gfx/b3gfx_remix.cpp).
#
# Note: upstream builds Windows with GCC 16.2 (MSYS2). This is clang; the generated units take the Makefile's clang flags
# (the macOS build's), so the code is the same as a clang build, not byte-identical to a GCC release build.
import argparse
import os
import shlex
import subprocess
import sys

PORT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))


def mkvar(name, cxx):
    out = subprocess.run(['make', '-s', '-C', PORT, '--no-print-directory', 'NATIVE_FROM=bundle', 'CXX=' + cxx,
                          'CXXFLAGS=-O2', '--eval=b3_print_var: ; @echo $(' + name + ')', 'b3_print_var'],
                         check=True, capture_output=True, text=True).stdout
    return out.split()


def absolutise(flags):
    out = []
    for f in flags:
        if f.startswith('-I') and not os.path.isabs(f[2:]):
            f = '-I' + os.path.join(PORT, f[2:])
        out.append(f)
    return out


def objname(src):
    return src.replace('/', '_').rsplit('.', 1)[0] + '.o'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', required=True)
    ap.add_argument('--llvm-mingw', required=True)
    ap.add_argument('--msys2', required=True)
    ap.add_argument('-j', type=int, default=12)
    ap.add_argument('--remix', action='store_true')
    ap.add_argument('--renderer-only', action='store_true', help='b3render.dll and SDL3.dll only: needs neither gen/ nor src/libs/')
    ap.add_argument('--no-run', action='store_true')
    ap.add_argument('--ninja', default='ninja')
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(os.path.join(out, 'obj'), exist_ok=True)
    bindir = os.path.join(a.llvm_mingw, 'bin')
    cxx = os.path.join(bindir, 'x86_64-w64-mingw32-clang++')
    cc = os.path.join(bindir, 'x86_64-w64-mingw32-clang')
    msys = os.path.join(a.msys2, 'mingw64')
    os.environ['PATH'] = bindir + os.pathsep + os.environ['PATH']

    # the game (native_play.exe): tools/native/build_win.sh's flags and units
    game = not a.renderer_only
    chd = 'src/b3asset/chd_libchdr.c'
    gflags = srcs = []
    if game:
        gflags = absolutise(mkvar('CPPFLAGS', cxx) + mkvar('NATIVE_FLAGS', cxx) + mkvar('REQFLAGS', cxx) + ['-O2'] +
                            mkvar('NGENFLAGS', cxx) + ['-DB3_PS2_FLOAT=1', '-mno-ms-bitfields'])
        gflags += ['-I' + os.path.join(msys, 'include')]
        srcs = mkvar('NATIVE_SRC', cxx) + mkvar('HOST_SRC', cxx) + mkvar('GAMEVIEW_SRC', cxx) + ['tools/native/gameview_native.cpp']
        chd = mkvar('CHD_SRC', cxx)[0]
    version_cpp = os.path.join(out, 'version_info.cpp')
    subprocess.run([os.path.join(PORT, 'tools/release/version_info.sh'), version_cpp], check=True)
    units = sorted(f for f in os.listdir(os.path.join(PORT, 'gen/native/units')) if f.endswith('.cpp')) if game else []

    # the renderer (b3render.dll): tools/render/build_win.sh's flags and objects
    rflags = absolutise(['-std=c++20', '-O2', '-DNDEBUG', '-Wall', '-Wextra', '-ffp-contract=off', '-Iinclude',
                         '-Isrc/b3gfx']) + ['-I' + os.path.join(msys, 'include')]
    if a.remix:
        rflags += ['-DB3GFX_REMIX=1']
    rsrcs = sorted('src/b3replay/' + f for f in os.listdir(os.path.join(PORT, 'src/b3replay'))
                   if f.endswith('.cpp') and f != 'main.cpp')
    rsrcs += ['src/b3gfx/b3gfx_sdl.cpp', 'src/b3view/scene.cpp', 'src/b3view/carscene.cpp', 'src/b3view/crashscene.cpp',
              'src/b3view/sun.cpp', 'src/native/input_keys.cpp', 'src/native/input_report.cpp',
              'src/native/input_bindings.cpp', 'src/b3mod/codemod.cpp', 'src/b3mod/mods.cpp']
    rsrcs += ['src/b3settings/' + f for f in ('settings.cpp', 'safemode.cpp', 'page.cpp', 'menu.cpp')]
    rsrcs += ['src/b3report/' + f for f in ('zip.cpp', 'bug_report.cpp', 'sysinfo.cpp')]
    rsrcs += sorted('src/b3asset/' + f for f in os.listdir(os.path.join(PORT, 'src/b3asset')) if f.endswith('.cpp'))
    if a.remix:
        rsrcs += ['src/b3gfx/b3gfx_remix.cpp']

    q = shlex.quote
    L = []
    L.append('ninja_required_version = 1.10')
    L.append('gflags = ' + ' '.join(q(f) for f in gflags))
    L.append('rflags = ' + ' '.join(q(f) for f in rflags))
    L.append('rule cxx\n  command = %s $flags -c $in -o $out -MMD -MF $out.d\n  depfile = $out.d\n  deps = gcc\n  description = C++ $out' % q(cxx))
    L.append('rule cc\n  command = %s $flags -c $in -o $out -MMD -MF $out.d\n  depfile = $out.d\n  deps = gcc\n  description = C $out' % q(cc))
    L.append('rule link\n  command = %s @$out.rsp $ldflags -o $out\n  rspfile = $out.rsp\n  rspfile_content = $in\n  description = LINK $out' % q(cxx))
    L.append('rule copy\n  command = cp $in $out')
    gobjs = []

    def build(rule, src, flags_var, extra='', prefix=''):
        o = os.path.join(out, 'obj', prefix + objname(os.path.relpath(src, PORT) if os.path.isabs(src) else src))
        s = src if os.path.isabs(src) else os.path.join(PORT, src)
        L.append('build %s: %s %s\n  flags = $%s %s' % (o, rule, s, flags_var, extra))
        return o

    L.append('cflags_c = -std=gnu11 -O2 -DNDEBUG -w')
    if game:
        for s in srcs:
            extra = ''
            if s.endswith('native/vu0_aot_gen.cpp') or s.endswith('native/vu0_unit.cpp'):
                extra = '-frounding-math'
            elif s.endswith('native/script_lua.cpp'):
                extra = '-w'
            gobjs.append(build('cxx', s, 'gflags', extra, 'g_'))
        gobjs.append(build('cc', chd, 'cflags_c', '', 'g_'))
        gobjs.append(build('cxx', 'tools/native/native_play.cpp', 'gflags', '-DB3_NATIVE_FALLBACK=0', 'g_'))
        gobjs.append(build('cxx', version_cpp, 'gflags', '', 'g_'))
        for u in units:
            gobjs.append(build('cxx', 'gen/native/units/' + u, 'gflags', '', 'gen_'))
        L.append('build %s: link %s\n  ldflags = -static -O2 -Wl,--stack,16777216 -L%s -lz -lwinmm -pthread' %
                 (os.path.join(out, 'native_play.exe'), ' '.join(gobjs), q(os.path.join(msys, 'lib'))))

    robjs = [build('cxx', s, 'rflags', '', 'r_') for s in rsrcs]
    robjs.append(build('cxx', version_cpp, 'rflags', '', 'r_'))
    robjs.append(build('cxx', 'src/b3replay/main.cpp', 'rflags', '-DB3REPLAY_LIBRARY', 'rlib_'))
    robjs.append(build('cc', chd, 'cflags_c', '', 'r_'))
    sdl_static = os.path.join(msys, 'lib', 'libSDL3.a')
    L.append('build %s: link %s\n  ldflags = -shared %s -L%s -lz -static -lm -lkernel32 -luser32 -lgdi32 -lwinmm -limm32 '
             '-lole32 -loleaut32 -lversion -luuid -ladvapi32 -lsetupapi -lshell32 -ldinput8' %
             (os.path.join(out, 'b3render.dll'), ' '.join(robjs), q(sdl_static), q(os.path.join(msys, 'lib'))))
    L.append('build %s: copy %s' % (os.path.join(out, 'SDL3.dll'), os.path.join(msys, 'bin', 'SDL3.dll')))
    with open(os.path.join(out, 'build.ninja.new'), 'w') as f:
        f.write('\n'.join(L) + '\n')
    os.replace(os.path.join(out, 'build.ninja.new'), os.path.join(out, 'build.ninja'))
    if a.no_run:
        return 0
    return subprocess.run([a.ninja, '-C', out, '-j', str(a.j)]).returncode


if __name__ == '__main__':
    sys.exit(main())
