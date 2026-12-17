///////////////////////////////////////////////////////////////////////////////
//
// Module Name:
//
//     avrf.c
//
// Abstract:
//
//     Functions for dealing with Application Verifier.
//
// Author:
//
//     vxiiduu (03-Nov-2022)
//
// Revision History:
//
//     vxiiduu              03-Nov-2022  Initial creation.
//     vxiiduu              05-Jan-2023  Convert to user friendly NTSTATUS.
//     vxiiduu              16-Mar-2024  Add more assertions.
//
///////////////////////////////////////////////////////////////////////////////

#include "buildcfg.h"
#include "kexdllp.h"

//
// Disable as many application verifier functionality as we can.
// This reduces the intrusiveness of VxKex, and also does stuff like stopping
// app verifier from intercepting some heap calls etc.
// Doesn't totally get rid of it though. We still can't totally unload verifier.dll
// without causing crashes.
//
NTSTATUS KexDisableAVrf(
	VOID)
{
	NTSTATUS Status;
	UNICODE_STRING VerifierDllName;
	PVOID VerifierDllBase;
	PDLL_INIT_ROUTINE VerifierDllMain;

	RtlInitConstantUnicodeString(&VerifierDllName, L"verifier.dll");

	Status = LdrGetDllHandle(NULL, NULL, &VerifierDllName, &VerifierDllBase);
	ASSERT (NT_SUCCESS(Status));

	if (!NT_SUCCESS(Status)) {
		// This function was probably already called.
		return STATUS_UNSUCCESSFUL;
	}

	Status = KexLdrFindDllInitRoutine(
		VerifierDllBase,
		(PPVOID) &VerifierDllMain);

	ASSERT (NT_SUCCESS(Status));

	if (NT_SUCCESS(Status) && VerifierDllMain != NULL) {
		BOOLEAN Result;
		try {
			Result = VerifierDllMain(VerifierDllBase, DLL_PROCESS_DETACH, NULL);
		} except (GetExceptionCode() == STATUS_ACCESS_VIOLATION) {
			Result = FALSE;
		}
		if (!Result) KexLogDetailEvent(L"Verifier.dll failed to de-initialize.");
	}

	NtCurrentPeb()->NtGlobalFlag &= ~(FLG_APPLICATION_VERIFIER | FLG_HEAP_PAGE_ALLOCS);

	Status = NtSetInformationProcess(
		NtCurrentProcess(),
		ProcessHandleTracing,
		NULL,
		0);

	ASSERT (NT_SUCCESS(Status));

	if (!NT_SUCCESS(Status)) {
		KexLogWarningEvent(
			L"Failed to disable process handle tracing.\r\n\r\n"
			L"NTSTATUS error code: %s",
			KexRtlNtStatusToString(Status));
	}

	return STATUS_SUCCESS;
}

//
// Vista only. verifier.dll stays initialized for the whole process (see
// Ext_NtContinue), and its heap thunks remain installed. During ExitProcess the
// loader sends verifier DLL_PROCESS_DETACH, which destroys its private heap and
// trackers, but the executable's TLS callbacks (e.g. Rust or C++ thread-local
// destructors) still run afterwards and call HeapFree through those thunks:
// verifier!AVrfLogInTracker then dereferences the freed tracker and faults
// recursively inside its own exception handler. Forward every notification
// except process detach, so verifier's state outlives all of its callers.
//
STATIC PDLL_INIT_ROUTINE KexpVerifierEntryPoint;

STATIC BOOLEAN NTAPI KexpVerifierEntryPointGuard(
	IN	PVOID	DllBase,
	IN	ULONG	Reason,
	IN	PVOID	Context)
{
	if (Reason == DLL_PROCESS_DETACH) {
		return TRUE;
	}

	return KexpVerifierEntryPoint(DllBase, Reason, Context);
}

VOID KexKeepAVrfAliveUntilExit(
	VOID)
{
	NTSTATUS Status;
	UNICODE_STRING VerifierDllName;
	PVOID VerifierDllBase;
	PLDR_DATA_TABLE_ENTRY Entry;

	if (KexpVerifierEntryPoint) {
		return;
	}

	RtlInitConstantUnicodeString(&VerifierDllName, L"verifier.dll");
	Status = LdrGetDllHandle(NULL, NULL, &VerifierDllName, &VerifierDllBase);
	if (!NT_SUCCESS(Status)) {
		return;
	}

	Status = LdrFindEntryForAddress(VerifierDllBase, &Entry);
	if (!NT_SUCCESS(Status) || !Entry->EntryPoint) {
		return;
	}

	KexpVerifierEntryPoint = (PDLL_INIT_ROUTINE) Entry->EntryPoint;
	Entry->EntryPoint = (PVOID) KexpVerifierEntryPointGuard;
	KexLogDetailEvent(L"verifier.dll process detach is suppressed for the process lifetime.");
}
