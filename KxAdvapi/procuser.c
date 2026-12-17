///////////////////////////////////////////////////////////////////////////////
//
// Module Name:
//
//     procuser.c
//
// Abstract:
//
//     CreateProcessAsUser extensions for NT 6.0.
//
//     Starting with Windows 7, CreateProcessAsUser accepts an impersonation
//     token and converts it to a primary token internally. NT 6.0 fails such
//     calls with ERROR_BAD_TOKEN_TYPE. Network and S4U logons (LsaLogonUser,
//     LogonUser LOGON32_LOGON_NETWORK*) return impersonation tokens, and
//     Win32-OpenSSH starts every user session from such a token, so on Vista
//     the session child fails with "CreateProcessAsUserW failed error:1349".
//
//     Duplicate the token to a primary token and retry, as NT 6.1 does.
//
///////////////////////////////////////////////////////////////////////////////

#include "buildcfg.h"
#include <KexComm.h>

STATIC HANDLE KxAdvpGetPrimaryToken(
	IN	HANDLE	Token,
	OUT	PBOOL	Duplicated)
{
	TOKEN_TYPE Type;
	DWORD Length;
	HANDLE Primary;

	*Duplicated = FALSE;

	if (!Token ||
		!GetTokenInformation(Token, TokenType, &Type, sizeof(Type), &Length) ||
		Type != TokenImpersonation) {
		return Token;
	}

	if (!DuplicateTokenEx(Token, MAXIMUM_ALLOWED, NULL, SecurityImpersonation,
		TokenPrimary, &Primary)) {
		return Token;
	}

	*Duplicated = TRUE;
	return Primary;
}

BOOL WINAPI Ext_CreateProcessAsUserW(
	IN		HANDLE					Token,
	IN		PCWSTR					ApplicationName OPTIONAL,
	IN OUT	PWSTR					CommandLine OPTIONAL,
	IN		PSECURITY_ATTRIBUTES	ProcessAttributes OPTIONAL,
	IN		PSECURITY_ATTRIBUTES	ThreadAttributes OPTIONAL,
	IN		BOOL					InheritHandles,
	IN		DWORD					CreationFlags,
	IN		PVOID					Environment OPTIONAL,
	IN		PCWSTR					CurrentDirectory OPTIONAL,
	IN		LPSTARTUPINFOW			StartupInfo,
	OUT		LPPROCESS_INFORMATION	ProcessInformation)
{
	BOOL Success;
	BOOL Duplicated;
	DWORD Error;
	HANDLE Primary;

	Primary = KxAdvpGetPrimaryToken(Token, &Duplicated);

	Success = CreateProcessAsUserW(Primary, ApplicationName, CommandLine,
		ProcessAttributes, ThreadAttributes, InheritHandles, CreationFlags,
		Environment, CurrentDirectory, StartupInfo, ProcessInformation);

	if (Duplicated) {
		Error = GetLastError();
		CloseHandle(Primary);
		SetLastError(Error);
	}

	return Success;
}

BOOL WINAPI Ext_CreateProcessAsUserA(
	IN		HANDLE					Token,
	IN		PCSTR					ApplicationName OPTIONAL,
	IN OUT	PSTR					CommandLine OPTIONAL,
	IN		PSECURITY_ATTRIBUTES	ProcessAttributes OPTIONAL,
	IN		PSECURITY_ATTRIBUTES	ThreadAttributes OPTIONAL,
	IN		BOOL					InheritHandles,
	IN		DWORD					CreationFlags,
	IN		PVOID					Environment OPTIONAL,
	IN		PCSTR					CurrentDirectory OPTIONAL,
	IN		LPSTARTUPINFOA			StartupInfo,
	OUT		LPPROCESS_INFORMATION	ProcessInformation)
{
	BOOL Success;
	BOOL Duplicated;
	DWORD Error;
	HANDLE Primary;

	Primary = KxAdvpGetPrimaryToken(Token, &Duplicated);

	Success = CreateProcessAsUserA(Primary, ApplicationName, CommandLine,
		ProcessAttributes, ThreadAttributes, InheritHandles, CreationFlags,
		Environment, CurrentDirectory, StartupInfo, ProcessInformation);

	if (Duplicated) {
		Error = GetLastError();
		CloseHandle(Primary);
		SetLastError(Error);
	}

	return Success;
}
