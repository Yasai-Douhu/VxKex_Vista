#include "buildcfg.h"
#include "kxbasep.h"

KXBASEAPI BOOL WINAPI GetProcessInformation(
	IN	HANDLE						ProcessHandle,
	IN	PROCESS_INFORMATION_CLASS	ProcessInformationClass,
	OUT	PVOID						ProcessInformation,
	IN	ULONG						ProcessInformationSize)
{
	// TODO
	BaseSetLastNTError(STATUS_NOT_IMPLEMENTED);
	return FALSE;
}

KXBASEAPI BOOL WINAPI SetProcessInformation(
	IN	HANDLE						ProcessHandle,
	IN	PROCESS_INFORMATION_CLASS	ProcessInformationClass,
	IN	PVOID						ProcessInformation,
	IN	ULONG						ProcessInformationSize)
{
	// TODO
	BaseSetLastNTError(STATUS_NOT_IMPLEMENTED);
	return FALSE;
}

KXBASEAPI BOOL WINAPI SetProcessDefaultCpuSets(
	IN	HANDLE	ProcessHandle,
	IN	PULONG	CpuSetIds,
	IN	ULONG	NumberOfCpuSetIds)
{
	if (CpuSetIds == NULL) {
		if (NumberOfCpuSetIds != 0) {
			BaseSetLastNTError(STATUS_INVALID_PARAMETER);
			return FALSE;
		}
	}

	return TRUE;
}

KXBASEAPI BOOL WINAPI SetProcessDefaultCpuSetMasks(
	IN	HANDLE			ProcessHandle,
	IN	PGROUP_AFFINITY	CpuSetMasks,
	IN	ULONG			NumberOfCpuSetMasks)
{
	if (CpuSetMasks == NULL) {
		if (NumberOfCpuSetMasks != 0) {
			BaseSetLastNTError(STATUS_INVALID_PARAMETER);
			return FALSE;
		}
	}

	return TRUE;
}

KXBASEAPI BOOL WINAPI GetProcessDefaultCpuSets(
	IN	HANDLE	ProcessHandle,
	OUT	PULONG	CpuSetIds,
	IN	ULONG	CpuSetIdArraySize,
	OUT	PULONG	ReturnCount)
{
	*ReturnCount = 0;

	if (CpuSetIds == NULL) {
		if (CpuSetIdArraySize != 0) {
			BaseSetLastNTError(STATUS_INVALID_PARAMETER);
			return FALSE;
		}
	}

	return TRUE;
}

KXBASEAPI BOOL WINAPI GetProcessDefaultCpuSetMasks(
	IN	HANDLE			ProcessHandle,
	OUT	PGROUP_AFFINITY	CpuSetMasks,
	IN	ULONG			CpuSetMaskArraySize,
	OUT	PULONG			ReturnCount)
{
	*ReturnCount = 0;

	if (CpuSetMasks == NULL) {
		if (CpuSetMaskArraySize != 0) {
			BaseSetLastNTError(STATUS_INVALID_PARAMETER);
			return FALSE;
		}
	}

	return TRUE;
}

KXBASEAPI BOOL WINAPI SetProcessMitigationPolicy(
	IN	PROCESS_MITIGATION_POLICY	MitigationPolicy,
	IN	PVOID						Buffer,
	IN	SIZE_T						BufferCb)
{
	//
	// Note that Windows 7 has SetProcessDEPPolicy but it doesn't do anything
	// for x64.
	//

	if (KexRtlCurrentProcessBitness() == 32 && MitigationPolicy == ProcessDEPPolicy) {
		PPROCESS_MITIGATION_DEP_POLICY DepPolicy;

		if (BufferCb != sizeof(PROCESS_MITIGATION_DEP_POLICY)) {
			BaseSetLastNTError(STATUS_INVALID_BUFFER_SIZE);
			return FALSE;
		}

		DepPolicy = (PPROCESS_MITIGATION_DEP_POLICY) Buffer;

		if (DepPolicy->Flags.ReservedFlags) {
			BaseSetLastNTError(STATUS_INVALID_PARAMETER);
			return FALSE;
		}

		return SetProcessDEPPolicy(DepPolicy->Flags.AsUlong);
	} else {
		KexLogWarningEvent(
			L"SetProcessMitigationPolicy called with unsupported MitigationPolicy value %d",
			MitigationPolicy);

		// Fall through and pretend we succeeded.
	}

	return TRUE;
}

KXBASEAPI BOOL WINAPI GetProcessMitigationPolicy(
	IN	HANDLE						ProcessHandle,
	IN	PROCESS_MITIGATION_POLICY	MitigationPolicy,
	OUT	PVOID						Buffer,
	IN	SIZE_T						BufferCb)
{
	if (MitigationPolicy == ProcessMitigationOptionsMask) {
		PULONGLONG Mask;

		//
		// Buffer is a pointer to either one or two ULONGLONGs.
		// The first one contains PROCESS_CREATION_MITIGATION_POLICY_*.
		// The second one if present contains PROCESS_CREATION_MITIGATION_POLICY2_*
		//

		if (BufferCb != 8 && BufferCb != 16) {
			BaseSetLastNTError(STATUS_INVALID_PARAMETER);
			return FALSE;
		}

		Mask = (PULONGLONG) Buffer;

		Mask[0] = PROCESS_CREATION_MITIGATION_POLICY_VALID_MASK;

		if (BufferCb > 8) {
			Mask[1] = 0;
		}

		return TRUE;
	} else if (MitigationPolicy == ProcessSystemCallDisablePolicy) {
		PPROCESS_MITIGATION_SYSTEM_CALL_DISABLE_POLICY SystemCallPolicy;

		if (BufferCb != sizeof(PROCESS_MITIGATION_SYSTEM_CALL_DISABLE_POLICY)) {
			BaseSetLastNTError(STATUS_INVALID_PARAMETER);
			return FALSE;
		}

		SystemCallPolicy = (PPROCESS_MITIGATION_SYSTEM_CALL_DISABLE_POLICY) Buffer;

		//
		// Always set this to 0 because Win7 does not support disabling win32k or
		// any other syscalls.
		//

		SystemCallPolicy->Flags = 0;

		return TRUE;
	} else if (MitigationPolicy == ProcessDEPPolicy) {
		BOOLEAN Success;
		PPROCESS_MITIGATION_DEP_POLICY DepPolicy;
		BOOL Permanent;

		if (BufferCb != sizeof(PROCESS_MITIGATION_DEP_POLICY)) {
			BaseSetLastNTError(STATUS_INVALID_BUFFER_SIZE);
			return FALSE;
		}

		DepPolicy = (PPROCESS_MITIGATION_DEP_POLICY) Buffer;

		Success = GetProcessDEPPolicy(
			NtCurrentProcess(),
			&DepPolicy->Flags.AsUlong,
			&Permanent);

		DepPolicy->Permanent = Permanent;
		return Success;
	} else if (MitigationPolicy == ProcessSystemCallDisablePolicy) {
		PPROCESS_MITIGATION_SYSTEM_CALL_DISABLE_POLICY SystemCallDisablePolicy;

		if (BufferCb != sizeof(PROCESS_MITIGATION_SYSTEM_CALL_DISABLE_POLICY)) {
			BaseSetLastNTError(STATUS_INVALID_BUFFER_SIZE);
			return FALSE;
		}

		SystemCallDisablePolicy = (PPROCESS_MITIGATION_SYSTEM_CALL_DISABLE_POLICY) Buffer;

		SystemCallDisablePolicy->DisallowWin32kSystemCalls = 0;
		SystemCallDisablePolicy->AuditDisallowWin32kSystemCalls = 0;
		SystemCallDisablePolicy->DisallowFsctlSystemCalls = 0;
		SystemCallDisablePolicy->AuditDisallowFsctlSystemCalls = 0;

		return TRUE;
	} else if (MitigationPolicy == ProcessSignaturePolicy) {
		PPROCESS_MITIGATION_BINARY_SIGNATURE_POLICY SignaturePolicy;

		if (BufferCb != sizeof(PROCESS_MITIGATION_BINARY_SIGNATURE_POLICY)) {
			BaseSetLastNTError(STATUS_INVALID_BUFFER_SIZE);
			return FALSE;
		}

		SignaturePolicy = (PPROCESS_MITIGATION_BINARY_SIGNATURE_POLICY) Buffer;

		SignaturePolicy->AuditMicrosoftSignedOnly = 0;
		SignaturePolicy->AuditStoreSignedOnly = 0;
		SignaturePolicy->MicrosoftSignedOnly = 0;
		SignaturePolicy->MitigationOptIn = 0;
		SignaturePolicy->StoreSignedOnly = 0;

		return TRUE;
	} else {
		KexLogWarningEvent(
			L"GetProcessMitigationPolicy called with unsupported MitigationPolicy value %d",
			MitigationPolicy);
	}

	BaseSetLastNTError(STATUS_NOT_SUPPORTED);
	return FALSE;
}

KXBASEAPI BOOL WINAPI IsProcessCritical(
	IN	HANDLE	ProcessHandle,
	OUT	PBOOL	Critical)
{
	ULONG BreakOnTermination = 0;
	NTSTATUS Status = NtQueryInformationProcess(ProcessHandle, ProcessBreakOnTermination,  &BreakOnTermination, sizeof(BreakOnTermination), NULL);
	if (NT_SUCCESS(Status)) {
		*Critical = BreakOnTermination != 0;
		return TRUE;
	}
	return FALSE;
}

KXBASEAPI BOOL WINAPI Ext_IsProcessInJob(
	IN	HANDLE	ProcessHandle,
	IN	HANDLE	JobHandle,
	OUT	PBOOL	IsInJob)
{
	//
	// APPSPECIFICHACK: Make Chromium non-official builds not meddle with the IAT.
	// See sandbox\policy\win\sandbox_win.cc SandboxWin::InitBrokerServices.
	// This function should only be called in one place.
	//

	if ((KexData->Flags & KEXDATA_FLAG_CHROMIUM) &&
		AshModuleBaseNameIs(ReturnAddress(), L"chrome.dll")) {

		ASSERT (ProcessHandle == NtCurrentProcess());
		ASSERT (JobHandle == NULL);
		ASSERT (IsInJob != NULL);

		KexLogDebugEvent(L"Returning fake IsProcessInJob return value for Chrome compatibility");

		if (ProcessHandle == NtCurrentProcess() &&
			JobHandle == NULL &&
			IsInJob != NULL) {

			*IsInJob = TRUE;
			return TRUE;
		}
	}

	return IsProcessInJob(ProcessHandle, JobHandle, IsInJob);
}

//
// NT 6.0 console handles belong to CSRSS, not the kernel handle table. A
// HANDLE_LIST that mixes them with pipes is accepted by the native function,
// but the child then gets invalid standard pipe handles (docs/git-console-
// clone.md). Rejecting such a list only helps callers that have a fallback
// (Git); Go, Python and others simply fail ("The parameter is incorrect").
//
// Instead, hand the native function a private copy without the console
// handles. A pipe-only list inherits correctly, and console handles still
// reach a child on the same console through STARTUPINFO, as they do on NT 6.0
// without any list. The caller's array is never modified. The copy must stay
// valid until CreateProcess, so it is kept per attribute list and released by
// DeleteProcThreadAttributeList (or when the same list is updated again).
//

#define KXP_MAX_FILTERED_LISTS 64

typedef struct _KXP_FILTERED_HANDLE_LIST {
	PPROC_THREAD_ATTRIBUTE_LIST	AttributeList;
	PHANDLE						Handles;
} KXP_FILTERED_HANDLE_LIST;

STATIC KXP_FILTERED_HANDLE_LIST FilteredHandleLists[KXP_MAX_FILTERED_LISTS];
STATIC RTL_SRWLOCK FilteredHandleListLock = {0};

STATIC BOOLEAN KxBasepIsLegacyConsoleHandle(
	IN	HANDLE	Handle)
{
	return (Handle != INVALID_HANDLE_VALUE &&
			((ULONG_PTR) Handle & 3) == 3 &&
			GetFileType(Handle) == FILE_TYPE_CHAR);
}

STATIC VOID KxBasepStoreFilteredHandleList(
	IN	PPROC_THREAD_ATTRIBUTE_LIST	AttributeList,
	IN	PHANDLE						Handles)
{
	ULONG Index;
	PHANDLE Previous;
	PHANDLE Evicted;

	Previous = NULL;
	Evicted = NULL;

	RtlAcquireSRWLockExclusive(&FilteredHandleListLock);

	for (Index = 0; Index < KXP_MAX_FILTERED_LISTS; ++Index) {
		if (FilteredHandleLists[Index].AttributeList == AttributeList) {
			Previous = FilteredHandleLists[Index].Handles;
			FilteredHandleLists[Index].Handles = Handles;
			goto Done;
		}
	}

	for (Index = 0; Index < KXP_MAX_FILTERED_LISTS; ++Index) {
		if (FilteredHandleLists[Index].AttributeList == NULL) {
			FilteredHandleLists[Index].AttributeList = AttributeList;
			FilteredHandleLists[Index].Handles = Handles;
			goto Done;
		}
	}

	//
	// Table full: callers that never delete their lists. Keep the newest
	// entry and intentionally leak the oldest copy (a few bytes) rather than
	// free memory that a pending CreateProcess might still reference.
	//

	Evicted = FilteredHandleLists[0].Handles;
	RtlMoveMemory(&FilteredHandleLists[0], &FilteredHandleLists[1],
				  sizeof(FilteredHandleLists[0]) * (KXP_MAX_FILTERED_LISTS - 1));
	FilteredHandleLists[KXP_MAX_FILTERED_LISTS - 1].AttributeList = AttributeList;
	FilteredHandleLists[KXP_MAX_FILTERED_LISTS - 1].Handles = Handles;
	UNREFERENCED_PARAMETER(Evicted);

Done:
	RtlReleaseSRWLockExclusive(&FilteredHandleListLock);

	if (Previous) {
		RtlFreeHeap(RtlProcessHeap(), 0, Previous);
	}
}

VOID KxBasepReleaseFilteredHandleList(
	IN	PPROC_THREAD_ATTRIBUTE_LIST	AttributeList)
{
	ULONG Index;
	PHANDLE Handles;

	Handles = NULL;

	if (!AttributeList) {
		return;
	}

	RtlAcquireSRWLockExclusive(&FilteredHandleListLock);

	for (Index = 0; Index < KXP_MAX_FILTERED_LISTS; ++Index) {
		if (FilteredHandleLists[Index].AttributeList == AttributeList) {
			Handles = FilteredHandleLists[Index].Handles;
			FilteredHandleLists[Index].AttributeList = NULL;
			FilteredHandleLists[Index].Handles = NULL;
			break;
		}
	}

	RtlReleaseSRWLockExclusive(&FilteredHandleListLock);

	if (Handles) {
		RtlFreeHeap(RtlProcessHeap(), 0, Handles);
	}
}

KXBASEAPI BOOL WINAPI Ext_UpdateProcThreadAttribute(
	IN OUT	PPROC_THREAD_ATTRIBUTE_LIST	AttributeList,
	IN		ULONG						Flags,
	IN		ULONG_PTR					Attribute,
	IN		PVOID						Value,
	IN		SIZE_T						Size,
	OUT		PVOID						PreviousValue OPTIONAL,
	OUT		PSIZE_T						ReturnSize OPTIONAL)
{
	BOOLEAN Success;
	BOOLEAN AlreadyTriedAgain;
	ULONG MitigationPolicy;
	BOOL PtyHandled;

	//
	// PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE goes to the ConPTY provider.
	//

	Success = (BOOLEAN) KxBasepConPtyUpdateAttribute(
		AttributeList, Flags, Attribute, Value, Size,
		PreviousValue, ReturnSize, &PtyHandled);

	if (PtyHandled) {
		KxBasepProcTrace("UpdateProcThreadAttribute(pty) list=%p attr=%Ix size=%Iu ok=%d err=%lu\r\n",
						 AttributeList, Attribute, Size, Success, Success ? 0 : GetLastError());
		return Success;
	}

	if (OriginalMajorVersion == 6 && OriginalMinorVersion == 0 &&
		Attribute == PROC_THREAD_ATTRIBUTE_HANDLE_LIST && Value &&
		Size != 0 && Size % sizeof(HANDLE) == 0) {

		SIZE_T Index;
		SIZE_T Count;
		SIZE_T Kept;
		PHANDLE Source;
		PHANDLE Filtered;
		BOOLEAN HasConsoleHandle;

		Source = (PHANDLE) Value;
		Count = Size / sizeof(HANDLE);
		HasConsoleHandle = FALSE;

		for (Index = 0; Index < Count; ++Index) {
			if (KxBasepIsLegacyConsoleHandle(Source[Index])) {
				HasConsoleHandle = TRUE;
				break;
			}
		}

		if (HasConsoleHandle) {
			Filtered = (PHANDLE) RtlAllocateHeap(RtlProcessHeap(), 0, Size);
			if (!Filtered) {
				SetLastError(ERROR_NOT_ENOUGH_MEMORY);
				return FALSE;
			}

			Kept = 0;

			for (Index = 0; Index < Count; ++Index) {
				if (!KxBasepIsLegacyConsoleHandle(Source[Index])) {
					Filtered[Kept++] = Source[Index];
				}
			}

			KexLogDebugEvent(
				L"Removed %Iu legacy console handle(s) from a HANDLE_LIST of %Iu.",
				Count - Kept, Count);

			if (Kept == 0) {
				//
				// Nothing kernel-side left to restrict. The standard handles
				// travel through STARTUPINFO; just don't add the attribute.
				//

				RtlFreeHeap(RtlProcessHeap(), 0, Filtered);
				return TRUE;
			}

			Success = UpdateProcThreadAttribute(
				AttributeList, Flags, Attribute, Filtered,
				Kept * sizeof(HANDLE), PreviousValue, ReturnSize);

			KxBasepProcTrace("UpdateProcThreadAttribute(handle list) list=%p kept=%Iu of %Iu ok=%d err=%lu\r\n",
							 AttributeList, Kept, Count, Success, Success ? 0 : GetLastError());

			if (Success) {
				KxBasepStoreFilteredHandleList(AttributeList, Filtered);
				KxBasepConPtyRecordAttribute(AttributeList, Attribute);
			} else {
				ULONG LastError = GetLastError();
				RtlFreeHeap(RtlProcessHeap(), 0, Filtered);
				SetLastError(LastError);
			}

			return Success;
		}
	}

	AlreadyTriedAgain = FALSE;

TryAgain:
	Success = UpdateProcThreadAttribute(
		AttributeList,
		Flags,
		Attribute,
		Value,
		Size,
		PreviousValue,
		ReturnSize);

	if (!Success) {
		ULONG LastError;

		// Save last-error code so we can restore it. The code below might modify it
		// by accident.
		LastError = GetLastError();

		// Vista does not accept this attribute, even for an empty policy.
		// After the existing supported-policy filtering, zero needs no action.
		if (AlreadyTriedAgain && LastError == ERROR_NOT_SUPPORTED &&
			OriginalMajorVersion == 6 && OriginalMinorVersion == 0 &&
			Attribute == PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY &&
			MitigationPolicy == 0) {
			return TRUE;
		}

		if (AlreadyTriedAgain) {
			KexLogWarningEvent(
				L"UpdateProcThreadAttribute failed despite modifying parameters.\r\n\r\n"
				L"Win32 error: (%d) %s",
				LastError, Win32ErrorAsString(LastError));

			ASSERT (FALSE);
		} else {
			if (LastError == ERROR_NOT_SUPPORTED) {
				switch (Attribute) {
				case PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY:
					//
					// Edit the mitigation policy and go try again.
					//

					if (!AlreadyTriedAgain) {
						KexLogDebugEvent(L"Unsupported mitigation policies specified. Stripping.");

						if (Size > sizeof(ULONG)) {
							ASSERT (Size == sizeof(ULONGLONG) || Size == 2 * sizeof(ULONGLONG));
							Size = sizeof(ULONG);
						}

						MitigationPolicy = (*(PULONG) Value) & PROCESS_CREATION_MITIGATION_POLICY_VALID_MASK;
						Value = &MitigationPolicy;
				
						AlreadyTriedAgain = TRUE;
						goto TryAgain;
					}
				
					break;
				default:
					// Just pretend we succeeded and hope nothing bad happens.
					// Most of the extra mitigation policies don't really do anything anyway,
					// so it should be fine to just pretend it succeeded.
					Success = TRUE;
					LastError = ERROR_SUCCESS;
					break;
				}
			}
		}

		SetLastError(LastError);
	}

	if (Success) {
		KxBasepConPtyRecordAttribute(AttributeList, Attribute);
	}

	KxBasepProcTrace("UpdateProcThreadAttribute list=%p flags=%lx attr=%Ix size=%Iu ok=%d err=%lu\r\n",
					 AttributeList, Flags, Attribute, Size, Success, Success ? 0 : GetLastError());

	return Success;
}
