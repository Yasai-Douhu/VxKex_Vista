#include "buildcfg.h"
#include <KxCfgHlp.h>
#include <ktmw32.h>
#include <sddl.h>
#include <ShlObj.h>
#include <stdio.h>
#include "engine.h"

#define IFEO L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Image File Execution Options"

BOOL VistaSetupPathWithin(PCWSTR Parent, PCWSTR Child)
{
    SIZE_T Length;
    if (!Parent || !Child || !Parent[0]) return FALSE;
    Length = wcslen(Parent);
    while (Length > 3 && Parent[Length - 1] == L'\\') --Length;
    return !_wcsnicmp(Parent, Child, Length) && (!Child[Length] || Child[Length] == L'\\');
}

DWORD VistaSetupCurrentSid(PWSTR *Sid)
{
    HANDLE Token; DWORD Bytes = 0, Error = 0; PTOKEN_USER User = NULL;
    *Sid = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token)) return GetLastError();
    GetTokenInformation(Token, TokenUser, NULL, 0, &Bytes);
    User = HeapAlloc(GetProcessHeap(), 0, Bytes);
    if (!User) Error = ERROR_NOT_ENOUGH_MEMORY;
    else if (!GetTokenInformation(Token, TokenUser, User, Bytes, &Bytes) ||
        !ConvertSidToStringSid(User->User.Sid, Sid)) Error = GetLastError();
    if (User) HeapFree(GetProcessHeap(), 0, User);
    CloseHandle(Token); return Error;
}

DWORD VistaSetupQueryInstalled(PWSTR Directory, DWORD Chars, PDWORD Version)
{
    HKEY Key; DWORD Type, Bytes; LONG Error;
    if (Directory && Chars) Directory[0] = 0;
    if (Version) *Version = 0;
    Error = RegOpenKeyEx(HKEY_LOCAL_MACHINE, L"Software\\VXsoft\\VxKex", 0, KEY_READ | KEY_WOW64_64KEY, &Key);
    if (Error) return Error;
    if (Directory && Chars) {
        Bytes = Chars * sizeof(WCHAR);
        Error = RegQueryValueEx(Key, L"KexDir", NULL, &Type, (PBYTE)Directory, &Bytes);
        if (!Error && (Type != REG_SZ || Bytes < 2 * sizeof(WCHAR) || Bytes > Chars * sizeof(WCHAR) ||
            Directory[Bytes / sizeof(WCHAR) - 1])) Error = ERROR_INVALID_DATA;
        if (Error) Directory[0] = 0;
    }
    if (!Error && Version) {
        Bytes = sizeof(*Version);
        if (RegQueryValueEx(Key, L"InstalledVersion", NULL, &Type, (PBYTE)Version, &Bytes) || Type != REG_DWORD) *Version = 0;
    }
    RegCloseKey(Key); return Error;
}

DWORD VistaSetupDefaultTarget(PWSTR Directory, DWORD Chars)
{
    WCHAR ProgramFiles[MAX_PATH]; HRESULT Result;
    Result = SHGetFolderPath(NULL, CSIDL_PROGRAM_FILES, NULL, SHGFP_TYPE_CURRENT, ProgramFiles);
    if (FAILED(Result)) return HRESULT_CODE(Result);
    return FAILED(StringCchPrintf(Directory, Chars, L"%s\\VxKex", ProgramFiles)) ? ERROR_BAD_PATHNAME : 0;
}

static DWORD OpenUserSoftware(PCWSTR SidText, HANDLE Transaction, PHKEY Key)
{
    PSID Sid; WCHAR Path[256]; SID_IDENTIFIER_AUTHORITY Authority = SECURITY_NT_AUTHORITY; DWORD Error;
    if (!ConvertStringSidToSid(SidText, &Sid)) return ERROR_INVALID_PARAMETER;
    if (!IsValidSid(Sid) || *GetSidSubAuthorityCount(Sid) != 5 ||
        memcmp(GetSidIdentifierAuthority(Sid), &Authority, sizeof(Authority)) ||
        *GetSidSubAuthority(Sid, 0) != SECURITY_NT_NON_UNIQUE) Error = ERROR_INVALID_PARAMETER;
    else if (FAILED(StringCchPrintf(Path, ARRAYSIZE(Path), L"%s\\Software", SidText))) Error = ERROR_INVALID_PARAMETER;
    else Error = RegOpenKeyTransacted(HKEY_USERS, Path, 0,
        KEY_ALL_ACCESS | KEY_WOW64_64KEY, Key, Transaction, NULL);
    LocalFree(Sid); return Error;
}

DWORD VistaSetupCheckPackageVersion(PCWSTR Package)
{
    WCHAR Path[MAX_PATH]; DWORD Bytes, Error = 0, Fields[] = {KEX_VERSION_FV};
    PVOID Buffer; VS_FIXEDFILEINFO *Version; UINT Length;
    if (FAILED(StringCchPrintf(Path, ARRAYSIZE(Path), L"%s\\KexCfg.exe", Package))) return ERROR_FILENAME_EXCED_RANGE;
    Bytes = GetFileVersionInfoSize(Path, NULL); if (!Bytes) return GetLastError();
    Buffer = HeapAlloc(GetProcessHeap(), 0, Bytes); if (!Buffer) return ERROR_NOT_ENOUGH_MEMORY;
    if (!GetFileVersionInfo(Path, 0, Bytes, Buffer)) Error = GetLastError();
    else if (!VerQueryValue(Buffer, L"\\", (PVOID *)&Version, &Length) || Length < sizeof(*Version) ||
        Version->dwSignature != VS_FFI_SIGNATURE || Version->dwFileVersionMS != MAKELONG(Fields[1], Fields[0]) ||
        Version->dwFileVersionLS != MAKELONG(Fields[3], Fields[2])) Error = ERROR_REVISION_MISMATCH;
    HeapFree(GetProcessHeap(), 0, Buffer); return Error;
}

// Install directories must be plain absolute local paths below a drive root.
// Quotes would break the shell and IFEO commands that embed the directory.
static BOOL ValidTarget(PCWSTR Target)
{
    WCHAR Windows[MAX_PATH]; SIZE_T Length;
    if (!Target) return FALSE;
    Length = wcslen(Target);
    if (Length < 4 || Length >= MAX_PATH - 32 || Target[1] != L':' || Target[2] != L'\\' ||
        !((Target[0] >= L'A' && Target[0] <= L'Z') || (Target[0] >= L'a' && Target[0] <= L'z')) ||
        wcschr(Target + 2, L':') || wcspbrk(Target, L"\"*?<>|/") || Target[Length - 1] == L'\\') return FALSE;
    if (GetWindowsDirectory(Windows, ARRAYSIZE(Windows)) && VistaSetupPathWithin(Windows, Target)) return FALSE;
    return TRUE;
}

// Vista launcher commands ("<KexDir>\\VistaRun[Con].exe" --ifeo) are preserved
// verbatim across uninstall/reinstall. When the installation moves, rewrite
// only commands that VxKex owns (Debugger == KEX_VistaDebugger) and that start
// with the old directory, so IFEO-launched programs keep working.
static LONG RelocateLaunchers(HKEY Key, PCWSTR Previous, PCWSTR Target, unsigned Depth, PULONG Count)
{
    WCHAR Name[256], Debugger[512], Owner[512], Prefix[MAX_PATH + 2], Updated[512];
    DWORD Index = 0, Characters, Type, Bytes; LONG Error; HKEY Child; SIZE_T PrefixLength;
    if (FAILED(StringCchPrintf(Prefix, ARRAYSIZE(Prefix), L"\"%s\\", Previous))) return ERROR_BAD_PATHNAME;
    PrefixLength = wcslen(Prefix);
    Bytes = sizeof(Debugger) - sizeof(WCHAR);
    if (Depth && !RegQueryValueEx(Key, L"Debugger", NULL, &Type, (PBYTE)Debugger, &Bytes) && Type == REG_SZ) {
        Debugger[Bytes / sizeof(WCHAR)] = 0;
        Bytes = sizeof(Owner) - sizeof(WCHAR);
        if (!RegQueryValueEx(Key, L"KEX_VistaDebugger", NULL, &Type, (PBYTE)Owner, &Bytes) && Type == REG_SZ) {
            Owner[Bytes / sizeof(WCHAR)] = 0;
            if (!wcscmp(Owner, Debugger) && !_wcsnicmp(Debugger, Prefix, PrefixLength)) {
                if (FAILED(StringCchPrintf(Updated, ARRAYSIZE(Updated), L"\"%s\\%s", Target, Debugger + PrefixLength))) return ERROR_BAD_PATHNAME;
                Bytes = (DWORD)((wcslen(Updated) + 1) * sizeof(WCHAR));
                // Ownership marker first, matching KxCfgpConfigureVistaLauncher.
                Error = RegSetValueEx(Key, L"KEX_VistaDebugger", 0, REG_SZ, (PBYTE)Updated, Bytes);
                if (!Error) Error = RegSetValueEx(Key, L"Debugger", 0, REG_SZ, (PBYTE)Updated, Bytes);
                if (Error) return Error;
                ++*Count;
            }
        }
    }
    if (Depth >= 2) return 0;
    for (;;) {
        Characters = ARRAYSIZE(Name);
        Error = RegEnumKeyEx(Key, Index++, Name, &Characters, NULL, NULL, NULL, NULL);
        if (Error == ERROR_NO_MORE_ITEMS) return 0;
        if (Error) return Error;
        Error = RegOpenKeyEx(Key, Name, 0, KEY_READ | KEY_WRITE, &Child);
        if (Error == ERROR_ACCESS_DENIED) continue;
        if (Error) return Error;
        Error = RelocateLaunchers(Child, Previous, Target, Depth + 1, Count);
        RegCloseKey(Child);
        if (Error) return Error;
    }
}

// One committed (or, for CheckOnly, rolled back) setup transaction.
// Vista's TxR cannot recreate a registry key that was deleted earlier in the
// same transaction (the second RegCreateKeyTransacted fails with
// ERROR_INVALID_HANDLE), so an uninstall and a reinstall never share one.
typedef enum { PHASE_NORMAL, PHASE_MOVE_REMOVE, PHASE_MOVE_INSTALL, PHASE_MOVE_RESTORE } SETUP_PHASE;

static DWORD RunPhase(PVISTA_SETUP_REQUEST Request, PKXCFG_SETUP_CONTEXT Template, SETUP_PHASE Phase)
{
    KXCFG_SETUP_CONTEXT Context = *Template;
    DWORD Error, RollbackError; HANDLE Transaction; unsigned Index; HKEY Keys[5];
    BOOLEAN Install = Phase == PHASE_NORMAL ? Request->Install : Phase != PHASE_MOVE_REMOVE;
    BOOLEAN Keep = Phase == PHASE_NORMAL ? Request->KeepSettings : TRUE;
    Context.Target = Phase == PHASE_MOVE_REMOVE || Phase == PHASE_MOVE_RESTORE ? Request->PreviousTarget : Request->Target;
    Context.StageName = NULL;
    Transaction = CreateTransaction(NULL, NULL, 0, 0, 0, 0, NULL);
    if (Transaction == INVALID_HANDLE_VALUE) { Request->StageName = L"create-transaction"; return GetLastError(); }
    Error = RegOpenKeyTransacted(HKEY_LOCAL_MACHINE, L"Software", 0,
        KEY_ALL_ACCESS | KEY_WOW64_64KEY, &Context.MachineSoftware, Transaction, NULL);
    if (!Error) Error = RegOpenKeyTransacted(HKEY_LOCAL_MACHINE, L"Software\\Classes", 0,
        KEY_ALL_ACCESS | KEY_WOW64_64KEY, &Context.ClassesRoot, Transaction, NULL);
    if (!Error) Error = RegOpenKeyTransacted(HKEY_LOCAL_MACHINE, IFEO, 0,
        KEY_ALL_ACCESS | KEY_WOW64_64KEY, &Context.NativeIfeo, Transaction, NULL);
    if (!Error) Error = RegOpenKeyTransacted(HKEY_LOCAL_MACHINE, IFEO, 0,
        KEY_ALL_ACCESS | KEY_WOW64_32KEY, &Context.WowIfeo, Transaction, NULL);
    if (!Error && Request->UserSid) Error = OpenUserSoftware(Request->UserSid, Transaction, &Context.UserSoftware);
    if (!Error) Error = KxCfgpStageSetup(&Context, Install, Keep, Transaction);
    Request->StageName = Context.StageName ? Context.StageName : L"open-registry";
    if (!Error && Phase == PHASE_MOVE_INSTALL) {
        ULONG Count = 0;
        Request->StageName = L"relocate-launchers";
        Error = RelocateLaunchers(Context.NativeIfeo, Request->PreviousTarget, Request->Target, 0, &Count);
        if (!Error) Error = RelocateLaunchers(Context.WowIfeo, Request->PreviousTarget, Request->Target, 0, &Count);
        fwprintf(stderr, L"Relocated %lu launcher command(s).\n", Count);
    }
    if (!Error && Request->Extra && Phase != PHASE_MOVE_REMOVE) {
        Request->StageName = L"register-product";
        Error = Request->Extra(&Context, Install, Transaction,
            Phase == PHASE_MOVE_INSTALL ? Request->ExtraParameter : NULL);
    }
    Keys[0] = Context.MachineSoftware; Keys[1] = Context.ClassesRoot; Keys[2] = Context.NativeIfeo;
    Keys[3] = Context.WowIfeo; Keys[4] = Context.UserSoftware;
    for (Index = 0; Index < ARRAYSIZE(Keys); ++Index) if (Keys[Index]) RegCloseKey(Keys[Index]);
    if (!Error && !Request->CheckOnly) {
        Request->StageName = L"commit";
        if (!CommitTransaction(Transaction)) Error = GetLastError();
        else SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
    }
    if (Error || Request->CheckOnly) {
        if (!RollbackTransaction(Transaction)) {
            RollbackError = GetLastError();
            fwprintf(stderr, L"Rollback failed: %lu.\n", RollbackError);
            if (!Error) Error = RollbackError;
        }
    }
    CloseHandle(Transaction);
    return Error;
}

DWORD VistaSetupExecute(PVISTA_SETUP_REQUEST Request)
{
    KXCFG_SETUP_CONTEXT Context = {sizeof(Context)};
    RTL_OSVERSIONINFOEXW Version = {sizeof(Version)};
    WCHAR Windows[MAX_PATH], Native[MAX_PATH], Wow[MAX_PATH], Executable[MAX_PATH];
    DWORD Length, Error = 0, RestoreError; PCWSTR FailedStage;
    NTSTATUS Status; BOOLEAN Move;
#ifndef _WIN64
    return ERROR_NOT_SUPPORTED;
#endif
    Request->StageName = L"initialize";
    Move = Request->Install && Request->PreviousTarget && _wcsicmp(Request->PreviousTarget, Request->Target);
    if (!ValidTarget(Request->Target) || (Move && !ValidTarget(Request->PreviousTarget))) return ERROR_INVALID_NAME;
    Status = RtlGetVersion(&Version);
    if (!NT_SUCCESS(Status)) return RtlNtStatusToDosError(Status);
    if (Version.dwMajorVersion != 6 || Version.dwMinorVersion != 0 || RtlOperatingSystemBitness() != 64) return ERROR_OLD_WIN_VERSION;
    if (KxCfgpElevationRequired()) return ERROR_ACCESS_DENIED;
    Length = GetModuleFileName(NULL, Executable, ARRAYSIZE(Executable));
    if (!Length || Length >= ARRAYSIZE(Executable)) return ERROR_BAD_PATHNAME;
    // A running image cannot be replaced or removed inside the transaction.
    if (VistaSetupPathWithin(Request->Target, Executable) ||
        (Move && VistaSetupPathWithin(Request->PreviousTarget, Executable))) {
        fwprintf(stderr, L"Run setup outside %s.\n", Request->Target); return ERROR_ACCESS_DENIED;
    }
    Length = GetWindowsDirectory(Windows, ARRAYSIZE(Windows));
    if (!Length || Length >= ARRAYSIZE(Windows)) return ERROR_BAD_PATHNAME;
    Length = GetSystemDirectory(Native, ARRAYSIZE(Native));
    if (!Length || Length >= ARRAYSIZE(Native) ||
        FAILED(StringCchPrintf(Wow, ARRAYSIZE(Wow), L"%s\\SysWOW64", Windows))) return ERROR_BAD_PATHNAME;
    if (!SetCurrentDirectory(Windows)) return GetLastError();
    if (Request->Install) { Error = VistaSetupCheckPackageVersion(Request->Package); if (Error) return Error; }
    if (!Request->Install && !Request->KeepSettings && !Request->UserSid) return ERROR_INVALID_PARAMETER;
    Context.Package = Request->Package; Context.NativeSystem = Native; Context.WowSystem = Wow;
    Context.InstalledVersion = KEX_VERSION_DW;
    if (!Move) return RunPhase(Request, &Context, PHASE_NORMAL);
    // Moving: 1) remove the old directory keeping every setting (committed),
    // 2) install to the new directory, 3) if that fails, reinstall the same
    // package to the old directory so the machine is never left without VxKex.
    // CheckOnly can only validate step 1; step 2 depends on its committed state.
    Error = RunPhase(Request, &Context, PHASE_MOVE_REMOVE);
    if (Error) { fwprintf(stderr, L"Move: removing %s failed at %s.\n", Request->PreviousTarget, Request->StageName); return Error; }
    if (Request->CheckOnly) return 0;
    Error = RunPhase(Request, &Context, PHASE_MOVE_INSTALL);
    if (!Error) return 0;
    FailedStage = Request->StageName;
    fwprintf(stderr, L"Move: installing to %s failed at %s (%lu); restoring %s.\n",
        Request->Target, FailedStage, Error, Request->PreviousTarget);
    RestoreError = RunPhase(Request, &Context, PHASE_MOVE_RESTORE);
    if (RestoreError) fwprintf(stderr, L"Move: restoring %s failed at %s (%lu).\n",
        Request->PreviousTarget, Request->StageName, RestoreError);
    Request->StageName = FailedStage;
    return Error;
}
