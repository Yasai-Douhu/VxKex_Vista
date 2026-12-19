// kxnfx.dll - system-wide NT 6.0 compatibility shim for .NET Framework 4.8.
//
// .NET Framework 4.8 is not supported on Windows Vista, but almost all of its
// native code only uses NT 6.0 APIs. The exceptions that are *statically*
// imported (and therefore stop the DLL from loading at all) are:
//
//   clr.dll            KERNEL32!SetThreadGroupAffinity   (Windows 7)
//   PenIMC2_v0400.dll  OLE32!CoGetApartmentType          (Windows 7)
//
// scripts\patch_netfx48_vista.py renames the KERNEL32.dll / ole32.dll import
// descriptors of those modules to "kxnfx.dll". This DLL forwards every other
// Vista kernel32/ole32 export to the real DLL (see kxnfx_<arch>.rsp, generated
// by gen_exports.py) and implements the two missing functions on top of NT 6.0.
//
// It is installed into System32 / SysWOW64 because clr.dll is loaded into every
// CLR 4 process (msiexec custom actions, ngen, mscorsvw, PowerShell hosts ...),
// not only into processes that have VxKex enabled.

#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0600
#include <windows.h>
#include <objidl.h>

// The forwarders are resolved by LINK against import libraries generated from
// the Vista kernel32/ole32 export lists (build.ps1). This code only calls
// ntdll so that kxnfx itself has no kernel32/ole32 imports; ole32 is reached
// through LdrLoadDll when CoGetApartmentType is first used.

typedef LONG NTSTATUS;
#define NT_SUCCESS(Status) ((NTSTATUS) (Status) >= 0)

typedef struct _KXNFX_UNICODE_STRING {
	USHORT	Length;
	USHORT	MaximumLength;
	PWSTR	Buffer;
} KXNFX_UNICODE_STRING;

typedef struct _KXNFX_ANSI_STRING {
	USHORT	Length;
	USHORT	MaximumLength;
	PSTR	Buffer;
} KXNFX_ANSI_STRING;

typedef struct _KXNFX_THREAD_BASIC_INFORMATION {
	NTSTATUS	ExitStatus;
	PVOID		TebBaseAddress;
	PVOID		UniqueProcess;
	PVOID		UniqueThread;
	KAFFINITY	AffinityMask;
	LONG		Priority;
	LONG		BasePriority;
} KXNFX_THREAD_BASIC_INFORMATION;

#define KXNFX_ThreadBasicInformation	0
#define KXNFX_ThreadAffinityMask		4

NTSYSAPI NTSTATUS NTAPI NtQueryInformationThread(HANDLE, ULONG, PVOID, ULONG, PULONG);
NTSYSAPI NTSTATUS NTAPI NtSetInformationThread(HANDLE, ULONG, PVOID, ULONG);
NTSYSAPI ULONG NTAPI RtlNtStatusToDosError(NTSTATUS);
NTSYSAPI VOID NTAPI RtlSetLastWin32Error(ULONG);
NTSYSAPI ULONG NTAPI RtlGetLastWin32Error(VOID);
NTSYSAPI NTSTATUS NTAPI LdrLoadDll(PWSTR, PULONG, KXNFX_UNICODE_STRING *, PVOID *);
NTSYSAPI NTSTATUS NTAPI LdrGetProcedureAddress(PVOID, KXNFX_ANSI_STRING *, ULONG, PVOID *);

// Windows 7 definitions not present in the SDK 7.1 headers for NT 6.0.
typedef struct _KXNFX_GROUP_AFFINITY {
	KAFFINITY	Mask;
	WORD		Group;
	WORD		Reserved[3];
} KXNFX_GROUP_AFFINITY;

#define KXNFX_APTTYPE_CURRENT			(-1)
#define KXNFX_APTTYPEQUALIFIER_NONE		0

typedef HRESULT (WINAPI *PFN_CO_GET_OBJECT_CONTEXT)(REFIID, PVOID *);

static const IID KxNfxIID_IComThreadingInfo =
	{ 0x000001ce, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, PVOID Reserved)
{
	return TRUE;
}

static VOID KxNfxSetLastStatus(NTSTATUS Status)
{
	RtlSetLastWin32Error(RtlNtStatusToDosError(Status));
}

// NT 6.0 has exactly one processor group (group 0) of up to 64 processors, so
// a group affinity is just a thread affinity mask on group 0.
BOOL WINAPI SetThreadGroupAffinity(
	HANDLE							Thread,
	const KXNFX_GROUP_AFFINITY		*GroupAffinity,
	KXNFX_GROUP_AFFINITY			*PreviousGroupAffinity)
{
	KXNFX_THREAD_BASIC_INFORMATION Information;
	KAFFINITY Mask;
	NTSTATUS Status;

	if (!GroupAffinity || GroupAffinity->Group != 0 || GroupAffinity->Mask == 0 ||
		GroupAffinity->Reserved[0] || GroupAffinity->Reserved[1] || GroupAffinity->Reserved[2]) {

		RtlSetLastWin32Error(ERROR_INVALID_PARAMETER);
		return FALSE;
	}

	Status = NtQueryInformationThread(
		Thread,
		KXNFX_ThreadBasicInformation,
		&Information,
		sizeof(Information),
		NULL);

	if (!NT_SUCCESS(Status)) {
		KxNfxSetLastStatus(Status);
		return FALSE;
	}

	Mask = GroupAffinity->Mask;
	Status = NtSetInformationThread(Thread, KXNFX_ThreadAffinityMask, &Mask, sizeof(Mask));
	if (!NT_SUCCESS(Status)) {
		KxNfxSetLastStatus(Status);
		return FALSE;
	}

	if (PreviousGroupAffinity) {
		PreviousGroupAffinity->Mask = Information.AffinityMask;
		PreviousGroupAffinity->Group = 0;
		PreviousGroupAffinity->Reserved[0] = 0;
		PreviousGroupAffinity->Reserved[1] = 0;
		PreviousGroupAffinity->Reserved[2] = 0;
	}

	return TRUE;
}

static PFN_CO_GET_OBJECT_CONTEXT KxNfxGetCoGetObjectContext(VOID)
{
	static PFN_CO_GET_OBJECT_CONTEXT Cached;
	static WCHAR Ole32Name[] = L"ole32.dll";
	static CHAR ProcName[] = "CoGetObjectContext";
	KXNFX_UNICODE_STRING DllName;
	KXNFX_ANSI_STRING Procedure;
	PVOID Ole32;
	PVOID Address;

	if (Cached) {
		return Cached;
	}

	DllName.Length = sizeof(Ole32Name) - sizeof(WCHAR);
	DllName.MaximumLength = sizeof(Ole32Name);
	DllName.Buffer = Ole32Name;
	if (!NT_SUCCESS(LdrLoadDll(NULL, NULL, &DllName, &Ole32))) {
		return NULL;
	}

	Procedure.Length = sizeof(ProcName) - 1;
	Procedure.MaximumLength = sizeof(ProcName);
	Procedure.Buffer = ProcName;
	if (!NT_SUCCESS(LdrGetProcedureAddress(Ole32, &Procedure, 0, &Address))) {
		return NULL;
	}

	Cached = (PFN_CO_GET_OBJECT_CONTEXT) Address;
	return Cached;
}

// CoGetApartmentType is IComThreadingInfo::GetCurrentApartmentType on the
// current object context, which NT 6.0 already provides. The qualifier is
// reported as APTTYPEQUALIFIER_NONE (NT 6.0 cannot tell implicit MTA apart).
HRESULT WINAPI KxNfxCoGetApartmentType(
	APTTYPE		*AptType,
	int			*AptQualifier)
{
	PFN_CO_GET_OBJECT_CONTEXT CoGetObjectContextPtr;
	IComThreadingInfo *ThreadingInfo;
	HRESULT Result;

	if (!AptType || !AptQualifier) {
		return E_INVALIDARG;
	}

	*AptType = (APTTYPE) KXNFX_APTTYPE_CURRENT;
	*AptQualifier = KXNFX_APTTYPEQUALIFIER_NONE;

	CoGetObjectContextPtr = KxNfxGetCoGetObjectContext();
	if (!CoGetObjectContextPtr) {
		return E_UNEXPECTED;
	}

	Result = CoGetObjectContextPtr(&KxNfxIID_IComThreadingInfo, (PVOID *) &ThreadingInfo);
	if (FAILED(Result)) {
		return Result;
	}

	Result = ThreadingInfo->lpVtbl->GetCurrentApartmentType(ThreadingInfo, AptType);
	ThreadingInfo->lpVtbl->Release(ThreadingInfo);

	if (FAILED(Result)) {
		*AptType = (APTTYPE) KXNFX_APTTYPE_CURRENT;
	}

	return Result;
}

//
// GetProcAddress
//
// clr.dll resolves several Windows 7 kernel32 APIs dynamically
// (GetLogicalProcessorInformationEx, GetThreadGroupAffinity, ...) when the
// reported OS version is 6.1 or later. That only happens when VxKex spoofs the
// version in the PEB, and then the CLR fails to start because Vista's kernel32
// does not have them. clr.dll imports GetProcAddress through kxnfx (its kernel32
// descriptor is retargeted), so a failed named lookup on kernel32 is retried
// on the VxKex replacement DLL (KxBase) when KexDll is present in the process.
// Outside VxKex processes this is a plain forwarder to kernel32!GetProcAddress.
//

//
// Optional trace of GetProcAddress misses: set KXNFX_TRACE=<file> in the
// environment of the process. Only the procedure names and whether KxBase
// supplied them are written.
//

typedef struct _KXNFX_IO_STATUS_BLOCK {
	union { NTSTATUS Status; PVOID Pointer; };
	ULONG_PTR Information;
} KXNFX_IO_STATUS_BLOCK;

typedef struct _KXNFX_OBJECT_ATTRIBUTES {
	ULONG					Length;
	HANDLE					RootDirectory;
	KXNFX_UNICODE_STRING	*ObjectName;
	ULONG					Attributes;
	PVOID					SecurityDescriptor;
	PVOID					SecurityQualityOfService;
} KXNFX_OBJECT_ATTRIBUTES;

NTSYSAPI NTSTATUS NTAPI RtlQueryEnvironmentVariable_U(PVOID, KXNFX_UNICODE_STRING *, KXNFX_UNICODE_STRING *);
NTSYSAPI BOOLEAN NTAPI RtlDosPathNameToNtPathName_U(PCWSTR, KXNFX_UNICODE_STRING *, PWSTR *, PVOID);
NTSYSAPI VOID NTAPI RtlFreeUnicodeString(KXNFX_UNICODE_STRING *);
NTSYSAPI NTSTATUS NTAPI NtCreateFile(PHANDLE, ACCESS_MASK, KXNFX_OBJECT_ATTRIBUTES *, KXNFX_IO_STATUS_BLOCK *,
	PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
NTSYSAPI NTSTATUS NTAPI NtWriteFile(HANDLE, HANDLE, PVOID, PVOID, KXNFX_IO_STATUS_BLOCK *, PVOID, ULONG,
	PLARGE_INTEGER, PULONG);
NTSYSAPI NTSTATUS NTAPI NtClose(HANDLE);

static VOID KxNfxTrace(LPCSTR ProcName, LPCSTR Result)
{
	static WCHAR VariableName[] = L"KXNFX_TRACE";
	WCHAR PathBuffer[MAX_PATH];
	KXNFX_UNICODE_STRING Variable;
	KXNFX_UNICODE_STRING Value;
	KXNFX_UNICODE_STRING NtPath;
	KXNFX_OBJECT_ATTRIBUTES Attributes;
	KXNFX_IO_STATUS_BLOCK IoStatus;
	CHAR Line[300];
	HANDLE File;
	ULONG Length;
	LPCSTR Source;

	Variable.Length = sizeof(VariableName) - sizeof(WCHAR);
	Variable.MaximumLength = sizeof(VariableName);
	Variable.Buffer = VariableName;
	Value.Length = 0;
	Value.MaximumLength = sizeof(PathBuffer) - sizeof(WCHAR);
	Value.Buffer = PathBuffer;

	if (!NT_SUCCESS(RtlQueryEnvironmentVariable_U(NULL, &Variable, &Value))) {
		return;
	}

	PathBuffer[Value.Length / sizeof(WCHAR)] = L'\0';
	if (!RtlDosPathNameToNtPathName_U(PathBuffer, &NtPath, NULL, NULL)) {
		return;
	}

	Attributes.Length = sizeof(Attributes);
	Attributes.RootDirectory = NULL;
	Attributes.ObjectName = &NtPath;
	Attributes.Attributes = 0x40;		// OBJ_CASE_INSENSITIVE
	Attributes.SecurityDescriptor = NULL;
	Attributes.SecurityQualityOfService = NULL;

	if (NT_SUCCESS(NtCreateFile(&File, FILE_APPEND_DATA | SYNCHRONIZE, &Attributes, &IoStatus, NULL,
		FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, 3 /* FILE_OPEN_IF */,
		0x20 /* FILE_SYNCHRONOUS_IO_NONALERT */, NULL, 0))) {

		Length = 0;
		for (Source = (((ULONG_PTR) ProcName >> 16) ? ProcName : "(ordinal)"); *Source && Length < 240; ) {
			Line[Length++] = *Source++;
		}
		Line[Length++] = ' ';
		for (Source = Result; *Source && Length < 296; ) {
			Line[Length++] = *Source++;
		}
		Line[Length++] = '\r';
		Line[Length++] = '\n';
		NtWriteFile(File, NULL, NULL, NULL, &IoStatus, Line, Length, NULL, NULL);
		NtClose(File);
	}

	RtlFreeUnicodeString(&NtPath);
}

typedef FARPROC (WINAPI *PFN_GET_PROC_ADDRESS)(HMODULE, LPCSTR);
typedef NTSTATUS (NTAPI *PFN_KEX_REWRITE_DLL_PATH)(const KXNFX_UNICODE_STRING *, KXNFX_UNICODE_STRING *);

NTSYSAPI NTSTATUS NTAPI LdrGetDllHandle(PWSTR, PULONG, KXNFX_UNICODE_STRING *, PVOID *);

static PVOID KxNfxGetDllHandle(PWSTR Name, USHORT Cb)
{
	KXNFX_UNICODE_STRING DllName;
	PVOID Handle;

	DllName.Length = Cb - sizeof(WCHAR);
	DllName.MaximumLength = Cb;
	DllName.Buffer = Name;

	if (!NT_SUCCESS(LdrGetDllHandle(NULL, NULL, &DllName, &Handle))) {
		return NULL;
	}

	return Handle;
}

static PVOID KxNfxGetProc(PVOID Module, PSTR Name, USHORT Cch)
{
	KXNFX_ANSI_STRING Procedure;
	PVOID Address;

	Procedure.Length = Cch;
	Procedure.MaximumLength = Cch + 1;
	Procedure.Buffer = Name;

	if (!NT_SUCCESS(LdrGetProcedureAddress(Module, &Procedure, 0, &Address))) {
		return NULL;
	}

	return Address;
}

//
// Windows 7 WER runtime-exception-module registration. clr.dll registers
// mscordacwks for out-of-process crash analysis when it believes it runs on
// NT 6.1+. NT 6.0 WER has no such hook; succeed without registering.
//
HRESULT WINAPI KxNfxWerRegisterRuntimeExceptionModule(PCWSTR OutOfProcessCallbackDll, PVOID Context)
{
	return OutOfProcessCallbackDll ? S_OK : E_INVALIDARG;
}

HRESULT WINAPI KxNfxWerUnregisterRuntimeExceptionModule(PCWSTR OutOfProcessCallbackDll, PVOID Context)
{
	return OutOfProcessCallbackDll ? S_OK : E_INVALIDARG;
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

BOOL WINAPI KxNfxSetThreadErrorMode(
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

DWORD WINAPI KxNfxGetThreadErrorMode(
	VOID)
{
	return KxemRtlToSem(RtlGetThreadErrorMode());
}

//
// clr.dll decides between the Windows 7+ NLS/WER/threading code paths and its
// own Vista "downlevel" emulation (neutral cultures such as "en", etc.) with
// VerifyVersionInfoW. Under the VxKex Windows 7 version spoof that check
// passes and CultureInfo("en") then fails on the Vista NLS. clr.dll imports
// KERNEL32 through kxnfx, so answer its VerifyVersionInfoW with the REAL OS
// version (as on native Vista). Managed code still sees the spoofed version:
// Environment.OSVersion comes from GetVersionExW and P/Invoke resolves the real
// kernel32 export through GetProcAddress.
//

#define KXNFX_USER_SHARED_DATA			((PUCHAR) 0x7FFE0000)
#define KXNFX_USD_NT_MAJOR				0x26C
#define KXNFX_USD_NT_MINOR				0x270

typedef BOOL (WINAPI *PFN_VERIFY_VERSION_INFO_W)(LPOSVERSIONINFOEXW, DWORD, DWORDLONG);

static BOOLEAN KxNfxCompare(ULONG Actual, ULONG Wanted, ULONG Condition)
{
	switch (Condition) {
	case VER_EQUAL:			return (BOOLEAN) (Actual == Wanted);
	case VER_GREATER:		return (BOOLEAN) (Actual > Wanted);
	case VER_GREATER_EQUAL:	return (BOOLEAN) (Actual >= Wanted);
	case VER_LESS:			return (BOOLEAN) (Actual < Wanted);
	case VER_LESS_EQUAL:	return (BOOLEAN) (Actual <= Wanted);
	default:				return FALSE;
	}
}

static ULONG KxNfxConditionFor(DWORDLONG ConditionMask, ULONG TypeBit)
{
	ULONG Shift = 0;

	while (TypeBit > 1) {
		TypeBit >>= 1;
		Shift += 3;
	}

	return (ULONG) ((ConditionMask >> Shift) & 7);
}

BOOL WINAPI KxNfxVerifyVersionInfoW(
	LPOSVERSIONINFOEXW	VersionInformation,
	DWORD				TypeMask,
	DWORDLONG			ConditionMask)
{
	static WCHAR Kernel32Name[] = L"kernel32.dll";
	static CHAR VerifyName[] = "VerifyVersionInfoW";
	static PFN_VERIFY_VERSION_INFO_W RealVerify;
	static const DWORD VersionBits = VER_MAJORVERSION | VER_MINORVERSION | VER_BUILDNUMBER |
									 VER_SERVICEPACKMAJOR | VER_SERVICEPACKMINOR;
	ULONG Actual[4];
	ULONG Wanted[4];
	ULONG Bits[4] = { VER_MAJORVERSION, VER_MINORVERSION, VER_SERVICEPACKMAJOR, VER_SERVICEPACKMINOR };
	ULONG Major;
	ULONG Minor;
	ULONG Index;
	BOOLEAN Result;

	if (!RealVerify) {
		PVOID Kernel32 = KxNfxGetDllHandle(Kernel32Name, sizeof(Kernel32Name));

		if (Kernel32) {
			RealVerify = (PFN_VERIFY_VERSION_INFO_W) KxNfxGetProc(Kernel32, VerifyName, sizeof(VerifyName) - 1);
		}

		if (!RealVerify) {
			RtlSetLastWin32Error(ERROR_PROC_NOT_FOUND);
			return FALSE;
		}
	}

	Major = *(volatile ULONG *) (KXNFX_USER_SHARED_DATA + KXNFX_USD_NT_MAJOR);
	Minor = *(volatile ULONG *) (KXNFX_USER_SHARED_DATA + KXNFX_USD_NT_MINOR);

	if (!VersionInformation || TypeMask == 0 || ConditionMask == 0 ||
		!(TypeMask & VersionBits) || Major != 6 || Minor != 0) {

		return RealVerify(VersionInformation, TypeMask, ConditionMask);
	}

	//
	// Non-version attributes (platform, suite, product type) are not spoofed:
	// let the real implementation check them.
	//

	if (TypeMask & ~VersionBits) {
		if (!RealVerify(VersionInformation, TypeMask & ~VersionBits, ConditionMask)) {
			return FALSE;
		}
	}

	// Vista SP2 (6.0.6003 after the 2019+ servicing stack).
	Actual[0] = Major;
	Actual[1] = Minor;
	Actual[2] = 2;
	Actual[3] = 0;
	Wanted[0] = VersionInformation->dwMajorVersion;
	Wanted[1] = VersionInformation->dwMinorVersion;
	Wanted[2] = VersionInformation->wServicePackMajor;
	Wanted[3] = VersionInformation->wServicePackMinor;
	Result = TRUE;

	if (TypeMask & VER_MAJORVERSION) {
		ULONG Condition = KxNfxConditionFor(ConditionMask, VER_MAJORVERSION);

		//
		// Hierarchical comparison (major, then minor, then service pack), the
		// same way RtlVerifyVersionInfo treats a major-version condition:
		// decide on the first specified field that differs; if all are equal,
		// the condition is evaluated on equal values.
		//

		for (Index = 0; Index < 4; ++Index) {
			if ((TypeMask & Bits[Index]) && Actual[Index] != Wanted[Index]) {
				break;
			}
		}

		if (Index < 4) {
			Result = KxNfxCompare(Actual[Index], Wanted[Index], Condition);
		} else {
			Result = KxNfxCompare(0, 0, Condition);
		}
	} else {
		for (Index = 1; Index < 4 && Result; ++Index) {
			if (TypeMask & Bits[Index]) {
				Result = KxNfxCompare(Actual[Index], Wanted[Index], KxNfxConditionFor(ConditionMask, Bits[Index]));
			}
		}
	}

	if (Result && (TypeMask & VER_BUILDNUMBER)) {
		Result = KxNfxCompare(6003, VersionInformation->dwBuildNumber, KxNfxConditionFor(ConditionMask, VER_BUILDNUMBER));
	}

	if (!Result) {
		RtlSetLastWin32Error(ERROR_OLD_WIN_VERSION);
		return FALSE;
	}

	return TRUE;
}

//
// clr.dll loads P/Invoke targets with LoadLibraryExW against the real Vista
// loader, bypassing the VxKex dynamic DLL redirection that KxBase applies to
// application modules (e.g. shcore -> KxUser). If the plain load fails with
// ERROR_MOD_NOT_FOUND for a bare DLL name, retry with the VxKex rewritten name.
//

//
// System.Net (System.dll) P/Invokes SSPI from secur32.dll. VxKex routes the
// SSPI DLLs of a process to KxCryp, which swaps Schannel for KxSChanl (TLS 1.2
// with modern cipher suites / TLS 1.3). Vista's own Schannel cannot talk to
// many current CDN endpoints, so send the CLR's SSPI loads the same way.
//
static BOOLEAN KxNfxIsForcedRewrite(LPCWSTR FileName, SIZE_T Length)
{
	static const WCHAR *Names[] = { L"secur32", L"security", L"sspicli" };
	ULONG Index;

	if (Length > 4) {
		LPCWSTR Ext = FileName + Length - 4;

		if (Ext[0] == L'.' && (Ext[1] | 0x20) == L'd' && (Ext[2] | 0x20) == L'l' && (Ext[3] | 0x20) == L'l') {
			Length -= 4;
		}
	}

	for (Index = 0; Index < ARRAYSIZE(Names); ++Index) {
		SIZE_T Position;

		for (Position = 0; Position < Length && Names[Index][Position]; ++Position) {
			WCHAR Character = FileName[Position];

			if (Character >= L'A' && Character <= L'Z') Character += L'a' - L'A';
			if (Character != Names[Index][Position]) break;
		}

		if (Position == Length && Names[Index][Position] == L'\0') {
			return TRUE;
		}
	}

	return FALSE;
}

typedef HMODULE (WINAPI *PFN_LOAD_LIBRARY_EX_W)(LPCWSTR, HANDLE, DWORD);

//
// Without VxKex (no KexDll in the process - e.g. powershell.exe, whose 32-bit
// and 64-bit images share a name so an IFEO entry would break WOW64 on NT
// 6.0) there is no import rewrite to give secur32 the KxSChanl package. Do
// the two pieces process-locally instead:
//   1. secur32's RegQueryValueExW import is patched so that reading
//      SecurityProviders appends ",kxschanl.dll" (what KxAdvapi does under
//      VxKex), so secur32 loads KxSChanl as an SSP.
//   2. The CLR's SSPI library becomes KxCryp, whose AcquireCredentialsHandle
//      asks for KxSChanl first and falls back to Schannel.
// Only the CLR's own SSPI loads take this path; native code is untouched.
//

typedef LONG (WINAPI *PFN_REG_QUERY_VALUE_EX_W)(HKEY, LPCWSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
static PFN_REG_QUERY_VALUE_EX_W KxNfxRealRegQueryValueExW;

NTSYSAPI NTSTATUS NTAPI NtProtectVirtualMemory(HANDLE, PVOID *, PSIZE_T, ULONG, PULONG);
#ifndef NtCurrentProcess
#define NtCurrentProcess() ((HANDLE) (LONG_PTR) -1)
#endif
LONG __cdecl _InterlockedCompareExchange(LONG volatile *, LONG, LONG);
#pragma intrinsic(_InterlockedCompareExchange)

static BOOLEAN KxNfxEqualIW(LPCWSTR A, LPCWSTR B)
{
	for (;; ++A, ++B) {
		WCHAR X = *A, Y = *B;
		if (X >= L'A' && X <= L'Z') X += L'a' - L'A';
		if (Y >= L'A' && Y <= L'Z') Y += L'a' - L'A';
		if (X != Y) return FALSE;
		if (!X) return TRUE;
	}
}

static BOOLEAN KxNfxEqualIA(LPCSTR A, LPCSTR B)
{
	for (;; ++A, ++B) {
		CHAR X = *A, Y = *B;
		if (X >= 'A' && X <= 'Z') X += 'a' - 'A';
		if (Y >= 'A' && Y <= 'Z') Y += 'a' - 'A';
		if (X != Y) return FALSE;
		if (!X) return TRUE;
	}
}

static BOOLEAN KxNfxContainsIW(LPCWSTR Text, ULONG Cch, LPCWSTR Needle)
{
	ULONG Start, Index;

	for (Start = 0; Start < Cch; ++Start) {
		for (Index = 0; Needle[Index] && Start + Index < Cch; ++Index) {
			WCHAR X = Text[Start + Index], Y = Needle[Index];
			if (X >= L'A' && X <= L'Z') X += L'a' - L'A';
			if (X != Y) break;
		}
		if (!Needle[Index]) return TRUE;
	}
	return FALSE;
}

static LONG WINAPI KxNfxRegQueryValueExW(HKEY Key, LPCWSTR Name, LPDWORD Reserved,
	LPDWORD Type, LPBYTE Value, LPDWORD Size)
{
	static const WCHAR Provider[] = L",kxschanl.dll";
	ULONG Capacity = (Value && Size) ? *Size : 0;
	ULONG NativeType = 0;
	ULONG NativeSize, Required, Index;
	LONG Status;

	if (!Name || !Size || Reserved || !KxNfxEqualIW(Name, L"SecurityProviders")) {
		return KxNfxRealRegQueryValueExW(Key, Name, Reserved, Type, Value, Size);
	}

	Status = KxNfxRealRegQueryValueExW(Key, Name, Reserved, &NativeType, Value, Size);
	if (Type) *Type = NativeType;
	if ((Status != ERROR_SUCCESS && Status != ERROR_MORE_DATA) || NativeType != REG_SZ ||
		*Size < sizeof(WCHAR) || (*Size & 1) || *Size > 0x10000) {
		return Status;
	}

	if (Status == ERROR_SUCCESS && Value &&
		KxNfxContainsIW((LPCWSTR) Value, *Size / sizeof(WCHAR), L"kxschanl")) {
		return Status;
	}

	NativeSize = *Size;
	Required = NativeSize + sizeof(Provider) - sizeof(WCHAR);
	*Size = Required;
	if (!Value || Status == ERROR_MORE_DATA || Capacity < Required) {
		return Value ? ERROR_MORE_DATA : ERROR_SUCCESS;
	}

	if (((PWSTR) Value)[NativeSize / sizeof(WCHAR) - 1] != L'\0') {
		*Size = NativeSize;
		return Status;
	}

	for (Index = 0; Index < sizeof(Provider) / sizeof(WCHAR); ++Index) {
		((PWSTR) Value)[NativeSize / sizeof(WCHAR) - 1 + Index] = Provider[Index];
	}

	return ERROR_SUCCESS;
}

static PVOID *KxNfxFindImportSlot(PVOID Module, LPCSTR DllName, LPCSTR ProcName)
{
	PBYTE Base = (PBYTE) Module;
	PIMAGE_NT_HEADERS Nt = (PIMAGE_NT_HEADERS) (Base + ((PIMAGE_DOS_HEADER) Base)->e_lfanew);
	IMAGE_DATA_DIRECTORY Directory = Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	PIMAGE_IMPORT_DESCRIPTOR Descriptor;

	if (!Directory.VirtualAddress) return NULL;

	for (Descriptor = (PIMAGE_IMPORT_DESCRIPTOR) (Base + Directory.VirtualAddress); Descriptor->Name; ++Descriptor) {
		PIMAGE_THUNK_DATA Names, Slots;

		if (!KxNfxEqualIA((LPCSTR) (Base + Descriptor->Name), DllName) || !Descriptor->OriginalFirstThunk) {
			continue;
		}

		Names = (PIMAGE_THUNK_DATA) (Base + Descriptor->OriginalFirstThunk);
		Slots = (PIMAGE_THUNK_DATA) (Base + Descriptor->FirstThunk);

		for (; Names->u1.AddressOfData; ++Names, ++Slots) {
			if (IMAGE_SNAP_BY_ORDINAL(Names->u1.Ordinal)) continue;
			if (KxNfxEqualIA((LPCSTR) ((PIMAGE_IMPORT_BY_NAME) (Base + Names->u1.AddressOfData))->Name, ProcName)) {
				return (PVOID *) &Slots->u1.Function;
			}
		}
	}

	return NULL;
}

static HMODULE KxNfxLoadSspiWithoutKex(PFN_LOAD_LIBRARY_EX_W RealLoad)
{
	static LONG volatile Patched;
	HMODULE Secur32 = RealLoad(L"secur32.dll", NULL, 0);

	if (!Secur32) return NULL;

	if (_InterlockedCompareExchange(&Patched, 1, 0) == 0) {
		PVOID *Slot = KxNfxFindImportSlot(Secur32, "advapi32.dll", "RegQueryValueExW");

		if (Slot) {
			PVOID Page = Slot;
			SIZE_T Bytes = sizeof(PVOID);
			ULONG OldProtect;

			if (NT_SUCCESS(NtProtectVirtualMemory(NtCurrentProcess(), &Page, &Bytes, PAGE_READWRITE, &OldProtect))) {
				KxNfxRealRegQueryValueExW = (PFN_REG_QUERY_VALUE_EX_W) *Slot;
				*(PVOID volatile *) Slot = (PVOID) KxNfxRegQueryValueExW;
				NtProtectVirtualMemory(NtCurrentProcess(), &Page, &Bytes, OldProtect, &OldProtect);
				KxNfxTrace("LoadLibraryExW", "secur32 SecurityProviders hook");
			}
		}
	}

	if (!KxNfxRealRegQueryValueExW) {
		// No hook, so KxSChanl would never be reachable; keep plain secur32.
		return Secur32;
	}

	return RealLoad(L"kxcryp.dll", NULL, 0);
}


HMODULE WINAPI KxNfxLoadLibraryExW(
	LPCWSTR	FileName,
	HANDLE	File,
	DWORD	Flags)
{
	static WCHAR Kernel32Name[] = L"kernel32.dll";
	static WCHAR KexDllName[] = L"kexdll.dll";
	static CHAR LoadName[] = "LoadLibraryExW";
	static CHAR RewriteName[] = "KexRewriteDllPath";
	static PFN_LOAD_LIBRARY_EX_W RealLoad;
	PFN_KEX_REWRITE_DLL_PATH KexRewriteDllPath;
	KXNFX_UNICODE_STRING DllName;
	KXNFX_UNICODE_STRING Rewritten;
	WCHAR RewrittenBuffer[MAX_PATH];
	HMODULE Module;
	PVOID KexDll;
	SIZE_T Length;
	BOOLEAN Forced;

	if (!RealLoad) {
		PVOID Kernel32 = KxNfxGetDllHandle(Kernel32Name, sizeof(Kernel32Name));

		if (Kernel32) {
			RealLoad = (PFN_LOAD_LIBRARY_EX_W) KxNfxGetProc(Kernel32, LoadName, sizeof(LoadName) - 1);
		}

		if (!RealLoad) {
			RtlSetLastWin32Error(ERROR_PROC_NOT_FOUND);
			return NULL;
		}
	}

	Forced = FALSE;

	if (FileName && !File && !(Flags & (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE | 0x40))) {
		for (Length = 0; FileName[Length] && Length < MAX_PATH; ++Length) {
			if (FileName[Length] == L'\\' || FileName[Length] == L'/' || FileName[Length] == L':') {
				break;
			}
		}

		if (FileName[Length] == L'\0' && Length > 0 && Length < MAX_PATH) {
			Forced = KxNfxIsForcedRewrite(FileName, Length);
		}
	}

	if (!Forced) {
		Module = RealLoad(FileName, File, Flags);
		if (Module || !FileName || File || (Flags & (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE | 0x40))) {
			return Module;
		}

		if (RtlGetLastWin32Error() != ERROR_MOD_NOT_FOUND) {
			return NULL;
		}

		for (Length = 0; FileName[Length]; ++Length) {
			if (FileName[Length] == L'\\' || FileName[Length] == L'/' || FileName[Length] == L':' || Length >= MAX_PATH) {
				RtlSetLastWin32Error(ERROR_MOD_NOT_FOUND);
				return NULL;
			}
		}
	}

	KexDll = KxNfxGetDllHandle(KexDllName, sizeof(KexDllName));
	KexRewriteDllPath = KexDll ? (PFN_KEX_REWRITE_DLL_PATH) KxNfxGetProc(KexDll, RewriteName, sizeof(RewriteName) - 1) : NULL;
	if (!KexRewriteDllPath || Length == 0) {
		if (Forced) {
			Module = KexDll ? NULL : KxNfxLoadSspiWithoutKex(RealLoad);
			return Module ? Module : RealLoad(FileName, File, Flags);
		}

		RtlSetLastWin32Error(ERROR_MOD_NOT_FOUND);
		return NULL;
	}

	DllName.Length = (USHORT) (Length * sizeof(WCHAR));
	DllName.MaximumLength = DllName.Length + sizeof(WCHAR);
	DllName.Buffer = (PWSTR) FileName;
	Rewritten.Length = 0;
	Rewritten.MaximumLength = sizeof(RewrittenBuffer) - sizeof(WCHAR);
	Rewritten.Buffer = RewrittenBuffer;

	if (!NT_SUCCESS(KexRewriteDllPath(&DllName, &Rewritten)) || Rewritten.Length == 0) {
		if (Forced) {
			return RealLoad(FileName, File, Flags);
		}

		RtlSetLastWin32Error(ERROR_MOD_NOT_FOUND);
		return NULL;
	}

	RewrittenBuffer[Rewritten.Length / sizeof(WCHAR)] = L'\0';
	KxNfxTrace("LoadLibraryExW", Forced ? "forced" : "rewritten");
	Module = RealLoad(RewrittenBuffer, NULL, Flags & ~(LOAD_WITH_ALTERED_SEARCH_PATH | 0xFFFFFF00ul));

	if (!Module && Forced) {
		Module = RealLoad(FileName, File, Flags);
	}

	return Module;
}

static FARPROC KxNfxOwnFallback(LPCSTR ProcName)
{
	static const struct { LPCSTR Name; FARPROC Address; } Table[] = {
		{ "WerRegisterRuntimeExceptionModule",		(FARPROC) KxNfxWerRegisterRuntimeExceptionModule },
		{ "WerUnregisterRuntimeExceptionModule",	(FARPROC) KxNfxWerUnregisterRuntimeExceptionModule },
		{ "SetThreadGroupAffinity",					(FARPROC) SetThreadGroupAffinity },
		{ "SetThreadErrorMode",						(FARPROC) KxNfxSetThreadErrorMode },
		{ "GetThreadErrorMode",						(FARPROC) KxNfxGetThreadErrorMode },
	};
	ULONG Index;
	ULONG Position;

	for (Index = 0; Index < ARRAYSIZE(Table); ++Index) {
		for (Position = 0; Table[Index].Name[Position] && Table[Index].Name[Position] == ProcName[Position]; ++Position);
		if (Table[Index].Name[Position] == '\0' && ProcName[Position] == '\0') {
			return Table[Index].Address;
		}
	}

	return NULL;
}

typedef struct _KXNFX_LDR_ENTRY {
	LIST_ENTRY				InLoadOrderLinks;
	LIST_ENTRY				InMemoryOrderLinks;
	LIST_ENTRY				InInitializationOrderLinks;
	PVOID					DllBase;
	PVOID					EntryPoint;
	ULONG					SizeOfImage;
	KXNFX_UNICODE_STRING	FullDllName;
	KXNFX_UNICODE_STRING	BaseDllName;
} KXNFX_LDR_ENTRY;

NTSYSAPI NTSTATUS NTAPI LdrFindEntryForAddress(PVOID, KXNFX_LDR_ENTRY **);

//
// P/Invoke and other GetProcAddress lookups made by the CLR resolve against
// the real Vista system DLL (kernel32, user32, advapi32, ...), so the VxKex
// import rewrite never sees them. When the real lookup fails, ask KexDll
// what the module is rewritten to (user32 -> KxUser, advapi32 -> KxAdvapi,
// kernel32 -> KxBase, ...) and resolve the export there.
//
static FARPROC KxNfxKexFallback(HMODULE Module, LPCSTR ProcName)
{
	static WCHAR Kernel32Name[] = L"kernel32.dll";
	static WCHAR KexDllName[] = L"kexdll.dll";
	static CHAR RewriteName[] = "KexRewriteDllPath";
	PFN_KEX_REWRITE_DLL_PATH KexRewriteDllPath;
	KXNFX_LDR_ENTRY *Entry;
	KXNFX_UNICODE_STRING DllName;
	KXNFX_UNICODE_STRING Rewritten;
	WCHAR DllNameBuffer[MAX_PATH];
	WCHAR RewrittenBuffer[MAX_PATH];
	KXNFX_ANSI_STRING Procedure;
	PVOID KexDll;
	PVOID Target;
	PVOID Address;
	SIZE_T Length;
	USHORT Index;
	BOOLEAN Same;

	if (((ULONG_PTR) ProcName >> 16) == 0) {
		return NULL;		// ordinal lookup
	}

	if ((PVOID) Module == KxNfxGetDllHandle(Kernel32Name, sizeof(Kernel32Name))) {
		Address = (PVOID) KxNfxOwnFallback(ProcName);
		if (Address) {
			return (FARPROC) Address;
		}
	}

	KexDll = KxNfxGetDllHandle(KexDllName, sizeof(KexDllName));
	if (!KexDll || (PVOID) Module == KexDll) {
		return NULL;
	}

	KexRewriteDllPath = (PFN_KEX_REWRITE_DLL_PATH) KxNfxGetProc(KexDll, RewriteName, sizeof(RewriteName) - 1);
	if (!KexRewriteDllPath) {
		return NULL;
	}

	if (!NT_SUCCESS(LdrFindEntryForAddress(Module, &Entry)) || Entry->DllBase != (PVOID) Module) {
		return NULL;
	}

	if (Entry->BaseDllName.Length == 0 || Entry->BaseDllName.Length >= sizeof(DllNameBuffer)) {
		return NULL;
	}

	for (Index = 0; Index < Entry->BaseDllName.Length / sizeof(WCHAR); ++Index) {
		DllNameBuffer[Index] = Entry->BaseDllName.Buffer[Index];
	}

	DllNameBuffer[Index] = L'\0';
	DllName.Length = Entry->BaseDllName.Length;
	DllName.MaximumLength = DllName.Length + sizeof(WCHAR);
	DllName.Buffer = DllNameBuffer;
	Rewritten.Length = 0;
	Rewritten.MaximumLength = sizeof(RewrittenBuffer) - sizeof(WCHAR);
	Rewritten.Buffer = RewrittenBuffer;

	if (!NT_SUCCESS(KexRewriteDllPath(&DllName, &Rewritten)) || Rewritten.Length == 0) {
		return NULL;
	}

	RewrittenBuffer[Rewritten.Length / sizeof(WCHAR)] = L'\0';

	//
	// Not rewritten (same base name): nothing else to look in.
	//

	Same = (BOOLEAN) (Rewritten.Length == DllName.Length);
	for (Index = 0; Same && Index < DllName.Length / sizeof(WCHAR); ++Index) {
		WCHAR Left = DllNameBuffer[Index];
		WCHAR Right = RewrittenBuffer[Index];

		if (Left >= L'A' && Left <= L'Z') Left += L'a' - L'A';
		if (Right >= L'A' && Right <= L'Z') Right += L'a' - L'A';
		Same = (BOOLEAN) (Left == Right);
	}

	if (Same) {
		return NULL;
	}

	if (!NT_SUCCESS(LdrLoadDll(NULL, NULL, &Rewritten, &Target)) || Target == (PVOID) Module) {
		return NULL;
	}

	for (Length = 0; ProcName[Length] && Length < 0xFFFE; ++Length);
	Procedure.Length = (USHORT) Length;
	Procedure.MaximumLength = (USHORT) Length + 1;
	Procedure.Buffer = (PSTR) ProcName;

	if (!NT_SUCCESS(LdrGetProcedureAddress(Target, &Procedure, 0, &Address))) {
		return NULL;
	}

	return (FARPROC) Address;
}

FARPROC WINAPI KxNfxGetProcAddress(
	HMODULE	Module,
	LPCSTR	ProcName)
{
	static PFN_GET_PROC_ADDRESS RealGetProcAddress;
	static WCHAR Kernel32Name[] = L"kernel32.dll";
	static CHAR GetProcAddressName[] = "GetProcAddress";
	FARPROC Address;
	FARPROC Fallback;

	if (!RealGetProcAddress) {
		PVOID Kernel32 = KxNfxGetDllHandle(Kernel32Name, sizeof(Kernel32Name));

		if (Kernel32) {
			RealGetProcAddress = (PFN_GET_PROC_ADDRESS) KxNfxGetProc(
				Kernel32, GetProcAddressName, sizeof(GetProcAddressName) - 1);
		}

		if (!RealGetProcAddress) {
			RtlSetLastWin32Error(ERROR_PROC_NOT_FOUND);
			return NULL;
		}
	}

	Address = RealGetProcAddress(Module, ProcName);
	if (Address) {
		return Address;
	}

	Fallback = KxNfxKexFallback(Module, ProcName);
	KxNfxTrace(ProcName, Fallback ? "fallback" : "missing");
	if (Fallback) {
		return Fallback;
	}

	RtlSetLastWin32Error(ERROR_PROC_NOT_FOUND);
	return NULL;
}
