///////////////////////////////////////////////////////////////////////////////
//
// Module Name:
//
//     dllrewrt.c
//
// Abstract:
//
//     Contains routines related to DLL rewriting - more precisely, rewriting
//     the names of DLLs imported from a PE image (which itself may be an EXE
//     or a DLL).
//
// Author:
//
//     vxiiduu (18-Oct-2022)
//
// Revision History:
//
//     vxiiduu              18-Oct-2022  Initial creation.
//     vxiiduu              22-Oct-2022  Bound imports are now erased
//     vxiiduu              03-Nov-2022  Optimize KexRewriteImageImportDirectory
//     vxiiduu              05-Jan-2023  Convert to user friendly NTSTATUS.
//     vxiiduu              11-Feb-2024  Refactor DLL rewrite lookup code.
//     vxiiduu              13-Mar-2024  Move DLL redirects into a static table
//                                       instead of reading them from registry.
//     YuZhouRen            12-Jan-2025  Fix IE crash bug.
//
///////////////////////////////////////////////////////////////////////////////

#include "buildcfg.h"
#include "kexdllp.h"

STATIC PKEX_SMP_STRING_MAPPER DllRewriteStringMapper = NULL;

// This header file contains the definition of the DLL rewrite table.
#include "redirects.h"

NTSTATUS KexAddDllRewriteEntry(
	IN	PCUNICODE_STRING	DllName,
	IN	PCUNICODE_STRING	RewrittenDllName)
{
	ASSUME (DllRewriteStringMapper != NULL);
	ASSUME (VALID_UNICODE_STRING(DllName));
	ASSUME (VALID_UNICODE_STRING(RewrittenDllName));

	return SmpInsertEntryStringMapper(
		DllRewriteStringMapper,
		DllName,
		RewrittenDllName);
}

NTSTATUS KexRemoveDllRewriteEntry(
	IN	PCUNICODE_STRING	DllName)
{
	ASSUME (DllRewriteStringMapper != NULL);
	ASSUME (VALID_UNICODE_STRING(DllName));

	return SmpRemoveEntryStringMapper(
		DllRewriteStringMapper,
		DllName);
}

//
// Initialize the DLL rewrite subsystem.
//

NTSTATUS KexInitializeDllRewrite(
	VOID)
{
	NTSTATUS Status;
	ULONG Index;
	WCHAR IEPath[MAX_PATH] = L"X:\\Program Files\\Internet Explorer\\iexplore.exe";
	WCHAR IEPath_x86[MAX_PATH] = L"X:\\Program Files (x86)\\Internet Explorer\\iexplore.exe";
	BOOL IsIE;

	IEPath[0] = KexData->WinDir.Buffer[0];
	IEPath_x86[0] = KexData->WinDir.Buffer[0];
	IsIE = StringEqualI(NtCurrentPeb()->ProcessParameters->ImagePathName.Buffer, IEPath) || StringEqualI(NtCurrentPeb()->ProcessParameters->ImagePathName.Buffer, IEPath_x86);
	if (IsIE) KexLogInformationEvent(L"This is an IE process, kernel32 will not be redirected, or this process might crash.");

	ASSERT (DllRewriteStringMapper == NULL);

	//
	// Create the DLL rewrite string mapper.
	//

	Status = SmpCreateStringMapper(
		&DllRewriteStringMapper,
		KEX_SMP_STRING_MAPPER_CASE_INSENSITIVE_KEYS);

	ASSERT (NT_SUCCESS(Status));

	if (!NT_SUCCESS(Status)) {
		return Status;
	}

	ASSERT (DllRewriteStringMapper != NULL);

	//
	// Populate the DLL rewrite string mapper.
	//

	ForEachArrayItem (DllRedirects, Index) {
		ASSERT (VALID_UNICODE_STRING(&DllRedirects[Index][0]));
		ASSERT (VALID_UNICODE_STRING(&DllRedirects[Index][1]));

		unless (IsIE && DllRedirects[Index][0].Buffer == L"kernel32") {
			Status = KexAddDllRewriteEntry(
				&DllRedirects[Index][0],
				&DllRedirects[Index][1]);

			ASSERT (NT_SUCCESS(Status));

			if (!NT_SUCCESS(Status)) return Status;
		}
	}

	//
	// Add the Kex32 or Kex64 directory to the default loader search path.
	//
	
	Status = KexpAddKex3264ToDllPath();
	ASSERT (NT_SUCCESS(Status));

	if (!NT_SUCCESS(Status)) {
		//
		// This can happen if, for example, the user chooses to install VxKex into a
		// directory with a long path name.
		//
		
		KexLogErrorEvent(
			L"Failed to append Kex32/64 to the DLL search path.\r\n\r\n"
			L"NTSTATUS error code: %s",
			KexRtlNtStatusToString(Status));
	} else {
		KexLogInformationEvent(
			L"Successfully initialized DLL rewrite subsystem.\r\n\r\n"
			L"The new default DLL search path is:\r\n\r\n"
			L"\"%wZ\"",
			&NtCurrentPeb()->ProcessParameters->DllPath);
	}

	return Status;
}

//
// This function accepts DLL base names only. They may or may not have a .dll
// extension.
//
// Callers are forbidden from editing the contents of RewrittenDllName->Buffer.
// If you do that, then you will modify the entry inside the string mapper
// itself, and cause a lot of problems.
//
STATIC NTSTATUS KexpLookupDllRewriteEntry(
	IN	PCUNICODE_STRING		DllName,
	OUT	PUNICODE_STRING			RewrittenDllName)
{
	NTSTATUS Status;
	UNICODE_STRING CleanDllName;
	UNICODE_STRING DotDll;
	UNICODE_STRING ApiPrefix;
	UNICODE_STRING ExtPrefix;
	USHORT MaximumRewrittenLength;

	ASSERT (DllRewriteStringMapper != NULL);
	ASSERT (VALID_UNICODE_STRING(DllName));
	ASSERT (RewrittenDllName != NULL);

	CleanDllName = *DllName;

	RtlInitConstantUnicodeString(&DotDll, L".dll");
	RtlInitConstantUnicodeString(&ApiPrefix, L"api-");
	RtlInitConstantUnicodeString(&ExtPrefix, L"ext-");

	//
	// If the name of the DLL has a .dll extension, shorten the length of it
	// so that it doesn't have a .dll extension anymore.
	// This allows image files to import from DLLs with no extension without
	// choking up the dll rewrite.
	//

	MaximumRewrittenLength = CleanDllName.Length;

	if (KexRtlUnicodeStringEndsWith(&CleanDllName, &DotDll, TRUE)) {
		CleanDllName.Length -= KexRtlUnicodeStringCch(&DotDll) * sizeof(WCHAR);
	}

	//
	// If the name of the DLL starts with "api-" or "ext-" (i.e. it's an API set DLL),
	// then remove the -lX-Y-Z suffix as well.
	// This code will have to be revised when API sets start appearing with
	// individual X-Y-Z numbers greater than 9.
	//

	if (RtlPrefixUnicodeString(&ApiPrefix, &CleanDllName, TRUE) ||
		RtlPrefixUnicodeString(&ExtPrefix, &CleanDllName, TRUE)) {

		CleanDllName.Length -= 7 * sizeof(WCHAR);
	}

	//
	// Now look up the DLL in the DLL rewrite string mapper to see whether we
	// have a rewrite entry for it.
	//

	Status = SmpLookupEntryStringMapper(
		DllRewriteStringMapper,
		&CleanDllName,
		RewrittenDllName);

	ASSERT (NT_SUCCESS(Status) || Status == STATUS_STRING_MAPPER_ENTRY_NOT_FOUND);

	if (!NT_SUCCESS(Status)) {
		return Status;
	}

	//
	// Check to see that the cch of the rewritten DLL is not greater than the
	// cch of the original DLL. This shouldn't happen unless someone has made
	// a mistake with the DLL rewrite table.
	//

	ASSERT (RewrittenDllName->Length <= MaximumRewrittenLength);
	ASSERT (VALID_UNICODE_STRING(RewrittenDllName));

	return STATUS_SUCCESS;
}

//
// Rewrite a DLL name based on the string mapper entries.
// This function is meant to operate directly on the import directories of
// loaded images, not for general use.
//
STATIC NTSTATUS KexpRewriteImportTableDllNameInPlace(
	IN OUT	PANSI_STRING			AnsiDllName)
{
	NTSTATUS Status;
	UNICODE_STRING DllName;
	UNICODE_STRING RewrittenDllName;
	BOOLEAN HaveModifiedPageProtection;
	PVOID BaseAddress;
	SIZE_T RegionSize;
	ULONG OldProtect;

	HaveModifiedPageProtection = FALSE;

	ASSERT (AnsiDllName != NULL);
	ASSERT (AnsiDllName->Length != 0);
	ASSERT (AnsiDllName->MaximumLength >= AnsiDllName->Length);
	ASSERT (AnsiDllName->Buffer != NULL);

	//
	// This Unicode DLL name gets allocated from the heap.
	// We have to remember to free it.
	//
	
	Status = RtlAnsiStringToUnicodeString(&DllName, AnsiDllName, TRUE);
	ASSERT (NT_SUCCESS(Status));

	if (!NT_SUCCESS(Status)) {
		return Status;
	}

	//
	// Lookup the name of the DLL to see whether we should rewrite it.
	// If no entry was found in the string mapper, or another error occurred,
	// just return and leave the original DLL name un-modified.
	//

	Status = KexpLookupDllRewriteEntry(
		&DllName,
		&RewrittenDllName);

	ASSERT (NT_SUCCESS(Status) || Status == STATUS_STRING_MAPPER_ENTRY_NOT_FOUND);

	if (!NT_SUCCESS(Status)) {
		goto Exit;
	}

Retry:

	try {
		//
		// Convert to ANSI. This will result in RtlUnicodeStringToAnsiString writing
		// directly into the import table of an image file, so that's why we put
		// this code in a try-except block (in case we screwed up with memory access
		// flags earlier, or some weirdly formatted DLL file lays things out in an
		// unexpected way).
		//

		Status = RtlUnicodeStringToAnsiString(
			AnsiDllName,
			&RewrittenDllName,
			FALSE);

		ASSERT (NT_SUCCESS(Status));

	} except (GetExceptionCode() == STATUS_ACCESS_VIOLATION) {
		Status = GetExceptionCode();

		if (HaveModifiedPageProtection) {
			//
			// This shouldn't happen. We will check for it anyway to prevent an infinite
			// loop if NtProtectVirtualMemory somehow doesn't work.
			//

			ASSERT (FALSE);

			KexLogErrorEvent(
				L"Failed to rewrite DLL import (%wZ -> %wZ)\r\n\r\n"
				L"Encountered STATUS_ACCESS_VIOLATION twice even after changing page protections.",
				&DllName,
				&RewrittenDllName);

			goto Exit;
		}

		//
		// We have an access violation. This can occur with uncommonly formatted
		// executables or DLLs. In this case we can fix the issue by simply calling
		// NtProtectVirtualMemory to make the ANSI DLL name read-write.
		//

		BaseAddress = AnsiDllName->Buffer;
		RegionSize = AnsiDllName->Length;

		Status = NtProtectVirtualMemory(
			NtCurrentProcess(),
			&BaseAddress,
			&RegionSize,
			PAGE_READWRITE,
			&OldProtect);

		ASSERT (NT_SUCCESS(Status));

		if (!NT_SUCCESS(Status)) {
			KexLogErrorEvent(
				L"Failed to rewrite DLL import (%wZ -> %wZ)\r\n\r\n"
				L"Encountered STATUS_ACCESS_VIOLATION upon write to ANSI DLL name."
				L"While attempting to change memory protections, encountered %s.",
				&DllName,
				&RewrittenDllName,
				KexRtlNtStatusToString(Status));
		}

		// Record the fact that we've changed the page protections so we can undo
		// the changes later.
		HaveModifiedPageProtection = TRUE;
		goto Retry;
	}

	if (HaveModifiedPageProtection) {
		Status = NtProtectVirtualMemory(
			NtCurrentProcess(),
			&BaseAddress,
			&RegionSize,
			OldProtect,
			&OldProtect);

		ASSERT (NT_SUCCESS(Status));
	}

Exit:
	if (NT_SUCCESS(Status)) {
		KexLogDetailEvent(L"Rewrote DLL import: %wZ -> %wZ", &DllName, &RewrittenDllName);
	}

	RtlFreeUnicodeString(&DllName);
	return Status;
}

//
// Determine whether the imports of a particular DLL (identified by name and
// path) should be rewritten.
//
// Returns a pointer to the string mapper object which is to be used for
// rewriting the imports of the specified DLL. If this function returns NULL,
// it means the imports of the specified DLL must not be rewritten.
//
BOOLEAN KexShouldRewriteImportsOfDll(
	IN	PCUNICODE_STRING	FullDllName)
{
	NTSTATUS Status;
	UNICODE_STRING BaseDllName;

	//
	// Find the file name of the DLL.
	//

	Status = KexRtlPathFindFileName(FullDllName, &BaseDllName);
	ASSERT (NT_SUCCESS(Status));

	if (!NT_SUCCESS(Status)) {
		return FALSE;
	}

	if (RtlPrefixUnicodeString(&KexData->WinDir, FullDllName, TRUE)) {
		UNICODE_STRING Kernel;
		UNICODE_STRING Msvcp140;
		UNICODE_STRING ForcedDll;

		// WinHTTP/WinINet must see the KxCryp SSPI exports. On Vista/Server
		// 2008, secur32.dll queries SecurityProviders itself; later systems use
		// sspicli.dll. Rewrite either caller's Advapi import to reach KxAdvapi.
		RtlInitConstantUnicodeString(&ForcedDll, L"webio.dll");
		if (RtlEqualUnicodeString(&BaseDllName, &ForcedDll, TRUE)) return TRUE;
		RtlInitConstantUnicodeString(&ForcedDll, L"wininet.dll");
		if (RtlEqualUnicodeString(&BaseDllName, &ForcedDll, TRUE)) return TRUE;
		RtlInitConstantUnicodeString(&ForcedDll, L"sspicli.dll");
		if (RtlEqualUnicodeString(&BaseDllName, &ForcedDll, TRUE)) return TRUE;
		RtlInitConstantUnicodeString(&ForcedDll, L"secur32.dll");
		if (RtlEqualUnicodeString(&BaseDllName, &ForcedDll, TRUE)) return TRUE;

		//
		// The DLL is in the Windows directory.
		//

		if (KexData->IfeoParameters.WinVerSpoof > WinVerSpoofWin7) {
			UNICODE_STRING Iertutil;

			RtlInitConstantUnicodeString(&Iertutil, L"iertutil.dll");

			if (RtlEqualUnicodeString(&BaseDllName, &Iertutil, TRUE)) {
				//
				// iertutil.dll checks versions and can shit itself if the
				// version number is too high. So we need to rewrite its
				// imports so our KXBASE version functions get applied.
				//

				return TRUE;
			}
		}

		RtlInitConstantUnicodeString(&Kernel, L"kernel");

		if (RtlPrefixUnicodeString(&Kernel, &BaseDllName, TRUE)) {
			//
			// Rewrite the imports of kernelbase and kernel32. We want to do this
			// so that certain functions such as LoadLibrary and CreateFileMapping
			// end up going through KxNt (LdrLoadDll/NtCreateSection).
			//

			return TRUE;
		}

		RtlInitConstantUnicodeString(&Msvcp140, L"msvcp140");

		if (RtlPrefixUnicodeString(&Msvcp140, &BaseDllName, TRUE)) {
			// New versions of the Microsoft Visual C++ v14 Redistributable
			// are no longer compatible with Windows 7. These DLLs are installed
			// into system32, so we need to add such an exception here.

			return TRUE;
		}

		//
		// Otherwise, do not rewrite imports of Windows DLLs.
		//

		return FALSE;
	}

	//
	// If this DLL is a part of VxKex, do not rewrite its imports.
	// Note: Only the DLLs which start with "Kx" are considered part of VxKex.
	// Other DLLs within Kex32/Kex64 are just prebuilt DLLs from later versions
	// of Windows.
	//

	if (RtlPrefixUnicodeString(&KexData->KexDir, FullDllName, TRUE)) {

		if (KexRtlUnicodeStringCch(&BaseDllName) >= 2 &&
			ToUpper(BaseDllName.Buffer[0]) == 'K' &&
			ToUpper(BaseDllName.Buffer[1]) == 'X') {

			// This is a VxKex API extension DLL.
			return FALSE;
		}

		// Prebuilt DLL. Rewrite it and don't perform any further checks.
		return TRUE;
	}

	unless (KexData->IfeoParameters.DisableAppSpecific) {
		UNICODE_STRING TargetDllName;

		//
		// APPSPECIFICHACK: This is some sort of .NET DLL that will screw up if we
		// rewrite its imports. No idea why. What typically happens if you allow its
		// imports to be rewritten is you get a blank window that can be interacted
		// with (i.e. all the buttons and things are "working") but you just can't
		// see anything the app is drawing.
		//

		RtlInitConstantUnicodeString(&TargetDllName, L"wpfgfx_");

		if (RtlPrefixUnicodeString(&TargetDllName, &BaseDllName, TRUE)) {
			return FALSE;
		}

		//
		// APPSPECIFICHACK: Although Mirillis Action supports Windows 7, it installs
		// global hooks which cause crashes when dxgi is rewritten to kxdx.
		//

		if (KexRtlCurrentProcessBitness() == 64) {
			RtlInitConstantUnicodeString(&TargetDllName, L"action_x64.dll");
		} else {
			RtlInitConstantUnicodeString(&TargetDllName, L"action_x86.dll");
		}

		if (RtlEqualUnicodeString(&BaseDllName, &TargetDllName, TRUE)) {
			return FALSE;
		}
	}

	//
	// If there's no other rules that apply to this DLL, then we will rewrite
	// its imports.
	//

	return TRUE;
}

//
// On NT 6.0 the loader maps and binds kernel32 before our verifier provider
// initializes, so KexRewriteImageImportDirectory never sees kernel32 and its
// ntdll import cannot be renamed to kxnt. LoadLibrary and GetModuleHandle then
// bypass the DLL redirect table (e.g. LoadLibraryW("bcryptprimitives.dll")
// used by Chromium/Electron fails with ERROR_MOD_NOT_FOUND).
//
// Point the already-bound IAT slots at the KexDll implementations that KxNt
// would have forwarded to. Slots that do not hold
// the ntdll address (already rewritten, or hooked by someone else) are left
// alone, so this is idempotent.
//

//
// ntdll routines which KxNt forwards to a KexDll replacement and which NT 6.0
// kernel32 imports. Keep in sync with KxNt.def. NtCreateSection is required
// for Chromium's read-only shared memory (unnamed sections ignore their DACL).
//

//
// kernel32's dynamic loader calls (LoadLibrary*, GetModuleHandle*) must keep
// returning the real system DLL whenever it exists. The Kx* replacement DLLs
// only re-export what their importers use by name, so handing one out for e.g.
// GetModuleHandleA("SHELL32") breaks GetProcAddress by ordinal (NSIS 3 crashed
// calling an unrelated user32 function). Only names the system cannot resolve
// (bcryptprimitives, api-ms-win-*, ...) fall back to the DLL redirect table.
//

KEXAPI NTSTATUS NTAPI KexLdrLoadDll(
	IN	PCWSTR				DllPath OPTIONAL,
	IN	PULONG				DllCharacteristics OPTIONAL,
	IN	PCUNICODE_STRING	DllName,
	OUT	PPVOID				DllHandle);

KEXAPI NTSTATUS NTAPI KexLdrGetDllHandleEx(
	IN	ULONG				Flags,
	IN	PCWSTR				DllPath OPTIONAL,
	IN	PULONG				DllCharacteristics OPTIONAL,
	IN	PCUNICODE_STRING	DllName,
	OUT	PPVOID				DllHandle);

STATIC NTSTATUS NTAPI KexpKernel32LdrLoadDll(
	IN	PCWSTR				DllPath OPTIONAL,
	IN	PULONG				DllCharacteristics OPTIONAL,
	IN	PCUNICODE_STRING	DllName,
	OUT	PPVOID				DllHandle)
{
	NTSTATUS Status;

	Status = LdrLoadDll(DllPath, DllCharacteristics, DllName, DllHandle);

	if (Status == STATUS_DLL_NOT_FOUND) {
		Status = KexLdrLoadDll(DllPath, DllCharacteristics, DllName, DllHandle);
	}

	return Status;
}

STATIC NTSTATUS NTAPI KexpKernel32LdrGetDllHandleEx(
	IN	ULONG				Flags,
	IN	PCWSTR				DllPath OPTIONAL,
	IN	PULONG				DllCharacteristics OPTIONAL,
	IN	PCUNICODE_STRING	DllName,
	OUT	PPVOID				DllHandle)
{
	NTSTATUS Status;

	Status = LdrGetDllHandleEx(Flags, DllPath, DllCharacteristics, DllName, DllHandle);

	if (Status == STATUS_DLL_NOT_FOUND) {
		Status = KexLdrGetDllHandleEx(Flags, DllPath, DllCharacteristics, DllName, DllHandle);
	}

	return Status;
}

STATIC NTSTATUS NTAPI KexpKernel32LdrGetDllHandle(
	IN	PCWSTR				DllPath OPTIONAL,
	IN	PULONG				DllCharacteristics OPTIONAL,
	IN	PCUNICODE_STRING	DllName,
	OUT	PPVOID				DllHandle)
{
	// Vista's LdrGetDllHandle is LdrGetDllHandleEx(UNCHANGED_REFCOUNT, ...).
	return KexpKernel32LdrGetDllHandleEx(
		LDR_GET_DLL_HANDLE_EX_UNCHANGED_REFCOUNT,
		DllPath,
		DllCharacteristics,
		DllName,
		DllHandle);
}

typedef struct _KEXP_KERNEL32_OVERRIDE {
	PCSTR	NtdllName;
	PCSTR	KexDllExport;	// resolved from KexDll's exports when Local is NULL
	PVOID	Local;
} KEXP_KERNEL32_OVERRIDE;

STATIC CONST KEXP_KERNEL32_OVERRIDE KexpKernel32NtdllOverrides[] = {
	{ "LdrLoadDll",					NULL,								(PVOID) KexpKernel32LdrLoadDll },
	{ "LdrGetDllHandle",			NULL,								(PVOID) KexpKernel32LdrGetDllHandle },
	{ "LdrGetDllHandleEx",			NULL,								(PVOID) KexpKernel32LdrGetDllHandleEx },
	{ "LdrGetProcedureAddress",		"KexLdrGetProcedureAddress",		NULL },
	{ "NtCreateSection",			"Ext_NtCreateSection",				NULL },
	{ "NtAssignProcessToJobObject",	"Ext_NtAssignProcessToJobObject",	NULL },
	{ "NtQueryInformationThread",	"Ext_NtQueryInformationThread",		NULL },
};

NTSTATUS KexPatchBoundKernel32NtdllImports(
	VOID)
{
	NTSTATUS Status;
	UNICODE_STRING Kernel32Name;
	PVOID Kernel32;
	PIMAGE_NT_HEADERS NtHeaders;
	PIMAGE_DATA_DIRECTORY ImportDirectory;
	PIMAGE_IMPORT_DESCRIPTOR ImportDescriptor;
	ULONG PatchCount;
	ULONG Index;
	PVOID Ntdll;
	PVOID Map[ARRAYSIZE(KexpKernel32NtdllOverrides)][2];
	ULONG MapCount;

	RtlInitConstantUnicodeString(&Kernel32Name, L"kernel32.dll");
	Status = LdrGetDllHandle(NULL, NULL, &Kernel32Name, &Kernel32);

	if (!NT_SUCCESS(Status)) {
		// Not loaded yet: the DLL notification will rewrite its imports.
		return STATUS_SUCCESS;
	}

	Ntdll = KexData->SystemDllBase;
	MapCount = 0;

	for (Index = 0; Index < ARRAYSIZE(KexpKernel32NtdllOverrides); ++Index) {
		ANSI_STRING Name;
		PVOID Original;
		PVOID Replacement;

		RtlInitAnsiString(&Name, KexpKernel32NtdllOverrides[Index].NtdllName);
		if (!NT_SUCCESS(LdrGetProcedureAddress(Ntdll, &Name, 0, &Original))) continue;

		Replacement = KexpKernel32NtdllOverrides[Index].Local;

		if (!Replacement) {
			RtlInitAnsiString(&Name, KexpKernel32NtdllOverrides[Index].KexDllExport);
			if (!NT_SUCCESS(LdrGetProcedureAddress(KexData->KexDllBase, &Name, 0, &Replacement))) continue;
		}

		Map[MapCount][0] = Original;
		Map[MapCount][1] = Replacement;
		++MapCount;
	}

	Status = RtlImageNtHeaderEx(
		RTL_IMAGE_NT_HEADER_EX_FLAG_NO_RANGE_CHECK,
		Kernel32,
		0,
		&NtHeaders);

	if (!NT_SUCCESS(Status)) {
		return Status;
	}

	ImportDirectory = &NtHeaders->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];

	if (NtHeaders->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_IMPORT ||
		ImportDirectory->VirtualAddress == 0) {

		return STATUS_IMAGE_NO_IMPORT_DIRECTORY;
	}

	PatchCount = 0;
	ImportDescriptor = (PIMAGE_IMPORT_DESCRIPTOR) RVA_TO_VA(Kernel32, ImportDirectory->VirtualAddress);

	for (; ImportDescriptor->Name != 0; ++ImportDescriptor) {
		PULONG_PTR Thunk;

		if (!StringEqualIA((PCSTR) RVA_TO_VA(Kernel32, ImportDescriptor->Name), "ntdll.dll") ||
			ImportDescriptor->FirstThunk == 0) {

			continue;
		}

		for (Thunk = (PULONG_PTR) RVA_TO_VA(Kernel32, ImportDescriptor->FirstThunk); *Thunk; ++Thunk) {
			for (Index = 0; Index < MapCount; ++Index) {
				PVOID BaseAddress;
				SIZE_T RegionSize;
				ULONG OldProtect;

				if (*Thunk != (ULONG_PTR) Map[Index][0]) {
					continue;
				}

				BaseAddress = Thunk;
				RegionSize = sizeof(*Thunk);

				Status = NtProtectVirtualMemory(
					NtCurrentProcess(),
					&BaseAddress,
					&RegionSize,
					PAGE_READWRITE,
					&OldProtect);

				if (!NT_SUCCESS(Status)) {
					return Status;
				}

				*Thunk = (ULONG_PTR) Map[Index][1];
				++PatchCount;

				BaseAddress = Thunk;
				RegionSize = sizeof(*Thunk);

				NtProtectVirtualMemory(
					NtCurrentProcess(),
					&BaseAddress,
					&RegionSize,
					OldProtect,
					&OldProtect);

				break;
			}
		}
	}

	KexLogInformationEvent(
		L"Redirected %lu bound kernel32 ntdll import(s) to KexDll.",
		PatchCount);

	return STATUS_SUCCESS;
}

NTSTATUS KexRewriteImageImportDirectory(
	IN	PVOID					ImageBase,
	IN	PCUNICODE_STRING		BaseImageName,
	IN	PCUNICODE_STRING		FullImageName)
{
	NTSTATUS Status;
	PIMAGE_NT_HEADERS NtHeaders;
	PIMAGE_FILE_HEADER CoffHeader;
	PIMAGE_OPTIONAL_HEADER OptionalHeader;
	PIMAGE_DATA_DIRECTORY ImportDirectory;
	PIMAGE_IMPORT_DESCRIPTOR ImportDescriptor;
	UNICODE_STRING Kernel32;
	UNICODE_STRING Secur32;
	BOOLEAN Secur32OnlyAdvapi;
	BOOLEAN AtLeastOneImportWasRewritten;
	ULONG OldProtect;

	AtLeastOneImportWasRewritten = FALSE;
	RtlInitConstantUnicodeString(&Secur32, L"secur32.dll");
	Secur32OnlyAdvapi = RtlEqualUnicodeString(BaseImageName, &Secur32, TRUE);

	ASSERT (DllRewriteStringMapper != NULL);
	ASSERT (ImageBase != NULL);
	ASSERT (VALID_UNICODE_STRING(BaseImageName));
	ASSERT (VALID_UNICODE_STRING(FullImageName));

	Status = RtlImageNtHeaderEx(
		RTL_IMAGE_NT_HEADER_EX_FLAG_NO_RANGE_CHECK,
		ImageBase,
		0,
		&NtHeaders);

	ASSERT (NT_SUCCESS(Status));

	if (!NT_SUCCESS(Status)) {
		return Status;
	}

	CoffHeader = &NtHeaders->FileHeader;
	OptionalHeader = &NtHeaders->OptionalHeader;
	ImportDirectory = &OptionalHeader->DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];

	if ((KexRtlCurrentProcessBitness() == 64) != (CoffHeader->Machine == 0x8664)) {
		//
		// 32-bit dll loaded in 64-bit process or vice versa
		// This can happen with resource-only DLLs, in which case there are no
		// imports to rewrite anyway. Many .NET dlls have this characteristic.
		//

		return STATUS_IMAGE_MACHINE_TYPE_MISMATCH;
	}

	if (OptionalHeader->NumberOfRvaAndSizes < (IMAGE_DIRECTORY_ENTRY_IMPORT + 1) ||
		ImportDirectory->VirtualAddress == 0) {
		//
		// There is no import directory in the image (e.g. resource-only DLL).
		//

		return STATUS_IMAGE_NO_IMPORT_DIRECTORY;
	}

	ImportDescriptor = (PIMAGE_IMPORT_DESCRIPTOR) RVA_TO_VA(ImageBase, ImportDirectory->VirtualAddress);

	if (ImportDescriptor->Name == 0) {
		//
		// There shouldn't be an import directory if it has no entries.
		//

		return STATUS_INVALID_IMAGE_FORMAT;
	}

	//
	// Set the entire section that contains the image import directory to read-write.
	//
	
	Status = KexLdrProtectImageImportSection(
		ImageBase,
		PAGE_READWRITE,
		&OldProtect);

	ASSERT (NT_SUCCESS(Status));

	if (!NT_SUCCESS(Status)) {
		return Status;
	}

	//
	// Check if this is kernel32.
	//

	RtlInitConstantUnicodeString(&Kernel32, L"kernel32.dll");

	if (RtlEqualUnicodeString(BaseImageName, &Kernel32, TRUE)) {
		PSTR NtdllImport;

		// Vista's kernel32 has a different import order from Windows 7.
		// Locate ntdll by name; indexing the terminator gives an RVA of zero
		// and would overwrite the image's DOS header.
		while (ImportDescriptor->Name != 0) {
			NtdllImport = (PSTR) RVA_TO_VA(ImageBase, ImportDescriptor->Name);
			if (StringEqualIA(NtdllImport, "ntdll.dll")) {
				RtlCopyMemory(NtdllImport, "kxnt.dll", sizeof("kxnt.dll"));
				AtLeastOneImportWasRewritten = TRUE;
				break;
			}
			++ImportDescriptor;
		}
		goto SkipNormalImportRewrite;
	}

	//
	// Walk through imports and rewrite each one if necessary.
	//

	do {
		PSTR DllNameBuffer;
		ANSI_STRING ImportedDllNameAnsi;

		DllNameBuffer = (PSTR) RVA_TO_VA(ImageBase, ImportDescriptor->Name);
		RtlInitAnsiString(&ImportedDllNameAnsi, DllNameBuffer);
		if (Secur32OnlyAdvapi && !StringEqualIA(DllNameBuffer, "advapi32.dll")) {
			continue;
		}

		Status = KexpRewriteImportTableDllNameInPlace(
			&ImportedDllNameAnsi);

		ASSERT (NT_SUCCESS(Status) || Status == STATUS_STRING_MAPPER_ENTRY_NOT_FOUND);

		if (NT_SUCCESS(Status)) {
			AtLeastOneImportWasRewritten = TRUE;
		}
	} while ((++ImportDescriptor)->Name != 0);

SkipNormalImportRewrite:

	// restore old permissions
	Status = KexLdrProtectImageImportSection(
		ImageBase,
		OldProtect,
		&OldProtect);

	ASSERT (NT_SUCCESS(Status));

	if (AtLeastOneImportWasRewritten) {
		PIMAGE_DATA_DIRECTORY BoundImportDirectory;
		PVOID DataDirectoryPtr;
		SIZE_T DataDirectorySize;

		//
		// A Bound Import Directory will cause process initialization to fail if we have rewritten
		// anything. So we simply zero it out.
		// Bound imports are a performance optimization, but basically we can't use it because
		// the bound import addresses are dependent on the "real" function addresses within the
		// imported DLL - and since we have replaced one or more imported DLLs, these pre-calculated
		// function addresses are no longer valid, so we just have to delete it.
		//

		BoundImportDirectory = &OptionalHeader->DataDirectory[IMAGE_DIRECTORY_ENTRY_BOUND_IMPORT];

		DataDirectoryPtr = BoundImportDirectory;
		DataDirectorySize = sizeof(IMAGE_DATA_DIRECTORY);

		Status = NtProtectVirtualMemory(
			NtCurrentProcess(),
			&DataDirectoryPtr,
			&DataDirectorySize,
			PAGE_READWRITE,
			&OldProtect);

		ASSERT (NT_SUCCESS(Status));

		if (!NT_SUCCESS(Status)) {
			return Status;
		}

		// Zero it out.
		RtlZeroMemory(BoundImportDirectory, sizeof(*BoundImportDirectory));

		Status = NtProtectVirtualMemory(
			NtCurrentProcess(),
			&DataDirectoryPtr,
			&DataDirectorySize,
			OldProtect,
			&OldProtect);

		ASSERT (NT_SUCCESS(Status));
	}

	return STATUS_SUCCESS;
}

//
// This function expects Win32 paths.
//
// The path may be omitted from the DllPath argument, i.e. "kernel32.dll".
// The rewritten path will always be a DLL base name without extension, for
// example "kxbase".
//
// The RewrittenDllPath argument must have the Buffer element set to an
// appropriate Unicode buffer, and the MaximumLength element set to the size
// in bytes of that buffer.
//
// It's OK to have DllPath->Buffer and RewrittenDllNameOut->Buffer point to
// the same buffer. However, DllPath and RewrittenDllNameOut must not point
// to the same UNICODE_STRING structure.
//

NTSTATUS KexRewriteDllPath(
	IN	PCUNICODE_STRING	DllPath,
	OUT	PUNICODE_STRING		RewrittenDllNameOut)
{
	NTSTATUS Status;
	UNICODE_STRING DllFileName;
	UNICODE_STRING RewrittenDllName;

	//
	// Validate parameters.
	//

	ASSERT (DllRewriteStringMapper != NULL);

	ASSERT (VALID_UNICODE_STRING(DllPath));
	ASSERT (DllPath->Length != 0);
	ASSERT (DllPath->Buffer != NULL);

	ASSERT (VALID_UNICODE_STRING(RewrittenDllNameOut));
	ASSERT (RewrittenDllNameOut->MaximumLength != 0);
	ASSERT (RewrittenDllNameOut->Buffer != NULL);

	ASSERT (DllPath != RewrittenDllNameOut);
	ASSERT (RewrittenDllNameOut->MaximumLength >= DllPath->Length);

	//
	// Set the output length to zero. We will append to it later.
	//

	RewrittenDllNameOut->Length = 0;

	//
	// Get the file-name component of the path.
	// If the path consists of only a filename, that's ok too.
	//

	Status = KexRtlPathFindFileName(
		DllPath,
		&DllFileName);

	ASSERT (NT_SUCCESS(Status));

	if (!NT_SUCCESS(Status)) {
		return Status;
	}

	//
	// If the original DLL path (when specified) is *not* in the Windows directory,
	// we will not rewrite this DLL name. VxKex only involves itself in replacing
	// Windows DLLs, not other DLLs bundled with the application.
	//

	if (DllFileName.Buffer != DllPath->Buffer) {
		// A full path was specified, not just a DLL name.

		if (!RtlPrefixUnicodeString(&KexData->WinDir, DllPath, TRUE)) {
			// the requested DLL isn't inside the Windows directory
			return STATUS_DLL_NOT_IN_SYSTEM_ROOT;
		}
	}

	//
	// Lookup the DLL rewrite entry.
	// Keep in mind that the output (RewrittenDllName) of this function
	// is a DLL base name without .dll extension, e.g. "kxbase".
	//

	Status = KexpLookupDllRewriteEntry(
		&DllFileName,
		&RewrittenDllName);

	ASSERT (NT_SUCCESS(Status) || Status == STATUS_STRING_MAPPER_ENTRY_NOT_FOUND);

	if (!NT_SUCCESS(Status)) {
		return Status;
	} 

	KexLogDebugEvent(
		L"DLL name or path was successfully rewritten: %wZ -> %wZ\r\n\r\n"
		L"Original DLL name or path: %wZ",
		&DllFileName,
		&RewrittenDllName,
		DllPath);

	RtlCopyUnicodeString(RewrittenDllNameOut, &RewrittenDllName);

	ASSERT (VALID_UNICODE_STRING(RewrittenDllNameOut));
	return Status;
}
