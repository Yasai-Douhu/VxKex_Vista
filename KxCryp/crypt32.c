///////////////////////////////////////////////////////////////////////////////
//
// Module Name:
//
//     crypt32.c
//
// Abstract:
//
//     crypt32.dll extensions for NT 6.0.
//
//     CRYPT_STRING_STRICT (0x20000000) was added to CryptStringToBinary in
//     Windows 7. Vista rejects it with ERROR_INVALID_DATA, even for well-formed
//     input. Win32-OpenSSH decodes the inherited-fd state of every spawned
//     child with CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT and does not check
//     the result, so on Vista sshd-session.exe parses an uninitialized buffer
//     and crashes before the key exchange.
//
//     The flag only makes the decoder reject malformed input. Dropping it keeps
//     the result identical for valid input, which is all strict callers rely on.
//
///////////////////////////////////////////////////////////////////////////////

#include "buildcfg.h"
#include "kxcrypp.h"
#include <wincrypt.h>

#pragma comment(lib, "crypt32.lib")

#ifndef CRYPT_STRING_STRICT
#  define CRYPT_STRING_STRICT 0x20000000
#endif

KXCRYPAPI BOOL WINAPI Ext_CryptStringToBinaryA(
	IN		PCSTR	String,
	IN		DWORD	StringLength,
	IN		DWORD	Flags,
	OUT		PBYTE	Binary OPTIONAL,
	IN OUT	PDWORD	BinaryLength,
	OUT		PDWORD	Skip OPTIONAL,
	OUT		PDWORD	OutFlags OPTIONAL)
{
	return CryptStringToBinaryA(String, StringLength, Flags & ~CRYPT_STRING_STRICT,
		Binary, BinaryLength, Skip, OutFlags);
}

KXCRYPAPI BOOL WINAPI Ext_CryptStringToBinaryW(
	IN		PCWSTR	String,
	IN		DWORD	StringLength,
	IN		DWORD	Flags,
	OUT		PBYTE	Binary OPTIONAL,
	IN OUT	PDWORD	BinaryLength,
	OUT		PDWORD	Skip OPTIONAL,
	OUT		PDWORD	OutFlags OPTIONAL)
{
	return CryptStringToBinaryW(String, StringLength, Flags & ~CRYPT_STRING_STRICT,
		Binary, BinaryLength, Skip, OutFlags);
}
