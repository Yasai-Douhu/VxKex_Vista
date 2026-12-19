"""Retarget the few Windows 7-only static imports of .NET Framework 4.8 to kxnfx.dll.

.NET Framework 4.8 installs on NT 6.0 from an MSI administrative image (the
bootstrapper's OS block lives only in setup.exe / ParameterInfo.xml), but two
modules cannot be loaded by the Vista loader because of a static import:

    clr.dll            KERNEL32!SetThreadGroupAffinity
    PenIMC2_v0400.dll  ole32!CoGetApartmentType

For every PE file in the image that statically imports one of MISSING, the
import descriptor's DLL name is overwritten in place with "kxnfx.dll" (the name
fits in "KERNEL32.dll" / "ole32.dll"). kxnfx.dll (KexNetFx/) forwards all the
other Vista kernel32/ole32 exports and implements the missing ones. Any bound
import data is dropped and the PE checksum is recomputed. Original files are
copied to <image>.orig/ with their SHA-256 in netfx48_vista_patch.json.

Usage:
    msiexec /a netfx_Full_x64.msi /p netfx_Patch_x64.msp TARGETDIR=<image> /qn
    python -I scripts/patch_netfx48_vista.py <image>
"""
import hashlib
import json
import os
import shutil
import sys

import pefile

SHIM = b'kxnfx.dll'
MISSING = {
    'kernel32.dll': {'SetThreadGroupAffinity'},
    'ole32.dll': {'CoGetApartmentType'},
}
PE_EXT = ('.dll', '.exe')


def sha256(path):
    with open(path, 'rb') as f:
        return hashlib.sha256(f.read()).hexdigest()


def plan(pe):
    """Return [(descriptor, dll, missing names)] for descriptors to retarget."""
    out = []
    for desc in getattr(pe, 'DIRECTORY_ENTRY_IMPORT', []):
        dll = desc.dll.decode('ascii', 'replace').lower()
        if dll not in MISSING:
            continue
        hit = sorted(i.name.decode() for i in desc.imports
                     if i.name and i.name.decode() in MISSING[dll])
        if hit:
            out.append((desc, dll, hit))
    return out


def patch_file(path):
    pe = pefile.PE(path, fast_load=True)
    pe.parse_data_directories(directories=[
        pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT']])
    todo = plan(pe)
    if not todo:
        return None
    changes = []
    for desc, dll, hit in todo:
        name_rva = desc.struct.Name
        if len(SHIM) > len(dll):
            raise RuntimeError('%s: no room for %s in %s' % (path, SHIM, dll))
        pe.set_bytes_at_rva(name_rva, SHIM + b'\0' * (len(dll) - len(SHIM) + 1))
        # A bound descriptor (TimeDateStamp != 0) would let the loader use
        # stale addresses; force normal binding.
        desc.struct.TimeDateStamp = 0
        desc.struct.ForwarderChain = 0
        changes.append({'dll': dll, 'functions': hit})
    bound = pe.OPTIONAL_HEADER.DATA_DIRECTORY[
        pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_BOUND_IMPORT']]
    bound.VirtualAddress = 0
    bound.Size = 0
    pe.OPTIONAL_HEADER.CheckSum = pe.generate_checksum()
    data = pe.write()
    pe.close()
    with open(path, 'wb') as f:
        f.write(data)
    # Checksum must be computed over the final bytes.
    pe = pefile.PE(path, fast_load=True)
    pe.OPTIONAL_HEADER.CheckSum = pe.generate_checksum()
    data = pe.write()
    pe.close()
    with open(path, 'wb') as f:
        f.write(data)
    return changes


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    image = os.path.abspath(sys.argv[1])
    backup = image.rstrip('\\/') + '.orig'
    manifest_path = os.path.join(image, 'netfx48_vista_patch.json')
    if os.path.exists(manifest_path):
        sys.exit('already patched: %s' % manifest_path)
    manifest = []
    for root, _, files in os.walk(image):
        for name in files:
            if not name.lower().endswith(PE_EXT):
                continue
            path = os.path.join(root, name)
            try:
                pe = pefile.PE(path, fast_load=True)
                pe.parse_data_directories(directories=[
                    pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT']])
                needed = bool(plan(pe))
                pe.close()
            except pefile.PEFormatError:
                continue
            if not needed:
                continue
            rel = os.path.relpath(path, image)
            orig_hash = sha256(path)
            dst = os.path.join(backup, rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy2(path, dst)
            changes = patch_file(path)
            manifest.append({'file': rel, 'sha256_original': orig_hash,
                             'sha256_patched': sha256(path), 'retargeted': changes})
            print('%s: %s' % (rel, ', '.join('%s!%s' % (c['dll'], '/'.join(c['functions']))
                                            for c in changes)))
    with open(manifest_path, 'w') as f:
        json.dump({'shim': SHIM.decode(), 'files': manifest}, f, indent=2)
    print('%d file(s) patched; originals in %s' % (len(manifest), backup))


if __name__ == '__main__':
    main()
