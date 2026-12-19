#include "buildcfg.h"
#include "kxbasep.h"

KXBASEAPI BOOL WINAPI Ext_GetThreadGroupAffinity(HANDLE Thread, PGROUP_AFFINITY Affinity)
{
	THREAD_BASIC_INFORMATION Information;
	NTSTATUS Status;
	if (!Affinity) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	Status = NtQueryInformationThread(Thread, ThreadBasicInformation,
		&Information, sizeof(Information), NULL);
	if (!NT_SUCCESS(Status)) {
		SetLastError(RtlNtStatusToDosError(Status));
		return FALSE;
	}
	RtlZeroMemory(Affinity, sizeof(*Affinity));
	Affinity->Mask = Information.AffinityMask;
	return TRUE;
}

// NT 6.0 has a single processor group, so a group affinity is the thread
// affinity mask on group 0.
KXBASEAPI BOOL WINAPI Ext_SetThreadGroupAffinity(
	HANDLE					Thread,
	CONST GROUP_AFFINITY	*GroupAffinity,
	PGROUP_AFFINITY			PreviousGroupAffinity)
{
	THREAD_BASIC_INFORMATION Information;
	KAFFINITY Mask;
	NTSTATUS Status;

	if (!GroupAffinity || GroupAffinity->Group != 0 || GroupAffinity->Mask == 0 ||
		GroupAffinity->Reserved[0] || GroupAffinity->Reserved[1] || GroupAffinity->Reserved[2]) {

		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}

	Status = NtQueryInformationThread(Thread, ThreadBasicInformation,
		&Information, sizeof(Information), NULL);
	if (!NT_SUCCESS(Status)) {
		SetLastError(RtlNtStatusToDosError(Status));
		return FALSE;
	}

	Mask = GroupAffinity->Mask;
	Status = NtSetInformationThread(Thread, ThreadAffinityMask, &Mask, sizeof(Mask));
	if (!NT_SUCCESS(Status)) {
		SetLastError(RtlNtStatusToDosError(Status));
		return FALSE;
	}

	if (PreviousGroupAffinity) {
		RtlZeroMemory(PreviousGroupAffinity, sizeof(*PreviousGroupAffinity));
		PreviousGroupAffinity->Mask = Information.AffinityMask;
	}

	return TRUE;
}

// Vista has no kernel power-request objects. Report lack of support instead
// of returning a fake handle or claiming that sleep prevention succeeded.
KXBASEAPI HANDLE WINAPI Ext_PowerCreateRequest(PVOID Reason)
{
	SetLastError(ERROR_NOT_SUPPORTED);
	return INVALID_HANDLE_VALUE;
}
KXBASEAPI BOOL WINAPI Ext_PowerSetRequest(HANDLE Request, ULONG Type)
{
	SetLastError(ERROR_NOT_SUPPORTED);
	return FALSE;
}
KXBASEAPI BOOL WINAPI Ext_PowerClearRequest(HANDLE Request, ULONG Type)
{
	SetLastError(ERROR_NOT_SUPPORTED);
	return FALSE;
}

KXBASEAPI VOID WINAPI Ext_RaiseFailFastException(
	PEXCEPTION_RECORD Record, PCONTEXT Context, DWORD Flags)
{
	typedef NTSTATUS (NTAPI *PRAISE)(PEXCEPTION_RECORD, PCONTEXT, BOOLEAN);
	EXCEPTION_RECORD LocalRecord;
	CONTEXT LocalContext;
	PRAISE Raise;
	if (!Record) {
		RtlZeroMemory(&LocalRecord, sizeof(LocalRecord));
		LocalRecord.ExceptionCode = (DWORD) 0xC0000602;
		LocalRecord.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
		LocalRecord.ExceptionAddress = _ReturnAddress();
		Record = &LocalRecord;
	}
	if (!Context) {
		RtlCaptureContext(&LocalContext);
		Context = &LocalContext;
	}
	Raise = (PRAISE) GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtRaiseException");
	if (Raise) Raise(Record, Context, FALSE); // Second chance: bypass handlers.
	TerminateProcess(GetCurrentProcess(), Record->ExceptionCode);
}

KXBASEAPI int WINAPI Ext_ResolveLocaleName(LPCWSTR Name, LPWSTR Output, int Count)
{
	LCID Locale;
	WCHAR Candidate[LOCALE_NAME_MAX_LENGTH];
	PWCHAR Separator;
	if (Count < 0 || (!Output && Count != 0)) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return 0;
	}
	Locale = LocaleNameToLCID(Name, 0);
	if (!Locale && Name && wcslen(Name) < ARRAYSIZE(Candidate)) {
		wcscpy(Candidate, Name);
		while (!Locale && (Separator = wcsrchr(Candidate, L'-')) != NULL) {
			*Separator = 0;
			Locale = LocaleNameToLCID(Candidate, 0);
		}
	}
	if (!Locale) return 0;
	return LCIDToLocaleName(Locale, Output, Count, 0);
}

KXBASEAPI BOOL WINAPI GetOsSafeBootMode(
	OUT	PBOOL	IsSafeBootMode)
{
	*IsSafeBootMode = FALSE;
	return TRUE;
}

KXBASEAPI BOOL WINAPI GetFirmwareType(
	OUT	PFIRMWARE_TYPE	FirmwareType)
{
	*FirmwareType = FirmwareTypeUnknown;
	return TRUE;
}
KXBASEAPI DWORD WINAPI Ext_GetActiveProcessorCount(IN WORD GroupNumber) { SYSTEM_INFO si; GetSystemInfo(&si); return si.dwNumberOfProcessors; }
KXBASEAPI WORD WINAPI Ext_GetActiveProcessorGroupCount(VOID) { return 1; }
KXBASEAPI DWORD WINAPI Ext_GetMaximumProcessorCount(IN WORD GroupNumber) { SYSTEM_INFO si; GetSystemInfo(&si); return si.dwNumberOfProcessors; }
KXBASEAPI WORD WINAPI Ext_GetMaximumProcessorGroupCount(VOID) { return 1; }

// NT 6.0 rejects the Win7 directory-enumeration optimizations used by Chromium.
// Preserve all other flags/search criteria, including errors for unknown flags.
KXBASEAPI HANDLE WINAPI Ext_FindFirstFileExW(
    LPCWSTR Path, FINDEX_INFO_LEVELS Level, LPVOID Data,
    FINDEX_SEARCH_OPS Search, LPVOID Filter, DWORD Flags)
{
    if (OriginalMajorVersion == 6 && OriginalMinorVersion == 0) {
        if (Level == FindExInfoBasic) Level = FindExInfoStandard;
        Flags &= ~FIND_FIRST_EX_LARGE_FETCH;
    }
    return FindFirstFileExW(Path, Level, Data, Search, Filter, Flags);
}

KXBASEAPI HANDLE WINAPI Ext_FindFirstFileExA(
    LPCSTR Path, FINDEX_INFO_LEVELS Level, LPVOID Data,
    FINDEX_SEARCH_OPS Search, LPVOID Filter, DWORD Flags)
{
    if (OriginalMajorVersion == 6 && OriginalMinorVersion == 0) {
        if (Level == FindExInfoBasic) Level = FindExInfoStandard;
        Flags &= ~FIND_FIRST_EX_LARGE_FETCH;
    }
    return FindFirstFileExA(Path, Level, Data, Search, Filter, Flags);
}

//
// Windows 7 per-thread error mode. Vista NTDLL already keeps the per-thread
// hard error mode in the TEB (RtlSetThreadErrorMode / RtlGetThreadErrorMode);
// only the KERNEL32 wrappers are missing. .NET Framework 4.8 calls
// SetThreadErrorMode via P/Invoke whenever it believes it runs on NT 6.1+.
//

#define KXEM_RTL_FAILCRITICALERRORS		0x10
#define KXEM_RTL_NOGPFAULTERRORBOX		0x20
#define KXEM_RTL_NOOPENFILEERRORBOX		0x40

NTSYSAPI NTSTATUS NTAPI RtlSetThreadErrorMode(ULONG NewMode, PULONG OldMode);
NTSYSAPI ULONG NTAPI RtlGetThreadErrorMode(VOID);

static ULONG KxemSemToRtl(ULONG Mode)
{
	ULONG RtlMode = 0;

	if (Mode & SEM_FAILCRITICALERRORS)		RtlMode |= KXEM_RTL_FAILCRITICALERRORS;
	if (Mode & SEM_NOGPFAULTERRORBOX)		RtlMode |= KXEM_RTL_NOGPFAULTERRORBOX;
	if (Mode & SEM_NOOPENFILEERRORBOX)		RtlMode |= KXEM_RTL_NOOPENFILEERRORBOX;

	return RtlMode;
}

static ULONG KxemRtlToSem(ULONG RtlMode)
{
	ULONG Mode = 0;

	if (RtlMode & KXEM_RTL_FAILCRITICALERRORS)	Mode |= SEM_FAILCRITICALERRORS;
	if (RtlMode & KXEM_RTL_NOGPFAULTERRORBOX)	Mode |= SEM_NOGPFAULTERRORBOX;
	if (RtlMode & KXEM_RTL_NOOPENFILEERRORBOX)	Mode |= SEM_NOOPENFILEERRORBOX;

	return Mode;
}

KXBASEAPI BOOL WINAPI Ext_SetThreadErrorMode(
	DWORD	NewMode,
	LPDWORD	OldMode)
{
	NTSTATUS Status;
	ULONG OldRtlMode;

	if (NewMode & ~(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX)) {
		RtlSetLastWin32Error(ERROR_INVALID_PARAMETER);
		return FALSE;
	}

	Status = RtlSetThreadErrorMode(KxemSemToRtl(NewMode), &OldRtlMode);

	if (!NT_SUCCESS(Status)) {
		RtlSetLastWin32Error(RtlNtStatusToDosError(Status));
		return FALSE;
	}

	if (OldMode) {
		*OldMode = KxemRtlToSem(OldRtlMode);
	}

	return TRUE;
}

KXBASEAPI DWORD WINAPI Ext_GetThreadErrorMode(
	VOID)
{
	return KxemRtlToSem(RtlGetThreadErrorMode());
}

//
// Windows 7 WER runtime exception module registration. Vista's WER has no
// out-of-process exception module support, so accept and ignore the request.
// (Used by devenv.exe and clr.dll.)
//
KXBASEAPI HRESULT WINAPI Ext_WerRegisterRuntimeExceptionModule(
	IN	PCWSTR	OutOfProcessCallbackDll,
	IN	PVOID	Context)
{
	if (!OutOfProcessCallbackDll) {
		return E_INVALIDARG;
	}

	return S_OK;
}

KXBASEAPI HRESULT WINAPI Ext_WerUnregisterRuntimeExceptionModule(
	IN	PCWSTR	OutOfProcessCallbackDll,
	IN	PVOID	Context)
{
	if (!OutOfProcessCallbackDll) {
		return E_INVALIDARG;
	}

	return S_OK;
}
