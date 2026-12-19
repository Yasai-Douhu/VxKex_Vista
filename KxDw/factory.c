#include "buildcfg.h"
#include "kxdwp.h"

typedef HRESULT (WINAPI *PFN_DWRITECORECREATEFACTORY) (
	IN	DWRITE_FACTORY_TYPE	factoryType,
	IN	REFIID				iid,
	OUT	IUnknown			**factory);

STATIC PFN_DWRITECORECREATEFACTORY KxDwpGetDWriteCore(
	VOID)
{
	STATIC PFN_DWRITECORECREATEFACTORY Cached = NULL;
	STATIC BOOLEAN Resolved = FALSE;
	PFN_DWRITECORECREATEFACTORY Procedure;
	HMODULE Module;
	DWORD SavedError;

	if (Resolved) {
		return Cached;
	}

	SavedError = GetLastError();
	Procedure = NULL;
	Module = LoadLibraryW(L"dwrw10.dll");

	if (Module) {
		Procedure = (PFN_DWRITECORECREATEFACTORY) GetProcAddress(Module, "DWriteCoreCreateFactory");
	}

	Cached = Procedure;
	Resolved = TRUE;
	SetLastError(SavedError);
	return Procedure;
}

HRESULT WINAPI DWriteCoreCreateFactory(
	IN	DWRITE_FACTORY_TYPE	factoryType,
	IN	REFIID              iid,
	OUT	IUnknown            **factory)
{
	PFN_DWRITECORECREATEFACTORY Procedure;

	Procedure = KxDwpGetDWriteCore();

	if (Procedure) {
		return Procedure(factoryType, iid, factory);
	}

	// No DWriteCore available: let the system DirectWrite decide. It
	// returns E_NOINTERFACE for interfaces newer than IDWriteFactory.
	return DWriteCreateFactory(factoryType, iid, factory);
}

KXDWAPI HRESULT WINAPI Ext_DWriteCreateFactory(
	IN	DWRITE_FACTORY_TYPE	factoryType,
	IN	REFIID              iid,
	OUT	IUnknown            **factory)
{
	if (IsEqualIID(iid, &IID_IDWriteFactory)) {
		unless (KexData->IfeoParameters.DisableAppSpecific) {
			if ((KexData->Flags & KEXDATA_FLAG_CHROMIUM)) {
				return DWriteCoreCreateFactory(factoryType, iid, factory);
			}
		}
		return DWriteCreateFactory(factoryType, iid, factory);
	} else {
		unless (KexData->IfeoParameters.DisableAppSpecific) {
			if (AshExeBaseNameIs(L"Zps.exe")) {
				return DWriteCreateFactory(factoryType, iid, factory);
			}
		}
		return DWriteCoreCreateFactory(factoryType, iid, factory);
	}
}