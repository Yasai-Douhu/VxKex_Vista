///////////////////////////////////////////////////////////////////////////////
//
// Module Name:
//
//     conpty.c
//
// Abstract:
//
//     Generic pseudo-console (ConPTY) support for NT 6.0.
//
//     Vista has no ConDrv and no CreatePseudoConsole. Any application that
//     uses the documented ConPTY API (node-pty in Electron apps, Go
//     language servers, Rust terminals, ...) gets a real console session
//     from the optional KexConPty.dll provider, which drives an unmodified
//     WinPTY 0.4.3 agent. The provider is installed in %KexDir%\ConPTY.
//
//     The PTY attribute (PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE) is recorded in
//     a side table and CreateProcessW for such a list is performed by the
//     WinPTY agent. Everything else goes to the native kernel32 functions.
//     Nothing is faked: when the provider is missing, the APIs fail with
//     ERROR_NOT_SUPPORTED, which is what callers see on Windows 7.
//
//     Ported from the NT 6.3 VxKex-NEXT backend (Win8.1ExKernelProject).
//
// Environment:
//
//     Win32 mode. x64 only (the provider and WinPTY binaries are x64).
//
///////////////////////////////////////////////////////////////////////////////

#include "buildcfg.h"
#include "kxbasep.h"

#define KXP_PSEUDOCONSOLE_ATTRIBUTE	((ULONG_PTR) 0x20016)

// Hints that Windows Terminal's conpty.dll accepts: PSEUDOCONSOLE_RESIZE_QUIRK
// and PSEUDOCONSOLE_WIN32_INPUT_MODE. WinPTY has nothing to adjust for either.
// PSEUDOCONSOLE_INHERIT_CURSOR remains unsupported and fails explicitly.
#define KXP_PTY_HINT_FLAGS			(0x2 | 0x4)

typedef HRESULT (WINAPI *PTY_CREATE)(COORD, HANDLE, HANDLE, DWORD, PHANDLE);
typedef HRESULT (WINAPI *PTY_RESIZE)(HANDLE, COORD);
typedef VOID (WINAPI *PTY_CLOSE)(HANDLE);
typedef BOOL (WINAPI *PTY_TRACK)(PPROC_THREAD_ATTRIBUTE_LIST, DWORD);
typedef VOID (WINAPI *PTY_DELETE)(PPROC_THREAD_ATTRIBUTE_LIST);
typedef VOID (WINAPI *PTY_RECORD)(PPROC_THREAD_ATTRIBUTE_LIST, ULONG_PTR);
typedef BOOL (WINAPI *PTY_UPDATE)(PPROC_THREAD_ATTRIBUTE_LIST, DWORD, ULONG_PTR, PVOID, SIZE_T, PVOID, PSIZE_T);
typedef BOOL (WINAPI *PTY_HAS)(LPSTARTUPINFOW, DWORD);
typedef BOOL (WINAPI *PTY_FREE)(HANDLE, DWORD, PVOID, PBOOL);
typedef BOOL (WINAPI *PTY_PROCESS)(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES,
								   BOOL, DWORD, LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION, PBOOL);

typedef struct _KXP_PTY_API {
	PTY_CREATE	Create;
	PTY_RESIZE	Resize;
	PTY_CLOSE	Close;
	PTY_TRACK	Track;
	PTY_DELETE	Delete;
	PTY_RECORD	Record;
	PTY_UPDATE	Update;
	PTY_HAS		Has;
	PTY_PROCESS	Process;
	PTY_FREE	Free;
} KXP_PTY_API;


//
// Opt-in diagnostics: KEX_CONPTY_TRACE=<file> (shared with the provider).
// Records flags, sizes, handle types and results only - never command lines,
// paths or environment text.
//

VOID KxBasepProcTrace(
	IN	PCSTR	Format,
	IN	...)
{
	WCHAR TracePath[MAX_PATH];
	CHAR Line[512];
	va_list Arguments;
	HANDLE File;
	ULONG ErrorCode;

	ErrorCode = GetLastError();

	if (!GetEnvironmentVariableW(L"KEX_CONPTY_TRACE", TracePath, ARRAYSIZE(TracePath))) {
		//
		// Child processes whose environment is rebuilt by the parent (Electron
		// -> language server) do not see the variable. An existing
		// %KexDir%\Logs\proctrace.log is appended to (never created here). Grant
		// the user write access to that file: UAC-filtered processes cannot
		// otherwise write under Program Files.
		//

		STATIC CONST WCHAR Leaf[] = L"\\Logs\\proctrace.log";
		ULONG KexDirCch = KexData->KexDir.Length / sizeof(WCHAR);

		if (KexDirCch == 0 || KexDirCch + ARRAYSIZE(Leaf) > ARRAYSIZE(TracePath)) {
			SetLastError(ErrorCode);
			return;
		}

		RtlCopyMemory(TracePath, KexData->KexDir.Buffer, KexDirCch * sizeof(WCHAR));
		RtlCopyMemory(TracePath + KexDirCch, Leaf, sizeof(Leaf));

		if (GetFileAttributesW(TracePath) == INVALID_FILE_ATTRIBUTES) {
			SetLastError(ErrorCode);
			return;
		}

	}

	va_start(Arguments, Format);
	StringCchVPrintfA(Line, ARRAYSIZE(Line), Format, Arguments);
	va_end(Arguments);

	File = CreateFileW(TracePath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
					   NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

	if (File != INVALID_HANDLE_VALUE) {
		ULONG Written;
		CHAR Prefix[32];

		StringCchPrintfA(Prefix, ARRAYSIZE(Prefix), "[kxbase %lu] ", GetCurrentProcessId());
		WriteFile(File, Prefix, (ULONG) strlen(Prefix), &Written, NULL);
		WriteFile(File, Line, (ULONG) strlen(Line), &Written, NULL);
		CloseHandle(File);
	}

	SetLastError(ErrorCode);
}

STATIC VOID KxBasepTraceCreateProcess(
	IN	PCSTR					Api,
	IN	BOOL					Result,
	IN	HANDLE					Token,
	IN	PVOID					ProcessAttributes,
	IN	PVOID					ThreadAttributes,
	IN	BOOL					InheritHandles,
	IN	DWORD					CreationFlags,
	IN	PVOID					Environment,
	IN	PVOID					CurrentDirectory,
	IN	LPSTARTUPINFOW			StartupInfo)
{
	ULONG ErrorCode = Result ? 0 : GetLastError();

	if (StartupInfo) {
		KxBasepProcTrace(
			"%s ok=%d err=%lu token=%p pa=%p ta=%p inherit=%d flags=%08lx env=%d cwd=%d "
			"cb=%lu siFlags=%08lx show=%u in=%p(%lu) out=%p(%lu) err=%p(%lu) list=%p\r\n",
			Api, Result, ErrorCode, Token, ProcessAttributes, ThreadAttributes, InheritHandles,
			CreationFlags, Environment != NULL, CurrentDirectory != NULL,
			StartupInfo->cb, StartupInfo->dwFlags, (ULONG) StartupInfo->wShowWindow,
			StartupInfo->hStdInput, StartupInfo->hStdInput ? GetFileType(StartupInfo->hStdInput) : 0,
			StartupInfo->hStdOutput, StartupInfo->hStdOutput ? GetFileType(StartupInfo->hStdOutput) : 0,
			StartupInfo->hStdError, StartupInfo->hStdError ? GetFileType(StartupInfo->hStdError) : 0,
			((CreationFlags & EXTENDED_STARTUPINFO_PRESENT) && StartupInfo->cb >= sizeof(STARTUPINFOEXW))
				? ((LPSTARTUPINFOEXW) StartupInfo)->lpAttributeList : NULL);
	}

	SetLastError(ErrorCode);
}

STATIC INIT_ONCE PtyOnce = INIT_ONCE_STATIC_INIT;
STATIC KXP_PTY_API Pty;
STATIC volatile LONG PtyLoaded = 0;

STATIC BOOL CALLBACK KxBasepLoadPty(
	IN OUT	PINIT_ONCE	InitOnce,
	IN		PVOID		Parameter,
	OUT		PVOID		*Context)
{
#ifdef _WIN64
	HMODULE Module;
	WCHAR Path[MAX_PATH];
	ULONG KexDirCch;
	STATIC CONST WCHAR Leaf[] = L"\\ConPTY\\KexConPty.dll";
	KXP_PTY_API Candidate;

	UNREFERENCED_PARAMETER(InitOnce);
	UNREFERENCED_PARAMETER(Parameter);
	UNREFERENCED_PARAMETER(Context);

	KexDirCch = KexData->KexDir.Length / sizeof(WCHAR);

	if (KexDirCch == 0 || KexDirCch + ARRAYSIZE(Leaf) > ARRAYSIZE(Path)) {
		SetLastError(ERROR_BAD_PATHNAME);
		return FALSE;
	}

	RtlCopyMemory(Path, KexData->KexDir.Buffer, KexDirCch * sizeof(WCHAR));
	RtlCopyMemory(Path + KexDirCch, Leaf, sizeof(Leaf));

	//
	// Full path + LOAD_WITH_ALTERED_SEARCH_PATH: the provider's own imports
	// resolve from its directory first. LOAD_LIBRARY_SEARCH_* flags are not
	// available on NT 6.0 without KB2533623.
	//

	Module = LoadLibraryExW(Path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!Module) {
		KexLogDebugEvent(L"ConPTY provider not available: %s (error %lu)", Path, GetLastError());
		return FALSE;
	}

#define LOAD(Member, Type, Name) \
	Candidate.Member = (Type) GetProcAddress(Module, Name); \
	if (!Candidate.Member) { FreeLibrary(Module); SetLastError(ERROR_PROC_NOT_FOUND); return FALSE; }

	LOAD(Create,	PTY_CREATE,		"KexPtyCreate");
	LOAD(Resize,	PTY_RESIZE,		"KexPtyResize");
	LOAD(Close,		PTY_CLOSE,		"KexPtyClose");
	LOAD(Track,		PTY_TRACK,		"KexPtyTrackList");
	LOAD(Delete,	PTY_DELETE,		"KexPtyDeleteList");
	LOAD(Record,	PTY_RECORD,		"KexPtyRecordAttribute");
	LOAD(Update,	PTY_UPDATE,		"KexPtyUpdateAttribute");
	LOAD(Has,		PTY_HAS,		"KexPtyHasAttribute");
	LOAD(Process,	PTY_PROCESS,	"KexPtyCreateProcessW");
	LOAD(Free,		PTY_FREE,		"KexPtyHeapFree");
#undef LOAD

	Pty = Candidate;
	InterlockedExchange(&PtyLoaded, 1);
	KexLogInformationEvent(L"ConPTY provider loaded: %s", Path);
	return TRUE;
#else
	UNREFERENCED_PARAMETER(InitOnce);
	UNREFERENCED_PARAMETER(Parameter);
	UNREFERENCED_PARAMETER(Context);
	SetLastError(ERROR_NOT_SUPPORTED);
	return FALSE;
#endif
}

STATIC BOOLEAN KxBasepIsPtyLoaded(
	VOID)
{
	return InterlockedCompareExchange(&PtyLoaded, 0, 0) != 0;
}

STATIC BOOL KxBasepEnsurePty(
	VOID)
{
	if (OriginalMajorVersion != 6 || OriginalMinorVersion != 0) {
		return FALSE;
	}

	if (KxBasepIsPtyLoaded()) {
		return TRUE;
	}

	return InitOnceExecuteOnce(&PtyOnce, KxBasepLoadPty, NULL, NULL);
}

KXBASEAPI HRESULT WINAPI CreatePseudoConsole(
	IN	COORD	Size,
	IN	HANDLE	Input,
	IN	HANDLE	Output,
	IN	DWORD	Flags,
	OUT	PHANDLE	PseudoConsole)
{
	if (!PseudoConsole) {
		return E_INVALIDARG;
	}

	*PseudoConsole = NULL;

	if (!KxBasepEnsurePty()) {
		return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
	}

	return Pty.Create(Size, Input, Output, Flags & ~KXP_PTY_HINT_FLAGS, PseudoConsole);
}

KXBASEAPI HRESULT WINAPI ResizePseudoConsole(
	IN	HANDLE	PseudoConsole,
	IN	COORD	Size)
{
	if (!KxBasepEnsurePty()) {
		return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
	}

	return Pty.Resize(PseudoConsole, Size);
}

KXBASEAPI VOID WINAPI ClosePseudoConsole(
	IN	HANDLE	PseudoConsole)
{
	if (KxBasepEnsurePty()) {
		Pty.Close(PseudoConsole);
	} else if (PseudoConsole) {
		SetLastError(ERROR_INVALID_HANDLE);
	}
}

//
// Names exported by Windows Terminal's redistributable conpty.dll. KexDll
// redirects an application's own conpty.dll to KxBase (dllrewrt.c), so apps
// that ship it (node-pty useConptyDll, Windows Terminal based code) work too.
//

KXBASEAPI HRESULT WINAPI ConptyCreatePseudoConsole(
	IN	COORD	Size,
	IN	HANDLE	Input,
	IN	HANDLE	Output,
	IN	DWORD	Flags,
	OUT	PHANDLE	PseudoConsole)
{
	return CreatePseudoConsole(Size, Input, Output, Flags, PseudoConsole);
}

KXBASEAPI HRESULT WINAPI ConptyResizePseudoConsole(
	IN	HANDLE	PseudoConsole,
	IN	COORD	Size)
{
	return ResizePseudoConsole(PseudoConsole, Size);
}

KXBASEAPI VOID WINAPI ConptyClosePseudoConsole(
	IN	HANDLE	PseudoConsole)
{
	ClosePseudoConsole(PseudoConsole);
}

// The WinPTY agent already shuts down with the child.
KXBASEAPI HRESULT WINAPI ConptyReleasePseudoConsole(
	IN	HANDLE	PseudoConsole)
{
	return PseudoConsole ? S_OK : E_INVALIDARG;
}

// Clearing the pseudoconsole's buffer has no WinPTY equivalent.
KXBASEAPI HRESULT WINAPI ConptyClearPseudoConsole(
	IN	HANDLE	PseudoConsole)
{
	UNREFERENCED_PARAMETER(PseudoConsole);
	return E_NOTIMPL;
}

KXBASEAPI BOOL WINAPI Ext_InitializeProcThreadAttributeList(
	OUT		PPROC_THREAD_ATTRIBUTE_LIST	AttributeList OPTIONAL,
	IN		DWORD						AttributeCount,
	IN		DWORD						Flags,
	IN OUT	PSIZE_T						Size)
{
	BOOL Result;
	ULONG Error;
	DWORD NativeCount;

	//
	// NT 6.0 knows only three attribute types (parent process, extended
	// flags, handle list) and rejects dwAttributeCount > 3 with
	// ERROR_INVALID_PARAMETER - even for the size query. Callers written for
	// later Windows reserve more slots (Go's os/exec and ConPTY code do), so
	// every process spawn failed with "The parameter is incorrect".
	// Clamp to the native maximum: attributes NT 6.0 does not support never
	// reach the native list (the pseudo-console attribute is kept by the
	// ConPTY provider, unsupported ones are dropped by UpdateProcThreadAttribute),
	// and each native type can be set only once.
	//

	NativeCount = AttributeCount;

	if (OriginalMajorVersion == 6 && OriginalMinorVersion == 0 && NativeCount > 3) {
		NativeCount = 3;
	}

	Result = InitializeProcThreadAttributeList(AttributeList, NativeCount, Flags, Size);
	Error = GetLastError();

	//
	// Failure of optional PTY bookkeeping must not invalidate a native list.
	// A later PTY attribute update fails explicitly if the list is untracked.
	//

	if (Result && AttributeList && KxBasepEnsurePty()) {
		Pty.Track(AttributeList, AttributeCount);
	}

	if (AttributeList) {
		KxBasepProcTrace("InitializeProcThreadAttributeList list=%p count=%lu native=%lu flags=%lx ok=%d err=%lu\r\n",
						 AttributeList, AttributeCount, NativeCount, Flags, Result, Result ? 0 : Error);
	}

	SetLastError(Error);
	return Result;
}

KXBASEAPI VOID WINAPI Ext_DeleteProcThreadAttributeList(
	IN OUT	PPROC_THREAD_ATTRIBUTE_LIST	AttributeList)
{
	if (KxBasepIsPtyLoaded()) {
		Pty.Delete(AttributeList);
	}

	KxBasepReleaseFilteredHandleList(AttributeList);
	DeleteProcThreadAttributeList(AttributeList);
}

KXBASEAPI BOOL WINAPI Ext_HeapFree(
	IN	HANDLE	Heap,
	IN	DWORD	Flags,
	IN	PVOID	Memory)
{
	if (KxBasepIsPtyLoaded()) {
		BOOL Handled;
		BOOL Result;

		Handled = FALSE;
		Result = Pty.Free(Heap, Flags, Memory, &Handled);

		if (Handled) {
			return Result;
		}
	}

	return HeapFree(Heap, Flags, Memory);
}

//
// Called by Ext_UpdateProcThreadAttribute (process.c).
//

BOOL KxBasepConPtyUpdateAttribute(
	IN	PPROC_THREAD_ATTRIBUTE_LIST	AttributeList,
	IN	ULONG						Flags,
	IN	ULONG_PTR					Attribute,
	IN	PVOID						Value,
	IN	SIZE_T						Size,
	OUT	PVOID						PreviousValue OPTIONAL,
	OUT	PSIZE_T						ReturnSize OPTIONAL,
	OUT	PBOOL						Handled)
{
	*Handled = FALSE;

	if (Attribute != KXP_PSEUDOCONSOLE_ATTRIBUTE ||
		OriginalMajorVersion != 6 || OriginalMinorVersion != 0) {

		return FALSE;
	}

	*Handled = TRUE;

	if (!KxBasepEnsurePty()) {
		SetLastError(ERROR_NOT_SUPPORTED);
		return FALSE;
	}

	return Pty.Update(AttributeList, Flags, Attribute, Value, Size, PreviousValue, ReturnSize);
}

VOID KxBasepConPtyRecordAttribute(
	IN	PPROC_THREAD_ATTRIBUTE_LIST	AttributeList,
	IN	ULONG_PTR					Attribute)
{
	if (KxBasepIsPtyLoaded()) {
		Pty.Record(AttributeList, Attribute);
	}
}

KXBASEAPI BOOL WINAPI Ext_CreateProcessW(
	IN		LPCWSTR					ApplicationName OPTIONAL,
	IN OUT	LPWSTR					CommandLine OPTIONAL,
	IN		LPSECURITY_ATTRIBUTES	ProcessAttributes OPTIONAL,
	IN		LPSECURITY_ATTRIBUTES	ThreadAttributes OPTIONAL,
	IN		BOOL					InheritHandles,
	IN		DWORD					CreationFlags,
	IN		LPVOID					Environment OPTIONAL,
	IN		LPCWSTR					CurrentDirectory OPTIONAL,
	IN		LPSTARTUPINFOW			StartupInfo,
	OUT		LPPROCESS_INFORMATION	ProcessInformation)
{
	if ((CreationFlags & EXTENDED_STARTUPINFO_PRESENT) && KxBasepIsPtyLoaded()) {
		BOOL Handled;
		BOOL Result;

		Handled = FALSE;

		Result = Pty.Process(
			ApplicationName, CommandLine, ProcessAttributes, ThreadAttributes,
			InheritHandles, CreationFlags, Environment, CurrentDirectory,
			StartupInfo, ProcessInformation, &Handled);

		if (Handled) {
			KxBasepTraceCreateProcess("CreateProcessW(pty)", Result, NULL, ProcessAttributes, ThreadAttributes,
				InheritHandles, CreationFlags, Environment, (PVOID) CurrentDirectory, StartupInfo);
			return Result;
		}
	}

	{
		BOOL Result;

		Result = CreateProcessW(
			ApplicationName, CommandLine, ProcessAttributes, ThreadAttributes,
			InheritHandles, CreationFlags, Environment, CurrentDirectory,
			StartupInfo, ProcessInformation);

		KxBasepTraceCreateProcess("CreateProcessW", Result, NULL, ProcessAttributes, ThreadAttributes,
			InheritHandles, CreationFlags, Environment, (PVOID) CurrentDirectory, StartupInfo);

		return Result;
	}
}

KXBASEAPI BOOL WINAPI Ext_CreateProcessA(
	IN		LPCSTR					ApplicationName OPTIONAL,
	IN OUT	LPSTR					CommandLine OPTIONAL,
	IN		LPSECURITY_ATTRIBUTES	ProcessAttributes OPTIONAL,
	IN		LPSECURITY_ATTRIBUTES	ThreadAttributes OPTIONAL,
	IN		BOOL					InheritHandles,
	IN		DWORD					CreationFlags,
	IN		LPVOID					Environment OPTIONAL,
	IN		LPCSTR					CurrentDirectory OPTIONAL,
	IN		LPSTARTUPINFOA			StartupInfo,
	OUT		LPPROCESS_INFORMATION	ProcessInformation)
{
	//
	// ANSI pseudo-console spawns are not supported by the provider. Fail
	// explicitly rather than starting the child without its terminal.
	//

	if ((CreationFlags & EXTENDED_STARTUPINFO_PRESENT) && KxBasepIsPtyLoaded() &&
		Pty.Has((LPSTARTUPINFOW) StartupInfo, CreationFlags)) {

		if (ProcessInformation) {
			RtlZeroMemory(ProcessInformation, sizeof(*ProcessInformation));
		}

		SetLastError(ERROR_NOT_SUPPORTED);
		return FALSE;
	}

	return CreateProcessA(
		ApplicationName, CommandLine, ProcessAttributes, ThreadAttributes,
		InheritHandles, CreationFlags, Environment, CurrentDirectory,
		StartupInfo, ProcessInformation);
}

KXBASEAPI BOOL WINAPI Ext_CreateProcessAsUserW(
	IN		HANDLE					Token OPTIONAL,
	IN		LPCWSTR					ApplicationName OPTIONAL,
	IN OUT	LPWSTR					CommandLine OPTIONAL,
	IN		LPSECURITY_ATTRIBUTES	ProcessAttributes OPTIONAL,
	IN		LPSECURITY_ATTRIBUTES	ThreadAttributes OPTIONAL,
	IN		BOOL					InheritHandles,
	IN		DWORD					CreationFlags,
	IN		LPVOID					Environment OPTIONAL,
	IN		LPCWSTR					CurrentDirectory OPTIONAL,
	IN		LPSTARTUPINFOW			StartupInfo,
	OUT		LPPROCESS_INFORMATION	ProcessInformation)
{
	if ((CreationFlags & EXTENDED_STARTUPINFO_PRESENT) && KxBasepIsPtyLoaded() &&
		Pty.Has(StartupInfo, CreationFlags)) {

		if (!Token) {
			BOOL Handled;
			BOOL Result;

			Handled = FALSE;

			Result = Pty.Process(
				ApplicationName, CommandLine, ProcessAttributes, ThreadAttributes,
				InheritHandles, CreationFlags, Environment, CurrentDirectory,
				StartupInfo, ProcessInformation, &Handled);

			if (Handled) {
				return Result;
			}
		}

		if (ProcessInformation) {
			RtlZeroMemory(ProcessInformation, sizeof(*ProcessInformation));
		}

		KxBasepProcTrace("CreateProcessAsUserW pty rejected token=%p flags=%08lx\r\n", Token, CreationFlags);
		SetLastError(ERROR_NOT_SUPPORTED);
		return FALSE;
	}

	//
	// NT 6.0 kernel32 does not export CreateProcessAsUserW (advapi32 does);
	// importing it from kernel32 would make KxBase fail to load.
	//

	{
		STATIC PVOID NativeCreateProcessAsUserW = NULL;
		typedef BOOL (WINAPI *PFN)(HANDLE, LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES,
								   BOOL, DWORD, LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION);
		PFN Native;

		Native = (PFN) NativeCreateProcessAsUserW;

		if (!Native) {
			HMODULE Advapi32;

			Advapi32 = GetModuleHandleW(L"advapi32.dll");
			if (!Advapi32) {
				Advapi32 = LoadLibraryW(L"advapi32.dll");
			}

			if (Advapi32) {
				Native = (PFN) GetProcAddress(Advapi32, "CreateProcessAsUserW");
			}

			if (!Native) {
				SetLastError(ERROR_PROC_NOT_FOUND);
				return FALSE;
			}

			NativeCreateProcessAsUserW = (PVOID) Native;
		}

		{
			BOOL Result;

			Result = Native(
				Token, ApplicationName, CommandLine, ProcessAttributes, ThreadAttributes,
				InheritHandles, CreationFlags, Environment, CurrentDirectory,
				StartupInfo, ProcessInformation);

			KxBasepTraceCreateProcess("CreateProcessAsUserW", Result, Token, ProcessAttributes, ThreadAttributes,
				InheritHandles, CreationFlags, Environment, (PVOID) CurrentDirectory, StartupInfo);

			return Result;
		}
	}
}
