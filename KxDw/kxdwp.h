#include "buildcfg.h"
#include <KexComm.h>

EXTERN PKEX_PROCESS_DATA KexData;

#if defined(KEX_TARGET_TYPE_EXE) || defined(KEX_TARGET_TYPE_DLL)
#  if defined(KEX_ARCH_X64)
#    pragma comment(lib, "dwrite_x64.lib")
#  elif defined(KEX_ARCH_X86)
#    pragma comment(lib, "dwrite_x86.lib")
#  endif
#endif

const IID IID_IDWriteFactory = {0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};

typedef enum _DWRITE_FACTORY_TYPE {
    DWRITE_FACTORY_TYPE_SHARED,
    DWRITE_FACTORY_TYPE_ISOLATED
} TYPEDEF_TYPE_NAME(DWRITE_FACTORY_TYPE);

DECLSPEC_IMPORT HRESULT WINAPI DWriteCreateFactory(
	IN	DWRITE_FACTORY_TYPE	factoryType,
	IN	REFIID              iid,
	OUT	IUnknown            **factory);

// dwrw10.dll (DWriteCore) is an optional third-party component that is only
// shipped for x64. It is resolved at run time so that KxDw still loads (and
// falls back to the system DirectWrite) when it is absent, e.g. in WOW64.
HRESULT WINAPI DWriteCoreCreateFactory(
	IN	DWRITE_FACTORY_TYPE	factoryType,
	IN	REFIID              iid,
	OUT	IUnknown            **factory);

KXDWAPI HRESULT WINAPI Ext_DWriteCreateFactory(
	IN	DWRITE_FACTORY_TYPE	factoryType,
	IN	REFIID              iid,
	OUT	IUnknown            **factory);