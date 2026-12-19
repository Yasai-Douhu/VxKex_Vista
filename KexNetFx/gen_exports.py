# Generates kxnfx_<arch>.rsp (linker /EXPORT options): forward every named export of the given Vista
# kernel32.dll and ole32.dll (taken from an NT 6.0 SP2 system of that arch)
# to the real DLL, except the functions kxnfx.c implements itself.
#   python gen_def.py x64 <vista>\System32\kernel32.dll <vista>\System32\ole32.dll
#   python gen_def.py x86 <vista>\SysWOW64\kernel32.dll <vista>\SysWOW64\ole32.dll
import sys, os, pefile
IMPLEMENTED = {'SetThreadGroupAffinity', 'CoGetApartmentType', 'GetProcAddress', 'VerifyVersionInfoW', 'LoadLibraryExW'}
# x86 kernel32 re-exports these from ntdll; their names collide with the
# ntdll_x86.lib that kxnfx links, so they are not forwarded on x86. Neither
# clr.dll nor PenIMC2 imports them through the descriptors that are renamed.
SKIP_X86 = {'RtlCaptureContext', 'RtlCaptureStackBackTrace', 'RtlFillMemory',
            'RtlMoveMemory', 'RtlUnwind', 'RtlZeroMemory', 'VerSetConditionMask'}
arch, k32, ole = sys.argv[1], sys.argv[2], sys.argv[3]
def names(path):
    pe = pefile.PE(path, fast_load=True)
    pe.parse_data_directories(directories=[0])
    return sorted(e.name.decode() for e in pe.DIRECTORY_ENTRY_EXPORT.symbols if e.name)
seen, lines = set(), []
for mod, path in (('kernel32', k32), ('ole32', ole)):
    for n in names(path):
        if n in IMPLEMENTED or n in seen or n.startswith('?') or (arch == 'x86' and n in SKIP_X86):
            continue
        seen.add(n)
        lines.append('/EXPORT:%s=%s.%s' % (n, mod, n))
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'kxnfx_%s.rsp' % arch)
with open(out, 'w', newline='\r\n') as f:
    for n in sorted(IMPLEMENTED):
        f.write('/EXPORT:%s\n' % ({'CoGetApartmentType': 'CoGetApartmentType=KxNfxCoGetApartmentType', 'GetProcAddress': 'GetProcAddress=KxNfxGetProcAddress', 'VerifyVersionInfoW': 'VerifyVersionInfoW=KxNfxVerifyVersionInfoW', 'LoadLibraryExW': 'LoadLibraryExW=KxNfxLoadLibraryExW'}.get(n, n)))
    f.write('\n'.join(lines) + '\n')
print(out, len(lines) + len(IMPLEMENTED))
# VS2010 LINK only emits a forwarder "X=mod.X" when an import library for
# mod.dll defining X is linked, so also write .def files for lib.exe /DEF.
for mod, path in (('kernel32', k32), ('ole32', ole)):
    d = os.path.join(os.path.dirname(out), '%s_vista_%s.def' % (mod, arch))
    with open(d, 'w', newline='\r\n') as f:
        f.write('LIBRARY %s.dll\nEXPORTS\n' % mod)
        for n in names(path):
            if not n.startswith('?'):
                f.write('\t%s\n' % n)
