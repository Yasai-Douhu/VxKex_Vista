#include "buildcfg.h"
#include <KxCfgHlp.h>
#include <ktmw32.h>
#include <sddl.h>
#include <ShlObj.h>
#include <stdio.h>
#include "engine.h"

DWORD VistaSetupStagePackage(PCWSTR Package, PCWSTR CacheRoot, PWSTR Staged, DWORD StagedChars);
DWORD VistaSetupCollectCache(PCWSTR CacheRoot, PCWSTR KeepPackage);
DWORD VistaSetupCompleteCache(PCWSTR CacheRoot, PCWSTR Package, HANDLE OwnerProcess);

static DWORD CompleteCache(void)
{
    WCHAR Common[MAX_PATH], Cache[MAX_PATH], Package[MAX_PATH]; DWORD Length, Error; HANDLE Parent;
    PROCESS_BASIC_INFORMATION Basic; NTSTATUS Status; HRESULT Result;
    if (KxCfgpElevationRequired()) return ERROR_ACCESS_DENIED;
    Result = SHGetFolderPath(NULL, CSIDL_COMMON_APPDATA, NULL, SHGFP_TYPE_CURRENT, Common);
    if (FAILED(Result)) return HRESULT_CODE(Result);
    if (FAILED(StringCchPrintf(Cache, ARRAYSIZE(Cache), L"%s\\VxKexVistaSetup", Common))) return ERROR_BAD_PATHNAME;
    Length = GetModuleFileName(NULL, Package, ARRAYSIZE(Package));
    if (!Length || Length >= ARRAYSIZE(Package) || !PathRemoveFileSpec(Package)) return ERROR_BAD_PATHNAME;
    Status = NtQueryInformationProcess(GetCurrentProcess(), ProcessBasicInformation, &Basic, sizeof(Basic), NULL);
    if (!NT_SUCCESS(Status)) return RtlNtStatusToDosError(Status);
    Parent = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)Basic.InheritedFromUniqueProcessId);
    if (!Parent) return GetLastError();
    Error = VistaSetupCompleteCache(Cache, Package, Parent); CloseHandle(Parent); return Error;
}

static DWORD PrepareCache(PCWSTR Package)
{
    RTL_OSVERSIONINFOEXW Version = {sizeof(Version)};
    WCHAR Common[MAX_PATH], Cache[MAX_PATH], Staged[MAX_PATH]; DWORD Error; HRESULT Result;
    NTSTATUS Status = RtlGetVersion(&Version);
    if (!NT_SUCCESS(Status)) return RtlNtStatusToDosError(Status);
    if (Version.dwMajorVersion != 6 || Version.dwMinorVersion != 0 || RtlOperatingSystemBitness() != 64) return ERROR_OLD_WIN_VERSION;
    if (KxCfgpElevationRequired()) return ERROR_ACCESS_DENIED;
    Result = SHGetFolderPath(NULL, CSIDL_COMMON_APPDATA, NULL, SHGFP_TYPE_CURRENT, Common);
    if (FAILED(Result)) return HRESULT_CODE(Result);
    if (FAILED(StringCchPrintf(Cache, ARRAYSIZE(Cache), L"%s\\VxKexVistaSetup", Common))) return ERROR_BAD_PATHNAME;
    Error = VistaSetupStagePackage(Package, Cache, Staged, ARRAYSIZE(Staged));
    if (!Error) {
        DWORD CollectionError = VistaSetupCollectCache(Cache, Staged);
        if (CollectionError) fwprintf(stderr, L"Cache collection deferred: %lu.\n", CollectionError);
        wprintf(L"%s\n", Staged);
    }
    return Error;
}

static DWORD PrintCurrentSid(void)
{
    PWSTR Sid; DWORD Error = VistaSetupCurrentSid(&Sid);
    if (!Error) wprintf(L"%s\n", Sid);
    if (Sid) LocalFree(Sid); return Error;
}
static DWORD ElevateInstaller(void)
{
    WCHAR Batch[MAX_PATH], Parameters[256]; PWSTR Sid = NULL; DWORD Error, Length;
    SHELLEXECUTEINFO Info = {sizeof(Info)};
    Length = GetModuleFileName(NULL, Batch, ARRAYSIZE(Batch));
    if (!Length || Length >= ARRAYSIZE(Batch) || !PathRemoveFileSpec(Batch) ||
        FAILED(StringCchCat(Batch, ARRAYSIZE(Batch), L"\\install.bat"))) return ERROR_BAD_PATHNAME;
    Error = VistaSetupCurrentSid(&Sid); if (Error) return Error;
    if (FAILED(StringCchPrintf(Parameters, ARRAYSIZE(Parameters), L"--original-user-sid %s", Sid))) Error = ERROR_BAD_PATHNAME;
    else {
        Info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC; Info.lpVerb = L"runas";
        Info.lpFile = Batch; Info.lpParameters = Parameters; Info.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteEx(&Info)) Error = GetLastError();
        else if (Info.hProcess) CloseHandle(Info.hProcess);
    }
    LocalFree(Sid); return Error;
}
// The installation directory is the existing installation, an explicit
// --target, or %ProgramFiles%\\VxKex for a new installation.
static DWORD Execute(PCWSTR Package, PCWSTR Target, PCWSTR UserSid, BOOL Install, BOOL Keep, BOOL CheckOnly)
{
    VISTA_SETUP_REQUEST Request = {0}; WCHAR Installed[MAX_PATH], Default[MAX_PATH]; DWORD Error;
    if (!VistaSetupQueryInstalled(Installed, ARRAYSIZE(Installed), NULL) && Installed[0]) {
        if (!Target) Target = Installed;
        else if (Install && _wcsicmp(Target, Installed)) Request.PreviousTarget = Installed;
    } else if (!Target) {
        Error = VistaSetupDefaultTarget(Default, ARRAYSIZE(Default)); if (Error) return Error;
        Target = Default;
    }
    Request.Package = Package; Request.Target = Target; Request.UserSid = UserSid;
    Request.Install = (BOOLEAN)Install; Request.KeepSettings = (BOOLEAN)Keep; Request.CheckOnly = (BOOLEAN)CheckOnly;
    Error = VistaSetupExecute(&Request);
    wprintf(L"Setup mode=%s check=%u target=%s stage=%s status=%lu\n", Install ? L"install" : Keep ? L"uninstall-keep" : L"uninstall-remove",
        CheckOnly, Target, Request.StageName, Error);
    return Error;
}
VOID __cdecl mainCRTStartup(VOID)
{
    int Count, Index; PWSTR *Args = CommandLineToArgvW(GetCommandLine(), &Count);
    PCWSTR Package = NULL, UserSid = NULL, Target = NULL; BOOL Install = FALSE, Keep = TRUE, CheckOnly = FALSE;
    DWORD Error = ERROR_INVALID_PARAMETER;
    if (!Args) ExitProcess(GetLastError());
    if (Count == 2 && !_wcsicmp(Args[1], L"--current-user-sid")) { Error = PrintCurrentSid(); goto Done; }
    if (Count == 2 && !_wcsicmp(Args[1], L"--is-elevated")) { Error = KxCfgpElevationRequired() ? ERROR_ACCESS_DENIED : 0; goto Done; }
    if (Count == 2 && !_wcsicmp(Args[1], L"--elevate-installer")) { Error = ElevateInstaller(); goto Done; }
    if (Count == 2 && !_wcsicmp(Args[1], L"--complete-cache")) { Error = CompleteCache(); goto Done; }
    if (Count == 3 && !_wcsicmp(Args[1], L"--prepare-cache")) {
        Error = VistaSetupCheckPackageVersion(Args[2]);
        if (!Error) Error = PrepareCache(Args[2]);
        goto Done;
    }
    if (Count < 2) goto Usage;
    if (!_wcsicmp(Args[1], L"--install") || !_wcsicmp(Args[1], L"--check-install")) {
        if (Count < 3 || PathIsRelative(Args[2]) || !Args[2][0]) goto Usage;
        Install = TRUE; CheckOnly = !_wcsicmp(Args[1], L"--check-install"); Package = Args[2]; Index = 3;
    } else {
        Index = 2;
        if (!_wcsicmp(Args[1], L"--uninstall-keep")) Keep = TRUE;
        else if (!_wcsicmp(Args[1], L"--uninstall-remove")) Keep = FALSE;
        else if (!_wcsicmp(Args[1], L"--check-uninstall-keep")) { Keep = TRUE; CheckOnly = TRUE; }
        else if (!_wcsicmp(Args[1], L"--check-uninstall-remove")) { Keep = FALSE; CheckOnly = TRUE; }
        else goto Usage;
    }
    while (Index < Count) {
        if (Index + 1 >= Count) goto Usage;
        if (!_wcsicmp(Args[Index], L"--user-sid")) UserSid = Args[Index + 1];
        else if (!_wcsicmp(Args[Index], L"--target") && !PathIsRelative(Args[Index + 1])) Target = Args[Index + 1];
        else goto Usage;
        Index += 2;
    }
    Error = Execute(Package, Target, UserSid, Install, Keep, CheckOnly); goto Done;
Usage:
    fwprintf(stderr, L"VistaSetup --install|--check-install <absolute-package-path> [--target DIR] [--user-sid SID]\n"
        L"VistaSetup --uninstall-keep|--check-uninstall-keep [--user-sid SID]\n"
        L"VistaSetup --uninstall-remove|--check-uninstall-remove --user-sid SID\n"
        L"VistaSetup --current-user-sid|--is-elevated|--elevate-installer\n"
        L"VistaSetup --prepare-cache <absolute-package-path>|--complete-cache\n");
Done:
    if (Error) fwprintf(stderr, L"VistaSetup failed: %lu.\n", Error);
    LocalFree(Args); ExitProcess(Error);
}
