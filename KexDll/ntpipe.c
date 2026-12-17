///////////////////////////////////////////////////////////////////////////////
//
// Module Name:
//
//     ntpipe.c
//
// Abstract:
//
//     NT 6.1 named pipe server semantics on NT 6.0.
//
//     Windows 7 changed NPFS so that a server pipe instance opened without
//     read or write data access starts in the disconnected state. Libraries
//     such as go-winio (Tailscale, containerd, Docker CLI, ...) rely on this:
//     ListenPipe creates a SYNCHRONIZE-only "first" instance that only owns
//     the pipe name and security descriptor, and then serves clients on later
//     instances. On NT 6.0 that first instance is listening, so the first
//     client connects to it and waits forever because no server ever
//     services it (e.g. the first "tailscale status" after tailscaled starts).
//
//     Go programs resolve ntdll exports through the real kernel32
//     LoadLibraryExW/GetProcAddress, bypassing the KxNt import rewrite, so the
//     ntdll stub itself is hooked. The original syscall stub is copied to a
//     private executable page and called from the hook.
//
// Environment:
//
//     Native x64, NT 6.0 only. Installed during KexDll initialization.
//
///////////////////////////////////////////////////////////////////////////////

#include "buildcfg.h"
#include "kexdllp.h"

#ifdef KEX_ARCH_X64

typedef NTSTATUS (NTAPI *PKEX_NT_CREATE_NAMED_PIPE_FILE) (
	OUT		PHANDLE				FileHandle,
	IN		ULONG				DesiredAccess,
	IN		POBJECT_ATTRIBUTES	ObjectAttributes,
	OUT		PIO_STATUS_BLOCK	IoStatusBlock,
	IN		ULONG				ShareAccess,
	IN		ULONG				CreateDisposition,
	IN		ULONG				CreateOptions,
	IN		ULONG				NamedPipeType,
	IN		ULONG				ReadMode,
	IN		ULONG				CompletionMode,
	IN		ULONG				MaximumInstances,
	IN		ULONG				InboundQuota,
	IN		ULONG				OutboundQuota,
	IN		PLONGLONG			DefaultTimeout OPTIONAL);

STATIC PKEX_NT_CREATE_NAMED_PIPE_FILE OriginalNtCreateNamedPipeFile = NULL;

// mov r10, rcx / mov eax, imm32 / syscall / ret
#define NT60_X64_SYSCALL_STUB_LENGTH 11

STATIC NTSTATUS NTAPI Ext_NtCreateNamedPipeFile(
	OUT		PHANDLE				FileHandle,
	IN		ULONG				DesiredAccess,
	IN		POBJECT_ATTRIBUTES	ObjectAttributes,
	OUT		PIO_STATUS_BLOCK	IoStatusBlock,
	IN		ULONG				ShareAccess,
	IN		ULONG				CreateDisposition,
	IN		ULONG				CreateOptions,
	IN		ULONG				NamedPipeType,
	IN		ULONG				ReadMode,
	IN		ULONG				CompletionMode,
	IN		ULONG				MaximumInstances,
	IN		ULONG				InboundQuota,
	IN		ULONG				OutboundQuota,
	IN		PLONGLONG			DefaultTimeout OPTIONAL)
{
	NTSTATUS Status;
	HANDLE PipeHandle;
	IO_STATUS_BLOCK DisconnectIosb;

	Status = OriginalNtCreateNamedPipeFile(
		FileHandle, DesiredAccess, ObjectAttributes, IoStatusBlock,
		ShareAccess, CreateDisposition, CreateOptions, NamedPipeType,
		ReadMode, CompletionMode, MaximumInstances, InboundQuota,
		OutboundQuota, DefaultTimeout);

	if (NT_SUCCESS(Status) && !(DesiredAccess & (FILE_READ_DATA | FILE_WRITE_DATA |
		GENERIC_READ | GENERIC_WRITE | GENERIC_ALL | MAXIMUM_ALLOWED))) {

		try {
			PipeHandle = *FileHandle;
		} except (EXCEPTION_EXECUTE_HANDLER) {
			return Status;
		}

		//
		// FSCTL_PIPE_DISCONNECT is FILE_ANY_ACCESS and completes synchronously.
		// Clients now receive ERROR_PIPE_BUSY for this instance and wait for a
		// real (read/write) server instance, exactly as on NT 6.1.
		//

		NtFsControlFile(
			PipeHandle, NULL, NULL, NULL, &DisconnectIosb,
			FSCTL_PIPE_DISCONNECT, NULL, 0, NULL, 0);
	}

	return Status;
}

VOID KexInstallNamedPipeCompatibilityHook(
	VOID)
{
	NTSTATUS Status;
	PBYTE Stub;
	PVOID Copy;
	SIZE_T Size;
	ULONG OldProtect;

	if (OriginalMajorVersion != 6 || OriginalMinorVersion != 0) {
		return;
	}

	Stub = (PBYTE) &NtCreateNamedPipeFile;

	//
	// Only hook the exact NT 6.0 x64 stub layout. The 14-byte hook fits in the
	// 16-byte aligned stub slot (11 bytes of code + 5 bytes of padding).
	//

	if (Stub[0] != 0x4C || Stub[1] != 0x8B || Stub[2] != 0xD1 || Stub[3] != 0xB8 ||
		Stub[8] != 0x0F || Stub[9] != 0x05 || Stub[10] != 0xC3 ||
		((ULONG_PTR) Stub & 15)) {

		KexLogWarningEvent(L"NtCreateNamedPipeFile has an unexpected stub layout; named pipe compatibility hook not installed.");
		return;
	}

	Copy = NULL;
	Size = NT60_X64_SYSCALL_STUB_LENGTH;

	Status = KexNtAllocateVirtualMemory(
		NtCurrentProcess(), &Copy, 0, &Size,
		MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);

	if (!NT_SUCCESS(Status)) {
		KexLogWarningEvent(
			L"Failed to allocate the NtCreateNamedPipeFile syscall stub.\r\n\r\n"
			L"NTSTATUS error code: %s",
			KexRtlNtStatusToString(Status));
		return;
	}

	KexRtlCopyMemory(Copy, Stub, NT60_X64_SYSCALL_STUB_LENGTH);

	Status = KexNtProtectVirtualMemory(
		NtCurrentProcess(), &Copy, &Size, PAGE_EXECUTE_READ, &OldProtect);

	if (!NT_SUCCESS(Status)) {
		KexLogWarningEvent(
			L"Failed to protect the NtCreateNamedPipeFile syscall stub.\r\n\r\n"
			L"NTSTATUS error code: %s",
			KexRtlNtStatusToString(Status));
		return;
	}

	OriginalNtCreateNamedPipeFile = (PKEX_NT_CREATE_NAMED_PIPE_FILE) Copy;

	Status = KexHkInstallBasicHook(Stub, Ext_NtCreateNamedPipeFile, NULL);

	if (NT_SUCCESS(Status)) {
		KexLogInformationEvent(L"Installed NT 6.1 named pipe server compatibility hook.");
	} else {
		KexLogWarningEvent(
			L"Failed to hook NtCreateNamedPipeFile.\r\n\r\n"
			L"NTSTATUS error code: %s",
			KexRtlNtStatusToString(Status));
	}
}

#else

VOID KexInstallNamedPipeCompatibilityHook(
	VOID)
{
	// The x86 stub layout differs (native and WOW64); not handled yet.
}

#endif
