#!/usr/bin/env python3
"""Takes the files of proprietary-files.txt from an extracted stock ROM (MIUI, Android 11) and
generates vendor/xiaomi/tucana with them: proprietary/, Android.bp, tucana-vendor.mk and SHA256SUMS.

Use (from any directory):
    python3 -I device/xiaomi/tucana/extract-files.py <extracted ROM> [<target>] [<name>=<directory>...]

The entries with SOURCE=<name> come from that directory, laid out like the ROM (vendor/lib64/...).
Without it, they come from the ROM too.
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
PATCHELF = '/usr/bin/patchelf'
LISTA = os.path.join(AQUI, 'proprietary-files.txt')
RAICES = ('vendor/', 'system_ext/', 'system/')
LIB = re.compile(r'^(vendor|system_ext|system)/(lib|lib64)/(?:(.+)/)?([^/]+)\.so$')
BIN = re.compile(r'^(vendor|system_ext|system)/bin/(?:(.+)/)?([^/]+)$')
RFSA = re.compile(r'^vendor/lib/rfsa/([^/]+)/([^/]+)$')
APK = re.compile(r'^(vendor|system_ext|system)/(app|priv-app)/([^/]+)/([^/]+)\.apk$')
JAR = re.compile(r'^(vendor|system_ext|system)/framework/([^/]+)\.jar$')
ARQ = {'lib': 'android_arm', 'lib64': 'android_arm64'}
COPY_OUT = {
    'vendor': '$(TARGET_COPY_OUT_VENDOR)',
    'system_ext': '$(TARGET_COPY_OUT_SYSTEM_EXT)',
    'system': '$(TARGET_COPY_OUT_SYSTEM)',
}
MAKE_LIBS = {'libjson'}
CABECERA_MK = '# Generado por device/xiaomi/tucana/extract-files.py a partir de proprietary-files.txt. No editar.'


def prop_particion(part):
    if part == 'vendor':
        return ['    vendor: true,']
    if part == 'system_ext':
        return ['    system_ext_specific: true,']
    return []


def resolver_origen(rom, src_ruta):
    p = os.path.join(rom, src_ruta)
    if os.path.lexists(p):
        return p
    if src_ruta.startswith(('system_ext/', 'product/')):
        p2 = os.path.join(rom, 'system', 'system', src_ruta)
        if os.path.lexists(p2):
            return p2
    if src_ruta.startswith('system/'):
        p2 = os.path.join(rom, 'system', src_ruta)
        if os.path.lexists(p2):
            return p2
    return p


def dinamica(fichero):
    """SONAME and NEEDED of an ELF."""
    sal = subprocess.run([READELF, '-d', fichero], check=True, capture_output=True, text=True).stdout
    soname = re.search(r'\(SONAME\).*\[(.+)\]', sal)
    return (soname.group(1) if soname else None), re.findall(r'\(NEEDED\).*\[(.+)\]', sal)


def es_elf64(fichero):
    """None if it is not an ELF; otherwise, True for ELF64."""
    with open(fichero, 'rb') as f:
        cabecera = f.read(5)
    if cabecera[:4] != b'\x7fELF':
        return None
    return cabecera[4] == 2


def preparar_destino(dest):
    """Files that are not in the list are deleted from the target: only accept an empty directory or
    one this script generated, known by the header of its tucana-vendor.mk."""
    marca = os.path.join(dest, 'tucana-vendor.mk')
    if os.path.isfile(marca):
        with open(marca, encoding='utf-8') as f:
            if 'device/xiaomi/tucana/extract-files.py' in f.readline():
                return
    elif not os.path.lexists(dest) or (os.path.isdir(dest) and set(os.listdir(dest)) <= {'.git'}):
        os.makedirs(dest, exist_ok=True)
        # Written first, so that an interrupted run can be repeated.
        with open(marca, 'w', encoding='utf-8', newline='\n') as f:
            f.write(CABECERA_MK + '\n')
        return
    sys.exit('el destino no esta vacio ni lo ha generado este script: ' + dest)


def lista_bp(nombres):
    return '[' + ', '.join('"%s"' % n for n in nombres) + ']'


def main():
    fuentes = dict(a.split('=', 1) for a in sys.argv[1:] if '=' in a)
    args = [a for a in sys.argv[1:] if '=' not in a]
    if len(args) not in (1, 2):
        sys.exit(__doc__)
    rom = os.path.abspath(os.path.expanduser(args[0]))
    fuentes = {n: os.path.abspath(os.path.expanduser(d)) for n, d in fuentes.items()}
    dest = os.path.abspath(args[1]) if len(args) == 2 else os.path.join(ARBOL, 'vendor/xiaomi/tucana')
    if not os.path.isdir(os.path.join(rom, 'vendor')):
        sys.exit('no hay vendor/ en ' + rom)

    entradas, usadas = [], set()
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
        sufijo = ''
        add_needed = []
        base = rom
        for o in opciones:
            if o.startswith('SYMLINK='):
                enlaces += o[len('SYMLINK='):].split(',')
            elif o.startswith('MODULE_SUFFIX='):
                sufijo = o[len('MODULE_SUFFIX='):]
            elif o.startswith('ADD_NEEDED='):
                add_needed += o[len('ADD_NEEDED='):].split(',')
            elif o.startswith('SOURCE='):
                usadas.add(o[len('SOURCE='):])
                base = fuentes.get(o[len('SOURCE='):], rom)
            else:
                sys.exit('%s:%d: opcion desconocida %r' % (LISTA, n, o))
        if (not src_ruta.startswith(RAICES) or not ruta.startswith(RAICES)
                or '..' in src_ruta or '..' in ruta
                or any(not e.startswith(RAICES) or '..' in e for e in enlaces)):
            sys.exit('%s:%d: ruta fuera de vendor/system_ext/system' % (LISTA, n))
        entradas.append((base, src_ruta, ruta, enlaces, sufijo, add_needed))
    if set(fuentes) - usadas:
        sys.exit('fuentes que la lista no usa: ' + ' '.join(sorted(set(fuentes) - usadas)))
    if len({r for _, _, r, _, _, _ in entradas}) != len(entradas):
        sys.exit('rutas repetidas en ' + LISTA)
    preparar_destino(dest)

    # Only what is in neither camera-vendor.mk nor proprietary-files.txt is deleted; the rest keeps its mtime.
    prop = os.path.join(dest, 'proprietary')
    keep_paths = {os.path.normpath(os.path.join(prop, r)) for _, _, r, _, _, _ in entradas}
    cam_mk = os.path.join(dest, 'camera-vendor.mk')
    if os.path.isfile(cam_mk):
        for m_cam in re.finditer(r'vendor/xiaomi/tucana/(proprietary/\S+?):', open(cam_mk, encoding='utf-8').read()):
            keep_paths.add(os.path.normpath(os.path.join(dest, m_cam.group(1))))
    if os.path.isdir(prop):
        for root_dir, dirs, files in os.walk(prop, topdown=False):
            for fn in files:
                fp = os.path.normpath(os.path.join(root_dir, fn))
                if fp not in keep_paths:
                    os.remove(fp)
            for dn in dirs:
                dp = os.path.join(root_dir, dn)
                if not os.listdir(dp):
                    os.rmdir(dp)

    libs, bins, rfsa, apks, jars, copias, sumas = {}, {}, [], {}, {}, [], []
    sufijos_por_part = {}
    for base, src_ruta, ruta, enlaces, sufijo, add_needed in entradas:
        origen = resolver_origen(base, src_ruta)
        if os.path.islink(origen) or not os.path.isfile(origen):
            sys.exit('no es un fichero regular en %s: %s' % (base, src_ruta))
        copia = os.path.join(prop, ruta)
        os.makedirs(os.path.dirname(copia), exist_ok=True)
        copia_tmp = copia + '.tmp'
        shutil.copyfile(origen, copia_tmp)
        os.chmod(copia_tmp, 0o644)
        if ruta.endswith('.xml'):
            with open(copia_tmp, 'r', encoding='utf-8', errors='surrogateescape') as f_xml:
                xml_txt = f_xml.read()
            m_xml = re.match(r'^(\s*(?:<!--[\s\S]*?-->\s*)+)(<\?xml[^?]*\?>)', xml_txt)
            if m_xml:
                xml_txt = m_xml.group(2) + '\n' + m_xml.group(1).lstrip('\r\n') + xml_txt[m_xml.end():]
                with open(copia_tmp, 'w', encoding='utf-8', errors='surrogateescape') as f_xml:
                    f_xml.write(xml_txt)
        elif ruta.endswith('.rc'):
            with open(copia_tmp, 'r', encoding='utf-8', errors='surrogateescape') as f_rc:
                rc_txt = f_rc.read()
            rc_new = re.sub(r'(?m)^[ \t]*interface[ \t]+com\.qualcomm\.qti\.dpm\.api@1\.0::IdpmQmi[ \t]+\S+[ \t]*\r?\n', '', rc_txt)
            if rc_new != rc_txt:
                with open(copia_tmp, 'w', encoding='utf-8', errors='surrogateescape') as f_rc:
                    f_rc.write(rc_new)
        for nd_lib in add_needed:
            subprocess.run([PATCHELF, '--add-needed', nd_lib, copia_tmp], check=True)
        nuevo_bytes = open(copia_tmp, 'rb').read()
        if os.path.isfile(copia) and open(copia, 'rb').read() == nuevo_bytes:
            os.remove(copia_tmp)
        else:
            os.replace(copia_tmp, copia)
        sumas.append('%s  proprietary/%s' % (hashlib.sha256(nuevo_bytes).hexdigest(), ruta))

        r = RFSA.match(ruta)
        if r:
            if enlaces or sufijo:
                sys.exit('opciones no validas en rfsa: ' + ruta)
            rfsa.append((ruta,) + r.groups())
            continue

        a = APK.match(ruta)
        if a:
            if enlaces or sufijo or add_needed:
                sys.exit('opciones no validas en apk: ' + ruta)
            part, tipo_app, carpeta, nombre_apk = a.groups()
            mod_name = nombre_apk + sufijo
            if mod_name in apks:
                sys.exit('apk repetida: ' + mod_name)
            apks[mod_name] = (part, tipo_app == 'priv-app', ruta)
            continue

        j = JAR.match(ruta)
        if j:
            if enlaces or sufijo or add_needed:
                sys.exit('opciones no validas en jar: ' + ruta)
            part, nombre_jar = j.groups()
            mod_name = nombre_jar + sufijo
            if mod_name in jars:
                sys.exit('jar repetido: ' + mod_name)
            jars[mod_name] = (part, ruta)
            continue

        m = LIB.match(ruta)
        b = BIN.match(ruta)
        if b and es_elf64(copia) is not None:
            if enlaces:
                sys.exit('SYMLINK solo vale para bibliotecas: ' + ruta)
            if not es_elf64(copia):
                sys.exit('%s: solo binarios de 64 bits' % ruta)
            part, subdir, nombre = b.groups()
            mod_name = nombre + sufijo
            if mod_name in bins or mod_name in libs:
                sys.exit('%s: nombre de modulo repetido' % ruta)
            bins[mod_name] = (part, ruta, subdir, [d[:-3] for d in dinamica(copia)[1]])
            continue
        if not m:
            if enlaces or sufijo:
                sys.exit('opciones no validas para copia: ' + ruta)
            copias.append(ruta)
            continue
        part, libdir, subdir, nombre = m.groups()
        mod_name = nombre + sufijo
        if sufijo:
            sufijos_por_part[(part, nombre)] = mod_name
        soname, needed = dinamica(copia)
        check_elf = True
        if soname is None and not needed:
            check_elf = False
        elif soname != nombre + '.so':
            sys.exit('%s: SONAME %r no coincide con el nombre del fichero' % (ruta, soname))
        lib_deps = [d[:-3] for d in needed]
        if MAKE_LIBS.intersection(lib_deps):
            check_elf = False
        lib = libs.setdefault(mod_name, {'part': part, 'stem': nombre, 'subdir': subdir, 'arq': {}, 'enlaces': [], 'check_elf': check_elf})
        if not check_elf:
            lib['check_elf'] = False
        if lib['subdir'] != subdir or lib['part'] != part:
            sys.exit('%s: subdirectorio o particion distinta entre arquitecturas' % mod_name)
        lib['arq'][libdir] = (ruta, [d for d in lib_deps if d not in MAKE_LIBS])
        lib['enlaces'] += [(libdir, e) for e in enlaces]

    def resolver_deps(part, deps):
        return [sufijos_por_part.get((part, d), d) for d in deps]

    bp = ['// Generado por device/xiaomi/tucana/extract-files.py a partir de proprietary-files.txt. No editar.', '']
    paquetes = []
    for mod_name in sorted(libs):
        lib = libs[mod_name]
        part = lib['part']
        bp += ['cc_prebuilt_library_shared {', '    name: "%s",' % mod_name, '    owner: "xiaomi",']
        if mod_name != lib['stem']:
            bp.append('    stem: "%s",' % lib['stem'])
        bp += prop_particion(part)
        bp += ['    strip: {', '        none: true,', '    },']
        if not lib['check_elf']:
            bp.append('    check_elf_files: false,')
        bp.append('    target: {')
        for libdir in sorted(lib['arq']):
            ruta, deps = lib['arq'][libdir]
            bp += ['        %s: {' % ARQ[libdir], '            srcs: ["proprietary/%s"],' % ruta,
                   '            shared_libs: %s,' % lista_bp(resolver_deps(part, deps)), '        },']
        bp += ['    },', '    compile_multilib: "%s",' % ('both' if len(lib['arq']) == 2 else '64' if 'lib64' in lib['arq'] else '32')]
        if lib['subdir']:
            bp.append('    relative_install_path: "%s",' % lib['subdir'])
        bp += ['}', '']
        paquetes.append(mod_name)
        for libdir, enlace in lib['enlaces']:
            epart = enlace.split('/', 1)[0]
            erel = enlace[len(epart) + 1:]
            mod = '%s_symlink_%s' % (mod_name, os.path.dirname(erel).replace('/', '_'))
            bp += ['install_symlink {', '    name: "%s",' % mod]
            bp += prop_particion(epart)
            bp += ['    installed_location: "%s",' % erel,
                   '    symlink_target: "/%s",' % lib['arq'][libdir][0], '}', '']
            paquetes.append(mod)

    for mod_name in sorted(bins):
        part, ruta, subdir, deps = bins[mod_name]
        bp += ['cc_prebuilt_binary {', '    name: "%s",' % mod_name, '    owner: "xiaomi",']
        bp += prop_particion(part)
        bp += ['    strip: {', '        none: true,', '    },']
        if MAKE_LIBS.intersection(deps):
            bp.append('    check_elf_files: false,')
        bp += ['    target: {', '        android_arm64: {',
               '            srcs: ["proprietary/%s"],' % ruta,
               '            shared_libs: %s,' % lista_bp(resolver_deps(part, [d for d in deps if d not in MAKE_LIBS])),
               '        },', '    },', '    compile_multilib: "first",']
        if subdir:
            bp.append('    relative_install_path: "%s",' % subdir)
        bp += ['}', '']
        paquetes.append(mod_name)

    for ruta, subdir, fichero in sorted(rfsa):
        nombre = 'tucana_rfsa_%s_%s' % (subdir, fichero)
        bp += ['prebuilt_rfsa {', '    name: "%s",' % nombre, '    owner: "xiaomi",', '    vendor: true,',
               '    src: "proprietary/%s",' % ruta, '    filename: "%s",' % fichero,
               '    relative_install_path: "%s",' % subdir, '}', '']
        paquetes.append(nombre)

    for mod_name in sorted(apks):
        part, priv, ruta = apks[mod_name]
        bp += ['android_app_import {', '    name: "%s",' % mod_name, '    owner: "xiaomi",',
               '    apk: "proprietary/%s",' % ruta, '    certificate: "platform",',
               '    dex_preopt: {', '        enabled: false,', '    },',
               '    enforce_uses_libs: false,']
        if priv:
            bp.append('    privileged: true,')
        bp += prop_particion(part)
        bp += ['}', '']
        paquetes.append(mod_name)

    for mod_name in sorted(jars):
        part, ruta = jars[mod_name]
        bp += ['dex_import {', '    name: "%s",' % mod_name, '    owner: "xiaomi",',
               '    jars: ["proprietary/%s"],' % ruta]
        bp += prop_particion(part)
        bp += ['}', '']
        paquetes.append(mod_name)

    mk = [CABECERA_MK, '',
          'PRODUCT_PACKAGES += \\'] + ['    %s \\' % p for p in paquetes[:-1]] + ['    %s' % paquetes[-1], '']
    if copias:
        lineas = []
        for c in copias:
            cpart, crel = c.split('/', 1)
            lineas.append('    vendor/xiaomi/tucana/proprietary/%s:%s/%s' % (c, COPY_OUT[cpart], crel))
        mk += ['PRODUCT_COPY_FILES += \\'] + [l + ' \\' for l in lineas[:-1]] + [lineas[-1], '']
    for nombre, texto in (('Android.bp', bp), ('tucana-vendor.mk', mk), ('SHA256SUMS', sorted(sumas) + [''])):
        out_fp = os.path.join(dest, nombre)
        out_str = '\n'.join(texto)
        if not (os.path.isfile(out_fp) and open(out_fp, 'r', encoding='utf-8').read() == out_str):
            with open(out_fp, 'w', encoding='utf-8', newline='\n') as f:
                f.write(out_str)
    print('%d ficheros: %d bibliotecas (%d modulos), %d binarios, %d rfsa, %d apks, %d jars, %d copias, %d enlaces' % (
        len(entradas), sum(len(l['arq']) for l in libs.values()), len(libs), len(bins), len(rfsa),
        len(apks), len(jars), len(copias), sum(len(l['enlaces']) for l in libs.values())))


if __name__ == '__main__':
    main()
