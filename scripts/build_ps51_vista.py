"""Stage Windows PowerShell 5.1 (WMF 5.1, KB3191566 for Win7 x64) for Vista x64.

KB3191566 cannot be installed on NT 6.0 (CBS rejects the Win7 package), but
the PowerShell engine itself is managed code on .NET 4.x plus a few native
helpers. This script reads the component manifests of the expanded package
and lays out a side-by-side install that leaves Vista's PowerShell 2.0
(System32\\WindowsPowerShell\\v1.0) untouched:

    <out>\\PSHOME64\\...   -> %SystemRoot%\\System32\\WindowsPowerShell\\v5.1
    <out>\\PSHOME32\\...   -> %SystemRoot%\\SysWOW64\\WindowsPowerShell\\v5.1
    <out>\\GAC_MSIL|GAC_64|GAC_32\\*.dll  (installed into the .NET 4 GAC)
    <out>\\SYS64|SYS32\\...  (other System32 files: WinRM/WMI v2; NOT deployed
                             by default - listed for reference)
    <out>\\manifest.json   (every staged file with its source and SHA-256)

Only language-neutral components plus the en-US and ja-JP resources are taken.

The installer (scripts/ps51vista/Install-PowerShell51.cs) does the same
staging on Vista itself from the user's MSU; this host-side script is the
reference/audit build (manifest.json with hashes of every staged and patched
file). On a ja-JP system both produce byte-identical PSHOME/GAC/PF trees.

Usage:
    expand -F:* Win7AndW2K8R2-KB3191566-x64.msu msu
    expand -F:* msu\\Windows6.1-KB3191566-x64.cab cab
    python -I scripts/build_ps51_vista.py cab out
"""
import hashlib
import json
import os
import re
import shutil
import sys
import xml.etree.ElementTree as ET

import pefile

NS = '{urn:schemas-microsoft-com:asm.v3}'
LANGS = {'none', 'en-us', 'ja-jp'}
PSDIR = '\\windowspowershell\\v1.0'
SKIP_SUFFIX = ('.lnk',)
PATCH_SUBSYSTEM = ('powershell.exe', 'powershell_ise.exe')
APPLOCAL = ('mi.dll', 'miutils.dll', 'mibincodec.dll', 'mimofcodec.dll', 'wmidcom.dll',
            'Microsoft.Management.Infrastructure.Native.Unmanaged.dll')


def sha256(path):
    with open(path, 'rb') as f:
        return hashlib.sha256(f.read()).hexdigest()


def stage_root(arch, dest):
    """Map a manifest destinationPath to (stage_dir, relative_path)."""
    d = dest.rstrip('\\')
    low = d.lower()
    if low.startswith('$(runtime.system32)'):
        rest = d[len('$(runtime.system32)'):]
        home, sysdir = ('PSHOME32', 'SYS32') if arch in ('wow64', 'x86') else ('PSHOME64', 'SYS64')
        if rest.lower().startswith(PSDIR):
            return home, rest[len(PSDIR):].lstrip('\\')
        return sysdir, rest.lstrip('\\')
    if low.startswith('$(runtime.programfiles)') or low.startswith('$(runtime.programfilesx86)'):
        var = d[:d.index(')') + 1]
        return ('PF32' if 'x86' in var.lower() or arch in ('wow64', 'x86') else 'PF64'), d[len(var):].lstrip('\\')
    if low.startswith('$(runtime.windows)'):
        return 'WINDIR', d[len('$(runtime.windows)'):].lstrip('\\')
    return None, None


def retarget_import(path, old, new):
    """Rename one import descriptor's DLL name in place and fix the checksum."""
    pe = pefile.PE(path)
    hit = False
    for desc in pe.DIRECTORY_ENTRY_IMPORT:
        if desc.dll.lower() == old.lower():
            off = pe.get_offset_from_rva(desc.struct.Name)
            assert len(new) <= len(old)
            pe.set_bytes_at_offset(off, new + b'\0' * (len(old) - len(new)))
            hit = True
    assert hit, (path, old)
    pe.OPTIONAL_HEADER.CheckSum = 0
    data = pe.write()
    pe.close()
    with open(path, 'wb') as fp:
        fp.write(data)
    pe = pefile.PE(path)
    pe.OPTIONAL_HEADER.CheckSum = pe.generate_checksum()
    data = pe.write()
    pe.close()
    with open(path, 'wb') as fp:
        fp.write(data)


def main(cab, out):
    if os.path.exists(out):
        shutil.rmtree(out)
    staged = []
    skipped = []
    for mf in sorted(os.listdir(cab)):
        if not mf.endswith('.manifest'):
            continue
        comp = mf[:-len('.manifest')]
        parts = comp.split('_')
        arch = parts[0]
        lang = parts[-2].lower()
        if arch not in ('amd64', 'wow64', 'msil', 'x86') or lang not in LANGS:
            continue
        if 'languagepack' in comp:
            continue
        srcdir = os.path.join(cab, comp)
        if not os.path.isdir(srcdir):
            continue
        present = {n.lower(): n for n in os.listdir(srcdir)}
        root = ET.parse(os.path.join(cab, mf)).getroot()
        for f in root.iter(NS + 'file'):
            name = f.get('name')
            # The CAB stores a file under its sourceName or, for renamed files
            # (PSGet.psd1 -> PowerShellGet.psd1), under its destination name.
            src = present.get((f.get('sourceName') or name).lower()) or present.get(name.lower())
            if not src or name.lower().endswith(SKIP_SUFFIX):
                continue
            dest = f.get('destinationPath')
            if dest is None:
                gac = {'msil': 'GAC_MSIL', 'amd64': 'GAC_64', 'wow64': 'GAC_32', 'x86': 'GAC_32'}[arch]
                if lang != 'none':
                    gac += '\\' + lang
                stage, rel = gac, ''
            else:
                stage, rel = stage_root(arch, dest)
                if stage is None:
                    skipped.append((comp, dest, name))
                    continue
            target = os.path.join(out, stage, rel, name)
            os.makedirs(os.path.dirname(target), exist_ok=True)
            if os.path.exists(target) and sha256(target) != sha256(os.path.join(srcdir, src)):
                skipped.append((comp, 'conflict', os.path.relpath(target, out)))
                continue
            shutil.copyfile(os.path.join(srcdir, src), target)
            staged.append({'component': comp, 'stage': stage,
                           'path': os.path.relpath(target, out).replace('/', '\\'),
                           'sha256': sha256(target)})
    # WMI v2 (MI) client DLLs are new in WMF and live in System32 on Win7.
    # Keep Vista's system files untouched: make them app-local to
    # powershell.exe (PSHOME is the EXE directory, first in the DLL search
    # order), which is enough for Microsoft.Management.Infrastructure.Native.
    for sysdir, home in (('SYS64', 'PSHOME64'), ('SYS32', 'PSHOME32')):
        for name in APPLOCAL:
            src = os.path.join(out, sysdir, name)
            if os.path.exists(src):
                shutil.copyfile(src, os.path.join(out, home, name))
                staged.append({'component': 'applocal:' + sysdir, 'stage': home,
                               'path': home + '\\' + name, 'sha256': sha256(src)})
    # CIM cmdlets (MI over DCOM, wmidcom.dll) marshal IWbemObjectSinkEx, whose
    # proxy lives in the Win7 fastprox.dll. Vista's WMI is left untouched: a
    # copy goes to PSHOME\\MI (registered by the installer only for that one
    # interface) with its Win7 API-set import retargeted to KxAdvapi, which
    # implements LookupAccountNameLocalW/LookupAccountSidLocalW.
    for sysdir, home in (('SYS64', 'PSHOME64'), ('SYS32', 'PSHOME32')):
        midir = os.path.join(out, home, 'MI')
        os.makedirs(midir, exist_ok=True)
        for rel in ('wbem\\fastprox.dll', 'wbem\\wbemsvc.dll', 'wbemcomn2.dll'):
            src = os.path.join(out, sysdir, rel)
            dst = os.path.join(midir, os.path.basename(rel))
            shutil.copyfile(src, dst)
            entry = {'component': 'mi-proxy:' + sysdir, 'stage': home,
                     'path': home + '\\MI\\' + os.path.basename(rel), 'original_sha256': sha256(src)}
            if rel.endswith('fastprox.dll'):
                retarget_import(dst, b'api-ms-win-security-lsalookup-l1-1-0.dll', b'kxadvapi.dll')
            entry['sha256'] = sha256(dst)
            staged.append(entry)

    # NT 6.0 refuses to create a process from an image whose subsystem
    # version is above 6.0 (Win7 build: 6.1). Lower it on the executables
    # only; DLLs are not checked by the Vista loader. The original hash is
    # kept in manifest.json, the PE checksum is recomputed.
    patched = []
    for home in ('PSHOME64', 'PSHOME32'):
        for name in PATCH_SUBSYSTEM:
            path = os.path.join(out, home, name)
            if not os.path.exists(path):
                continue
            before = sha256(path)
            pe = pefile.PE(path)
            oh = pe.OPTIONAL_HEADER
            oh.MajorSubsystemVersion, oh.MinorSubsystemVersion = 6, 0
            oh.MajorOperatingSystemVersion, oh.MinorOperatingSystemVersion = 6, 0
            oh.CheckSum = pe.generate_checksum()
            data = pe.write()
            pe.close()
            with open(path, 'wb') as fp:
                fp.write(data)
            pe = pefile.PE(path)
            pe.OPTIONAL_HEADER.CheckSum = pe.generate_checksum()
            data = pe.write()
            pe.close()
            with open(path, 'wb') as fp:
                fp.write(data)
            patched.append({'path': home + '\\' + name, 'original_sha256': before, 'sha256': sha256(path)})
            for entry in staged:
                if entry['path'] == home + '\\' + name:
                    entry['sha256'] = sha256(path)
                    entry['original_sha256'] = before
    with open(os.path.join(out, 'manifest.json'), 'w') as fp:
        json.dump({'files': staged, 'skipped': skipped, 'subsystem_patched': patched}, fp, indent=1)
    counts = {}
    for s in staged:
        counts[s['stage']] = counts.get(s['stage'], 0) + 1
    print(json.dumps(counts, indent=1))
    print('skipped', len(skipped))


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
