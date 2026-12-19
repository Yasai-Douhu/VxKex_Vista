#include "buildcfg.h"
#include "kxcomp.h"

//
// Only the runtime classes that KxCom actually implements may be activated.
// Previously any class name succeeded and returned the generic activation
// factory object; callers that then used it as the requested class (e.g.
// Chromium's Windows.Devices.Geolocation.Geolocator, used by Electron apps
// such as Antigravity) called past the end of the 7-entry vtable and jumped
// to NULL. Returning REGDB_E_CLASSNOTREG lets them fall back gracefully, as
// they do on Windows 7.
//

STATIC CONST PCWSTR KxComSupportedClasses[] = {
	L"Windows.System.UserProfile.GlobalizationPreferences",
	L"Windows.UI.ViewManagement.UIViewSettings",
	L"Windows.UI.ViewManagement.UISettings",
	L"Windows.Foundation.Uri",
	L"Windows.System.Launcher"
};

STATIC BOOLEAN KxComIsSupportedClass(
	IN	HSTRING	ActivatableClassId)
{
	PCWSTR ClassName;
	ULONG Index;

	ClassName = WindowsGetStringRawBuffer(ActivatableClassId, NULL);
	if (!ClassName) {
		return FALSE;
	}

	for (Index = 0; Index < ARRAYSIZE(KxComSupportedClasses); ++Index) {
		if (wcscmp(ClassName, KxComSupportedClasses[Index]) == 0) {
			return TRUE;
		}
	}

	KexLogWarningEvent(
		L"Unsupported Windows Runtime class requested: %s",
		ClassName);

	return FALSE;
}

KXCOMAPI HRESULT WINAPI RoGetActivationFactory(
	IN	HSTRING	ActivatableClassId,
	IN	REFIID	RefIID,
	OUT	PPVOID	Factory)
{
	LPOLESTR RefIIDAsString;

	StringFromIID(RefIID, &RefIIDAsString);

	KexLogDetailEvent(
		L"RoGetActivationFactory called\r\n\r\n"
		L"ActivatableClassId: %s\r\n"
		L"IID:                %s",
		WindowsGetStringRawBuffer(ActivatableClassId, NULL),
		RefIIDAsString);

	CoTaskMemFree(RefIIDAsString);

	if (!KxComIsSupportedClass(ActivatableClassId)) {
		if (Factory) {
			*Factory = NULL;
		}

		return REGDB_E_CLASSNOTREG;
	}

	return CActivationFactory_QueryInterface(&CActivationFactory, RefIID, Factory);
}

KXCOMAPI HRESULT WINAPI RoActivateInstance(
	IN	HSTRING			ActivatableClassId,
	OUT	IInspectable	**Instance)
{
	ASSERT (Instance != NULL);

	KexLogDetailEvent(
		L"RoActivateInstance called: %s",
		WindowsGetStringRawBuffer(ActivatableClassId, NULL));

	if (!KxComIsSupportedClass(ActivatableClassId)) {
		*Instance = NULL;
		return REGDB_E_CLASSNOTREG;
	}

	*Instance = (IInspectable *) &CActivationFactory;
	return S_OK;
}