///////////////////////////////////////////////////////////////////////////////
//
// Module Name:
//
//     setcfg.c
//
// Abstract:
//
//     Contains functions for setting VxKex configuration.
//
// Author:
//
//     vxiiduu (02-Feb-2024)
//
// Environment:
//
//     Win32 mode. This code must be able to run without KexDll, as it is used
//     in KexSetup. This code must function properly when run under WOW64.
//
// Revision History:
//
//     vxiiduu              02-Feb-2024  Initial creation.
//
///////////////////////////////////////////////////////////////////////////////

#include "buildcfg.h"
#include <KexComm.h>
#include <KxCfgHlp.h>
#include <KexW32ML.h>
#include <VistaLaunch.h>

STATIC ULONG KxCfgpConfigureVistaLauncher(HKEY Key, PCWSTR Exe, BOOLEAN Enable)
{
	WCHAR Directory[MAX_PATH], Command[512], Existing[512], Owner[512];
	DWORD Type, Size;
	LONG Error;
	INT Length;
	OSVERSIONINFOW Version = {sizeof(Version)};
	RtlGetVersion(&Version);
	if (!Enable || Version.dwMajorVersion != 6 || Version.dwMinorVersion != 0 ||
		(!VistaUsesElectronLaunchProfile(Exe) && !VistaRequiresSubsystemLauncher(Exe)))
		return VistaRemoveManagedDebugger(Key);
	if (!KxCfgGetKexDir(Directory, ARRAYSIZE(Directory))) return GetLastError();
	Length = lstrlenW(Directory);
	// Console programs (Go/Rust CLIs, daemons) use VistaRunCon.exe so that their
	// console and redirected standard handles survive the launcher. Fall back
	// to VistaRun.exe for packages that do not ship the console launcher.
	if (VistaIsConsoleSubsystem(Exe)) {
		if (FAILED(StringCchCat(Directory, ARRAYSIZE(Directory), L"\\VistaRunCon.exe"))) return ERROR_FILENAME_EXCED_RANGE;
		if (GetFileAttributes(Directory) == INVALID_FILE_ATTRIBUTES) Directory[Length] = L'\0';
	}
	if (Directory[Length] == L'\0' &&
		FAILED(StringCchCat(Directory, ARRAYSIZE(Directory), L"\\VistaRun.exe"))) return ERROR_FILENAME_EXCED_RANGE;
	if (GetFileAttributes(Directory) == INVALID_FILE_ATTRIBUTES) return ERROR_FILE_NOT_FOUND;
	StringCchPrintf(Command, ARRAYSIZE(Command), L"\"%s\" --ifeo", Directory);
	Size = sizeof(Existing);
	Error = RegQueryValueEx(Key, L"Debugger", NULL, &Type, (BYTE *)Existing, &Size);
	if (Error != ERROR_FILE_NOT_FOUND) {
		if (Error) return Error;
		if (Type != REG_SZ || Size < 2 || Size > sizeof(Existing) || Size % 2 || Existing[Size / 2 - 1]) return ERROR_ALREADY_EXISTS;
		Size = sizeof(Owner);
		Error = RegQueryValueEx(Key, L"KEX_VistaDebugger", NULL, &Type, (BYTE *)Owner, &Size);
		if (Error || Type != REG_SZ || Size < 2 || Size > sizeof(Owner) || Size % 2 || Owner[Size / 2 - 1] || lstrcmpW(Owner, Existing))
			return ERROR_ALREADY_EXISTS;
	}
	// Record ownership before activating the command, so uninstall can recover.
	Error = RegWriteString(Key, NULL, L"KEX_VistaDebugger", Command);
	if (!Error) Error = RegWriteString(Key, NULL, L"Debugger", Command);
	return Error;
}

//
// Configure VxKex for a particular program according to the configuration data
// structure.
// Returns TRUE on success and FALSE on failure. Call GetLastError() to obtain
// more information.
//
KXCFGDECLSPEC BOOLEAN KXCFGAPI KxCfgSetConfiguration(
	IN	PCWSTR							ExeFullPath,
	IN	PKXCFG_PROGRAM_CONFIGURATION	Configuration,
	IN	HANDLE							TransactionHandle OPTIONAL)
{
	NTSTATUS Status;
	ULONG ErrorCode;
	BOOLEAN Success;
	HKEY KeyHandle;
	UNICODE_STRING ExeFullPathUS;

	WCHAR VerifierDlls[256];
	ULONG GlobalFlag;
	ULONG VerifierFlags;
	ULONG KEX_DisableForChild;
	ULONG KEX_DisableAppSpecific;
	ULONG KEX_WinVerSpoof;
	ULONG KEX_StrongVersionSpoof;

	ASSERT (ExeFullPath != NULL);
	ASSERT (ExeFullPath[0] != '\0');
	ASSERT (Configuration != NULL);

	if (KxCfgpElevationRequired()) {
		// Transactions cannot be applied cross-process. (Well, they can, but
		// we don't implement that kind of functionality because it's a huge pain
		// to get the transaction handles duplicated into elevated processes.
		// Plus, we don't need to do it.)
		ASSERT (TransactionHandle == NULL);

		return KxCfgpElevatedSetConfiguration(ExeFullPath, Configuration);
	}

	VerifierDlls[0] = '\0';

	//
	// The first thing to do is see whether we are doing the special case of
	// removing all the configuration values. A Configuration structure consisting
	// of all zeroes means deleting the VxKex configuration for a program.
	//

	if (Configuration->Enabled == FALSE &&
		Configuration->DisableForChild == FALSE &&
		Configuration->DisableAppSpecificHacks == FALSE &&
		Configuration->WinVerSpoof == WinVerSpoofNone &&
		Configuration->StrongSpoofOptions == 0) {

		return KxCfgDeleteConfiguration(ExeFullPath, TransactionHandle);
	}

	//
	// Step 1. Open or create the IFEO key for this program.
	//

	RtlInitUnicodeString(&ExeFullPathUS, ExeFullPath);

	Status = KxCfgpOpenIfeoKey(ExeFullPath, &KeyHandle);

	if (!NT_SUCCESS(Status)) {
		// Probably there is simply no IFEO key for this program.
		// So we will call a helper function that creates one for us.
		Success = KxCfgpCreateIfeoKeyForProgram(
			ExeFullPath,
			&KeyHandle,
			TransactionHandle);

		if (!Success) {
			return FALSE;
		}
	} else {
		// The key is opened read only by LdrOpenImageFileOptionsKey, and is
		// not transacted. Reopen read-write.
		Success = RegReOpenKey(&KeyHandle, KEY_READ | KEY_WRITE, TransactionHandle);
		if (!Success) {
			RegCloseKey(KeyHandle);
			return FALSE;
		}
	}

	//
	// Step 2. Set registry values.
	//

	RegReadI32(KeyHandle, NULL, L"GlobalFlag", &GlobalFlag);
	RegReadI32(KeyHandle, NULL, L"VerifierFlags", &VerifierFlags);
	
	RegReadString(
		KeyHandle,
		NULL,
		L"VerifierDlls",
		VerifierDlls,
		ARRAYSIZE(VerifierDlls));

	if (Configuration->Enabled == FALSE) {
		BOOLEAN KexDllRemovedFromVerifierDlls;

		//
		// 1. Remove KexDll from the list of VerifierDlls.
		// 2. If there are no more VerifierDlls, turn off Application Verifier.
		//

		KexDllRemovedFromVerifierDlls = KxCfgpRemoveKexDllFromVerifierDlls(VerifierDlls);

		if (KexDllRemovedFromVerifierDlls && VerifierDlls[0] == '\0') {
			GlobalFlag &= ~FLG_APPLICATION_VERIFIER;
			VerifierFlags = 0;
		}
	} else {
		//
		// 1. Add KexDll to the list of VerifierDlls.
		// 2. Turn on Application Verifier and set VerifierFlags to 0x80000000.
		//

		if (!StringSearchI(VerifierDlls, L"kexdll.dll")) {
			StringCchCat(
				VerifierDlls,
				ARRAYSIZE(VerifierDlls),
				VerifierDlls[0] == '\0' ? L"kexdll.dll" : L" kexdll.dll");
		}

		GlobalFlag |= FLG_APPLICATION_VERIFIER;
		VerifierFlags = 0x80000000;
	}

	KEX_DisableForChild		= Configuration->DisableForChild;
	KEX_DisableAppSpecific	= Configuration->DisableAppSpecificHacks;
	KEX_WinVerSpoof			= Configuration->WinVerSpoof;
	KEX_StrongVersionSpoof	= Configuration->StrongSpoofOptions;

	try {
		// Vista stores configuration by image basename. Retain the last configured
		// full path for the management UI; this does not change IFEO matching.
		ErrorCode = RegWriteString(KeyHandle, NULL, L"KEX_ConfigPath", ExeFullPath);
		if (ErrorCode) return FALSE;
		ErrorCode = KxCfgpConfigureVistaLauncher(KeyHandle, ExeFullPath,
			Configuration->Enabled && !Configuration->DisableAppSpecificHacks);
		if (ErrorCode) return FALSE;
		ErrorCode = RegWriteI32(KeyHandle, NULL, L"KEX_DisableForChild", KEX_DisableForChild);
		if (ErrorCode) {
			return FALSE;
		}

		ErrorCode = RegWriteI32(KeyHandle, NULL, L"KEX_DisableAppSpecific", KEX_DisableAppSpecific);
		if (ErrorCode) {
			return FALSE;
		}

		ErrorCode = RegWriteI32(KeyHandle, NULL, L"KEX_WinVerSpoof", KEX_WinVerSpoof);
		if (ErrorCode) {
			return FALSE;
		}

		ErrorCode = RegWriteI32(KeyHandle, NULL, L"KEX_StrongVersionSpoof", KEX_StrongVersionSpoof);
		if (ErrorCode) {
			return FALSE;
		}

		ErrorCode = RegWriteI32(KeyHandle, NULL, L"GlobalFlag", GlobalFlag);
		if (ErrorCode) {
			return FALSE;
		}

		ErrorCode = RegWriteI32(KeyHandle, NULL, L"VerifierFlags", VerifierFlags);
		if (ErrorCode) {
			return FALSE;
		}

		ErrorCode = RegWriteString(
			KeyHandle,
			NULL,
			L"VerifierDlls",
			VerifierDlls);

		if (ErrorCode) {
			return FALSE;
		}
	} finally {
		RegCloseKey(KeyHandle);
		SetLastError(ErrorCode);
	}

	return TRUE;
}
