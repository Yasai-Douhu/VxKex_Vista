///////////////////////////////////////////////////////////////////////////////
//
// Module Name:
//
//     lsalocal.c
//
// Abstract:
//
//     LookupAccountNameLocal* / LookupAccountSidLocal* (Windows 7,
//     api-ms-win-security-lsalookup). They were forwarded to sechost.dll,
//     which does not exist on NT 6.0 (a forwarder to a missing DLL makes the
//     Vista loader fail the whole importing module). The "Local" variants are
//     the lookups with no remote system name, so map them to that.
//
///////////////////////////////////////////////////////////////////////////////

#include "buildcfg.h"
#include <KexComm.h>

BOOL WINAPI Ext_LookupAccountNameLocalA(
	LPCSTR AccountName, PSID Sid, LPDWORD SidSize,
	LPSTR DomainName, LPDWORD DomainSize, PSID_NAME_USE Use)
{
	return LookupAccountNameA(NULL, AccountName, Sid, SidSize, DomainName, DomainSize, Use);
}

BOOL WINAPI Ext_LookupAccountNameLocalW(
	LPCWSTR AccountName, PSID Sid, LPDWORD SidSize,
	LPWSTR DomainName, LPDWORD DomainSize, PSID_NAME_USE Use)
{
	return LookupAccountNameW(NULL, AccountName, Sid, SidSize, DomainName, DomainSize, Use);
}

BOOL WINAPI Ext_LookupAccountSidLocalA(
	PSID Sid, LPSTR Name, LPDWORD NameSize,
	LPSTR DomainName, LPDWORD DomainSize, PSID_NAME_USE Use)
{
	return LookupAccountSidA(NULL, Sid, Name, NameSize, DomainName, DomainSize, Use);
}

BOOL WINAPI Ext_LookupAccountSidLocalW(
	PSID Sid, LPWSTR Name, LPDWORD NameSize,
	LPWSTR DomainName, LPDWORD DomainSize, PSID_NAME_USE Use)
{
	return LookupAccountSidW(NULL, Sid, Name, NameSize, DomainName, DomainSize, Use);
}
