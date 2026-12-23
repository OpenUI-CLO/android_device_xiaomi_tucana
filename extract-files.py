#!/usr/bin/env python3
"""OpenUI, tucana: extrae de la MIUI R los ficheros de proprietary-files.txt y genera con ellos
vendor/xiaomi/tucana (repo privado, nunca se publica): proprietary/, Android.bp, tucana-vendor.mk y
SHA256SUMS.

Uso (desde cualquier sitio):
    python3 -I device/xiaomi/tucana/extract-files.py <ROM extraida> [<destino>]
<ROM extraida> es el directorio que contiene vendor/ (por ejemplo ~/openui/miui/V13.0.2.0.RFDMIXM).
<destino> es vendor/xiaomi/tucana del arbol si no se da.

Formato de proprietary-files.txt: una ruta por linea, relativa a la ROM; '#' comenta.
    vendor/lib64/egl/libEGL_adreno.so;SYMLINK=vendor/lib64/libEGL_adreno.so
- vendor/lib*/[subdir/]X.so: modulo cc_prebuilt_library_shared "X" (las dos arquitecturas, si estan),
  con sus NEEDED como shared_libs: Soong comprueba al compilar que todos existen en el vendor de A16 y
  que no queda ningun simbolo sin resolver. Sin VNDK.
- ;SYMLINK=ruta[,ruta]: enlaces instalados que apuntan al fichero (install_symlink).
- vendor/bin/[subdir/]X, si es un ELF de 64 bits: modulo cc_prebuilt_binary "X", con sus NEEDED como
  shared_libs, igual que las bibliotecas. El build rechaza los ELF en PRODUCT_COPY_FILES.
- vendor/lib/rfsa/<subdir>/X (ficheros que el DSP pide por FastRPC, sean datos o .so de Hexagon): modulo
  prebuilt_rfsa "tucana_rfsa_<subdir>_X", que instala en /vendor/lib/rfsa/<subdir>/X. Va antes que la
  regla de las bibliotecas: una .so de Hexagon no es una biblioteca de Android, y como ELF tampoco puede ir
  en PRODUCT_COPY_FILES.
- cualquier otra ruta de vendor/: se copia tal cual con PRODUCT_COPY_FILES.
Lo generado en el destino se rehace entero en cada pasada; prebuilt/ y LEEME.md no se tocan.
"""
import hashlib
import os
import re
import shutil
import subprocess
import sys

AQUI = os.path.dirname(os.path.abspath(__file__))
ARBOL = os.path.abspath(os.path.join(AQUI, '..', '..', '..'))
READELF = os.path.join(ARBOL, 'prebuilts/clang/host/linux-x86/clang-r522817/bin/llvm-readelf')
LISTA = os.path.join(AQUI, 'proprietary-files.txt')
LIB = re.compile(r'^vendor/(lib|lib64)/(?:(.+)/)?([^/]+)\.so$')
BIN = re.compile(r'^vendor/bin/(?:(.+)/)?([^/]+)$')
RFSA = re.compile(r'^vendor/lib/rfsa/([^/]+)/([^/]+)$')
ARQ = {'lib': 'android_arm', 'lib64': 'android_arm64'}


def dinamica(fichero):
    """SONAME y NEEDED de un ELF."""
    sal = subprocess.run([READELF, '-d', fichero], check=True, capture_output=True, text=True).stdout
    soname = re.search(r'\(SONAME\).*\[(.+)\]', sal)
    return (soname.group(1) if soname else None), re.findall(r'\(NEEDED\).*\[(.+)\]', sal)


def es_elf64(fichero):
    """None si no es ELF; si lo es, True para ELF64."""
    with open(fichero, 'rb') as f:
        cabecera = f.read(5)
    if cabecera[:4] != b'\x7fELF':
        return None
    return cabecera[4] == 2


def lista_bp(nombres):
    return '[' + ', '.join('"%s"' % n for n in nombres) + ']'


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    rom = os.path.abspath(os.path.expanduser(sys.argv[1]))
    dest = os.path.abspath(sys.argv[2]) if len(sys.argv) == 3 else os.path.join(ARBOL, 'vendor/xiaomi/tucana')
    if not os.path.isdir(os.path.join(rom, 'vendor')):
        sys.exit('no hay vendor/ en ' + rom)
    if not os.path.isfile(os.path.join(dest, 'LEEME.md')):
        sys.exit('el destino no parece vendor/xiaomi/tucana: ' + dest)

    entradas = []
    for n, linea in enumerate(open(LISTA, encoding='utf-8'), 1):
        linea = linea.split('#', 1)[0].strip()
        if not linea:
            continue
        ruta_raw, *opciones = linea.split(';')
        if ':' in ruta_raw:
            src_ruta, ruta = ruta_raw.split(':', 1)
        else:
            src_ruta, ruta = ruta_raw, ruta_raw
        enlaces = []
        for o in opciones:
            if not o.startswith('SYMLINK='):
                sys.exit('%s:%d: opcion desconocida %r' % (LISTA, n, o))
            enlaces += o[len('SYMLINK='):].split(',')
        if not src_ruta.startswith('vendor/') or not ruta.startswith('vendor/') or '..' in src_ruta or '..' in ruta or any(not e.startswith('vendor/') or '..' in e for e in enlaces):
            sys.exit('%s:%d: solo rutas dentro de vendor/' % (LISTA, n))
        entradas.append((src_ruta, ruta, enlaces))
    if len({r for _, r, _ in entradas}) != len(entradas):
        sys.exit('rutas repetidas en ' + LISTA)

    # Solo se borra lo que este script genera.
    prop = os.path.join(dest, 'proprietary')
    if os.path.isdir(prop):
        shutil.rmtree(prop)
    libs, bins, rfsa, copias, sumas = {}, {}, [], [], []
    for src_ruta, ruta, enlaces in entradas:
        origen = os.path.join(rom, src_ruta)
        if os.path.islink(origen) or not os.path.isfile(origen):
            sys.exit('no es un fichero regular en la ROM: ' + src_ruta)
        copia = os.path.join(prop, ruta)
        os.makedirs(os.path.dirname(copia), exist_ok=True)
        shutil.copyfile(origen, copia)
        os.chmod(copia, 0o644)
        sumas.append('%s  proprietary/%s' % (hashlib.sha256(open(copia, 'rb').read()).hexdigest(), ruta))
        r = RFSA.match(ruta)
        if r:
            if enlaces:
                sys.exit('SYMLINK solo vale para bibliotecas: ' + ruta)
            rfsa.append((ruta,) + r.groups())
            continue
        m = LIB.match(ruta)
        b = BIN.match(ruta)
        if b and es_elf64(copia) is not None:
            if enlaces:
                sys.exit('SYMLINK solo vale para bibliotecas: ' + ruta)
            if not es_elf64(copia):
                sys.exit('%s: solo binarios de 64 bits' % ruta)
            subdir, nombre = b.groups()
            if nombre in bins or nombre in libs:
                sys.exit('%s: nombre de modulo repetido' % ruta)
            bins[nombre] = (ruta, subdir, [d[:-3] for d in dinamica(copia)[1]])
            continue
        if not m:
            if enlaces:
                sys.exit('SYMLINK solo vale para bibliotecas: ' + ruta)
            copias.append(ruta)
            continue
        libdir, subdir, nombre = m.groups()
        soname, needed = dinamica(copia)
        check_elf = True
        if soname is None and not needed:
            check_elf = False
        elif soname != nombre + '.so':
            sys.exit('%s: SONAME %r no coincide con el nombre del fichero' % (ruta, soname))
        lib = libs.setdefault(nombre, {'subdir': subdir, 'arq': {}, 'enlaces': [], 'check_elf': check_elf})
        if lib['subdir'] != subdir:
            sys.exit('%s: subdirectorio distinto entre arquitecturas' % nombre)
        lib['arq'][libdir] = (ruta, [d[:-3] for d in needed])
        lib['enlaces'] += [(libdir, e) for e in enlaces]

    bp = ['// Generado por device/xiaomi/tucana/extract-files.py a partir de proprietary-files.txt. No editar.', '']
    paquetes = []
    for nombre in sorted(libs):
        lib = libs[nombre]
        bp += ['cc_prebuilt_library_shared {', '    name: "%s",' % nombre, '    owner: "xiaomi",', '    vendor: true,',
               '    strip: {', '        none: true,', '    },']
        if not lib['check_elf']:
            bp.append('    check_elf_files: false,')
        bp.append('    target: {')
        for libdir in sorted(lib['arq']):
            ruta, deps = lib['arq'][libdir]
            bp += ['        %s: {' % ARQ[libdir], '            srcs: ["proprietary/%s"],' % ruta,
                   '            shared_libs: %s,' % lista_bp(deps), '        },']
        bp += ['    },', '    compile_multilib: "%s",' % ('both' if len(lib['arq']) == 2 else '64' if 'lib64' in lib['arq'] else '32')]
        if lib['subdir']:
            bp.append('    relative_install_path: "%s",' % lib['subdir'])
        bp += ['}', '']
        paquetes.append(nombre)
        for libdir, enlace in lib['enlaces']:
            mod = '%s_symlink_%s' % (nombre, os.path.dirname(enlace).replace('vendor/', '').replace('/', '_'))
            bp += ['install_symlink {', '    name: "%s",' % mod, '    vendor: true,',
                   '    installed_location: "%s",' % enlace[len('vendor/'):],
                   '    symlink_target: "/%s",' % lib['arq'][libdir][0], '}', '']
            paquetes.append(mod)
    for nombre in sorted(bins):
        ruta, subdir, deps = bins[nombre]
        bp += ['cc_prebuilt_binary {', '    name: "%s",' % nombre, '    owner: "xiaomi",', '    vendor: true,',
               '    strip: {', '        none: true,', '    },', '    target: {', '        android_arm64: {',
               '            srcs: ["proprietary/%s"],' % ruta, '            shared_libs: %s,' % lista_bp(deps),
               '        },', '    },', '    compile_multilib: "first",']
        if subdir:
            bp.append('    relative_install_path: "%s",' % subdir)
        bp += ['}', '']
        paquetes.append(nombre)
    for ruta, subdir, fichero in sorted(rfsa):
        nombre = 'tucana_rfsa_%s_%s' % (subdir, fichero)
        bp += ['prebuilt_rfsa {', '    name: "%s",' % nombre, '    owner: "xiaomi",', '    vendor: true,',
               '    src: "proprietary/%s",' % ruta, '    filename: "%s",' % fichero,
               '    relative_install_path: "%s",' % subdir, '}', '']
        paquetes.append(nombre)

    mk =['# Generado por device/xiaomi/tucana/extract-files.py a partir de proprietary-files.txt. No editar.', '',
          'PRODUCT_PACKAGES += \\'] + ['    %s \\' % p for p in paquetes[:-1]] + ['    %s' % paquetes[-1], '']
    if copias:
        lineas = ['    vendor/xiaomi/tucana/proprietary/%s:$(TARGET_COPY_OUT_VENDOR)/%s' % (c, c[len('vendor/'):]) for c in copias]
        mk += ['PRODUCT_COPY_FILES += \\'] + [l + ' \\' for l in lineas[:-1]] + [lineas[-1], '']
    for nombre, texto in (('Android.bp', bp), ('tucana-vendor.mk', mk), ('SHA256SUMS', sorted(sumas) + [''])):
        with open(os.path.join(dest, nombre), 'w', encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(texto))
    print('%d ficheros: %d bibliotecas (%d modulos), %d binarios, %d de rfsa, %d copias, %d enlaces' % (
        len(entradas), sum(len(l['arq']) for l in libs.values()), len(libs), len(bins), len(rfsa), len(copias),
        sum(len(l['enlaces']) for l in libs.values())))


if __name__ == '__main__':
    main()
