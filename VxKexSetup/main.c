///////////////////////////////////////////////////////////////////////////////
//
// Module Name:
//
//     main.c
//
// Abstract:
//
//     Graphical installer for VxKex NEXT on Windows Vista / Server 2008 x64.
//     Replaces the former install.bat menu. The package is embedded as a CAB
//     resource and is extracted into a directory that only Administrators and
//     SYSTEM can access. Installation, update, move and removal are performed
//     by the shared transactional engine (VistaSetup/engine.c), so a failure
//     at any stage leaves the previous state intact.
//
//     Command line (all optional):
//       /uninstall                 open in removal mode
//       --silent                   no UI; exit code is the Win32 result
//       --install | --uninstall    action for --silent (default: install)
//       --target DIR               installation directory
//       --remove-settings          with --uninstall: also remove settings
//
///////////////////////////////////////////////////////////////////////////////

#include "buildcfg.h"
#include <KxCfgHlp.h>
#include <ktmw32.h>
#include <sddl.h>
#include <ShlObj.h>
#include <SetupAPI.h>
#include <CommCtrl.h>
#include <TlHelp32.h>
#include <stdio.h>
#include <stdarg.h>
#include "../VistaSetup/engine.h"
#include "resource.h"

#define WIDEN2(x) L##x
#define WIDEN(x) WIDEN2(x)
#define PRODUCT_NAME L"VxKex NEXT for Windows Vista"
#define SETUP_VERSION WIDEN(KEX_VERSION_STR)
#define ARP_KEY L"Microsoft\\Windows\\CurrentVersion\\Uninstall\\VxKexVista"
#define WM_SETUP_STATUS (WM_APP + 1)
#define WM_SETUP_DONE (WM_APP + 2)
#define PROTECTED_SDDL L"O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)"

static struct {
    HWND Window;
    HFONT HeadingFont;
    BOOL Silent, Uninstall, RemoveSettings, Relocated, ExplicitAction;
    PCWSTR UserSidArg, TargetArg;
    PWSTR UserSid;
    BOOL IsInstalled;
    DWORD InstalledVersion;
    WCHAR Installed[MAX_PATH], Default[MAX_PATH], Self[MAX_PATH];
    // Request built from the UI or the command line.
    BOOL Install, Keep, Move, StartMenu;
    WCHAR Target[MAX_PATH];
    // Result.
    BOOL Busy, Finished;
    DWORD Result;
    PCWSTR Stage;
} G;

//
// Utilities
//

static VOID Log(PCWSTR Format, ...)
{
    WCHAR Path[MAX_PATH], Line[1024]; va_list Args; HANDLE File; DWORD Written; SYSTEMTIME Time; int Length;
    if (!GetWindowsDirectory(Path, ARRAYSIZE(Path)) ||
        FAILED(StringCchCat(Path, ARRAYSIZE(Path), L"\\Temp\\VxKexSetup.log"))) return;
    GetLocalTime(&Time);
    Length = _snwprintf(Line, ARRAYSIZE(Line), L"%04u-%02u-%02u %02u:%02u:%02u [%lu] ",
        Time.wYear, Time.wMonth, Time.wDay, Time.wHour, Time.wMinute, Time.wSecond, GetCurrentProcessId());
    if (Length < 0) return;
    va_start(Args, Format);
    _vsnwprintf(Line + Length, ARRAYSIZE(Line) - Length - 3, Format, Args);
    va_end(Args);
    Line[ARRAYSIZE(Line) - 3] = 0;
    StringCchCat(Line, ARRAYSIZE(Line), L"\r\n");
    File = CreateFile(Path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE) return;
    WriteFile(File, Line, (DWORD)(wcslen(Line) * sizeof(WCHAR)), &Written, NULL);
    CloseHandle(File);
}

static VOID ErrorText(DWORD Error, PWSTR Buffer, DWORD Chars)
{
    if (!FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, Error, 0, Buffer, Chars, NULL))
        StringCchPrintf(Buffer, Chars, L"Error %lu.", Error);
    else {
        SIZE_T Length = wcslen(Buffer);
        while (Length && (Buffer[Length - 1] == L'\r' || Buffer[Length - 1] == L'\n' || Buffer[Length - 1] == L' ')) Buffer[--Length] = 0;
    }
}

static VOID Status(PCWSTR Text)
{
    Log(L"%s", Text);
    if (G.Window) PostMessage(G.Window, WM_SETUP_STATUS, 0, (LPARAM)Text);
}

static BOOL Elevated(VOID)
{
    return !KxCfgpElevationRequired();
}

static BOOL NativeVista64(VOID)
{
    RTL_OSVERSIONINFOEXW Version = {sizeof(Version)};
    return NT_SUCCESS(RtlGetVersion(&Version)) && Version.dwMajorVersion == 6 &&
        Version.dwMinorVersion == 0 && RtlOperatingSystemBitness() == 64;
}

// A fresh directory below %windir%\Temp that only Administrators and SYSTEM
// can access, so the extracted package cannot be altered by other processes.
static DWORD CreateWorkDirectory(PWSTR Path, DWORD Chars)
{
    WCHAR Windows[MAX_PATH], GuidText[40]; GUID Guid; PSECURITY_DESCRIPTOR Descriptor;
    SECURITY_ATTRIBUTES Security = {sizeof(Security)}; DWORD Error = 0, Attributes;
    if (!GetWindowsDirectory(Windows, ARRAYSIZE(Windows))) return GetLastError();
    if (FAILED(StringCchCat(Windows, ARRAYSIZE(Windows), L"\\Temp"))) return ERROR_BAD_PATHNAME;
    Attributes = GetFileAttributes(Windows);
    if (Attributes == INVALID_FILE_ATTRIBUTES) return GetLastError();
    if (!(Attributes & FILE_ATTRIBUTE_DIRECTORY) || (Attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return ERROR_INVALID_DATA;
    if (FAILED(CoCreateGuid(&Guid)) || !StringFromGUID2(&Guid, GuidText, ARRAYSIZE(GuidText))) return ERROR_GEN_FAILURE;
    if (FAILED(StringCchPrintf(Path, Chars, L"%s\\VxKexSetup-%s", Windows, GuidText))) return ERROR_BAD_PATHNAME;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptor(PROTECTED_SDDL, SDDL_REVISION_1, &Descriptor, NULL)) return GetLastError();
    Security.lpSecurityDescriptor = Descriptor;
    if (!CreateDirectory(Path, &Security)) Error = GetLastError();
    LocalFree(Descriptor);
    return Error;
}

static VOID DeleteTree(PCWSTR Path, unsigned Depth)
{
    WCHAR Search[MAX_PATH], Child[MAX_PATH]; WIN32_FIND_DATA Data; HANDLE Find;
    if (Depth > 16 || FAILED(StringCchPrintf(Search, ARRAYSIZE(Search), L"%s\\*", Path))) return;
    Find = FindFirstFile(Search, &Data);
    if (Find != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(Data.cFileName, L".") || !wcscmp(Data.cFileName, L"..")) continue;
            if (FAILED(StringCchPrintf(Child, ARRAYSIZE(Child), L"%s\\%s", Path, Data.cFileName))) continue;
            if ((Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                DeleteTree(Child, Depth + 1);
            else {
                SetFileAttributes(Child, FILE_ATTRIBUTE_NORMAL);
                if (!DeleteFile(Child)) MoveFileEx(Child, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
            }
        } while (FindNextFile(Find, &Data));
        FindClose(Find);
    }
    if (!RemoveDirectory(Path)) MoveFileEx(Path, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
}

//
// Payload extraction (embedded CAB, SetupAPI)
//

typedef struct { PCWSTR Root; DWORD Error; ULONG Files; } EXTRACT_CONTEXT;

static BOOL SafeRelativeName(PCWSTR Name)
{
    PCWSTR Part = Name;
    if (!Name[0] || Name[0] == L'\\' || wcschr(Name, L':') || wcschr(Name, L'/')) return FALSE;
    for (;;) {
        PCWSTR End = wcschr(Part, L'\\'); SIZE_T Length = End ? (SIZE_T)(End - Part) : wcslen(Part);
        if (!Length || (Length == 1 && Part[0] == L'.') || (Length == 2 && Part[0] == L'.' && Part[1] == L'.')) return FALSE;
        if (!End) return TRUE;
        Part = End + 1;
    }
}

static UINT CALLBACK ExtractCallback(PVOID Context, UINT Notification, UINT_PTR Param1, UINT_PTR Param2)
{
    EXTRACT_CONTEXT *Extract = (EXTRACT_CONTEXT *)Context;
    UNREFERENCED_PARAMETER(Param2);
    if (Notification == SPFILENOTIFY_FILEINCABINET) {
        PFILE_IN_CABINET_INFO Info = (PFILE_IN_CABINET_INFO)Param1; PWSTR Slash;
        if (!SafeRelativeName(Info->NameInCabinet) ||
            FAILED(StringCchPrintf(Info->FullTargetName, ARRAYSIZE(Info->FullTargetName), L"%s\\%s", Extract->Root, Info->NameInCabinet))) {
            Extract->Error = ERROR_INVALID_DATA; return FILEOP_ABORT;
        }
        // Create intermediate directories; they inherit the protected DACL.
        for (Slash = Info->FullTargetName + wcslen(Extract->Root) + 1; (Slash = wcschr(Slash, L'\\')) != NULL; ++Slash) {
            *Slash = 0;
            if (!CreateDirectory(Info->FullTargetName, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
                Extract->Error = GetLastError(); *Slash = L'\\'; return FILEOP_ABORT;
            }
            *Slash = L'\\';
        }
        return FILEOP_DOIT;
    }
    if (Notification == SPFILENOTIFY_FILEEXTRACTED) {
        PFILEPATHS Paths = (PFILEPATHS)Param1;
        if (Paths->Win32Error) { Extract->Error = Paths->Win32Error; return Paths->Win32Error; }
        ++Extract->Files;
        return NO_ERROR;
    }
    if (Notification == SPFILENOTIFY_NEEDNEWCABINET) { Extract->Error = ERROR_FILE_NOT_FOUND; return ERROR_FILE_NOT_FOUND; }
    return NO_ERROR;
}

static DWORD ExtractPayload(PCWSTR Work, PWSTR Package, DWORD Chars)
{
    WCHAR Cabinet[MAX_PATH]; HRSRC Resource; HGLOBAL Loaded; PVOID Data; DWORD Size, Written, Error = 0;
    HANDLE File; EXTRACT_CONTEXT Extract = {0};
    Resource = FindResource(NULL, MAKEINTRESOURCE(IDR_PAYLOAD), RT_RCDATA);
    if (!Resource) return ERROR_RESOURCE_DATA_NOT_FOUND;
    Size = SizeofResource(NULL, Resource); Loaded = LoadResource(NULL, Resource);
    Data = Loaded ? LockResource(Loaded) : NULL;
    if (!Data || !Size) return ERROR_RESOURCE_DATA_NOT_FOUND;
    if (FAILED(StringCchPrintf(Cabinet, ARRAYSIZE(Cabinet), L"%s\\payload.cab", Work)) ||
        FAILED(StringCchPrintf(Package, Chars, L"%s\\Package", Work))) return ERROR_BAD_PATHNAME;
    File = CreateFile(Cabinet, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE) return GetLastError();
    if (!WriteFile(File, Data, Size, &Written, NULL) || Written != Size) Error = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
    CloseHandle(File);
    if (Error) return Error;
    if (!CreateDirectory(Package, NULL)) return GetLastError();
    Extract.Root = Package;
    if (!SetupIterateCabinet(Cabinet, 0, ExtractCallback, &Extract)) Error = Extract.Error ? Extract.Error : GetLastError();
    else if (Extract.Error) Error = Extract.Error;
    else if (!Extract.Files) Error = ERROR_INVALID_DATA;
    DeleteFile(Cabinet);
    Log(L"Extracted %lu payload file(s) to %s (status %lu).", Extract.Files, Package, Error);
    return Error;
}

//
// Running processes
//

static BOOL ModuleUsesVxKex(PCWSTR Module, PCWSTR Native, PCWSTR Wow, PCWSTR Directory)
{
    return !_wcsicmp(Module, Native) || !_wcsicmp(Module, Wow) ||
        (Directory && Directory[0] && VistaSetupPathWithin(Directory, Module));
}

// Lists processes (other than Explorer and this setup) that map VxKex files,
// because mapped images cannot be replaced or removed by the transaction.
static VOID FindVxKexProcesses(PCWSTR Directory, PCWSTR Other, PWSTR List, DWORD Chars)
{
    WCHAR Native[MAX_PATH], Wow[MAX_PATH], Windows[MAX_PATH]; HANDLE Processes, Modules;
    PROCESSENTRY32 Process = {sizeof(Process)}; MODULEENTRY32 Module = {sizeof(Module)}; ULONG Count = 0;
    List[0] = 0;
    if (!GetSystemDirectory(Native, ARRAYSIZE(Native)) || !GetWindowsDirectory(Windows, ARRAYSIZE(Windows))) return;
    StringCchCat(Native, ARRAYSIZE(Native), L"\\KexDll.dll");
    StringCchPrintf(Wow, ARRAYSIZE(Wow), L"%s\\SysWOW64\\KexDll.dll", Windows);
    Processes = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (Processes == INVALID_HANDLE_VALUE) return;
    if (Process32First(Processes, &Process)) do {
        if (Process.th32ProcessID == GetCurrentProcessId() || Process.th32ProcessID <= 4 ||
            !_wcsicmp(Process.szExeFile, L"explorer.exe")) continue;
        Modules = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, Process.th32ProcessID);
        if (Modules == INVALID_HANDLE_VALUE) continue;
        Module.dwSize = sizeof(Module);
        if (Module32First(Modules, &Module)) do {
            if (ModuleUsesVxKex(Module.szExePath, Native, Wow, Directory) ||
                (Other && ModuleUsesVxKex(Module.szExePath, Native, Wow, Other))) {
                if (Count++ < 12) {
                    WCHAR Line[MAX_PATH + 32];
                    StringCchPrintf(Line, ARRAYSIZE(Line), L"    %s (PID %lu)\r\n", Process.szExeFile, Process.th32ProcessID);
                    StringCchCat(List, Chars, Line);
                } else if (Count == 13) StringCchCat(List, Chars, L"    ...\r\n");
                break;
            }
        } while (Module32Next(Modules, &Module));
        CloseHandle(Modules);
    } while (Process32Next(Processes, &Process));
    CloseHandle(Processes);
}

static BOOL ExplorerRunning(VOID)
{
    HANDLE Processes = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32 Process = {sizeof(Process)}; BOOL Found = FALSE;
    if (Processes == INVALID_HANDLE_VALUE) return TRUE;
    if (Process32First(Processes, &Process)) do {
        if (!_wcsicmp(Process.szExeFile, L"explorer.exe")) { Found = TRUE; break; }
    } while (Process32Next(Processes, &Process));
    CloseHandle(Processes); return Found;
}

// The shell extension (KexShlEx.dll) is loaded by Explorer on demand. Only
// Explorer instances that actually map it from a VxKex directory are closed.
static BOOL ReleaseShellExtension(PCWSTR Directory, PCWSTR Other)
{
    WCHAR Extension[2][MAX_PATH]; HANDLE Processes, Modules, Handle; BOOL Closed = FALSE; unsigned Index;
    PROCESSENTRY32 Process = {sizeof(Process)}; MODULEENTRY32 Module = {sizeof(Module)};
    Extension[0][0] = Extension[1][0] = 0;
    if (Directory && Directory[0]) StringCchPrintf(Extension[0], MAX_PATH, L"%s\\KexShlEx.dll", Directory);
    if (Other && Other[0]) StringCchPrintf(Extension[1], MAX_PATH, L"%s\\KexShlEx.dll", Other);
    Processes = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (Processes == INVALID_HANDLE_VALUE) return FALSE;
    if (Process32First(Processes, &Process)) do {
        BOOL Uses = FALSE;
        if (_wcsicmp(Process.szExeFile, L"explorer.exe")) continue;
        Modules = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, Process.th32ProcessID);
        if (Modules == INVALID_HANDLE_VALUE) continue;
        Module.dwSize = sizeof(Module);
        if (Module32First(Modules, &Module)) do {
            for (Index = 0; Index < 2; ++Index)
                if (Extension[Index][0] && !_wcsicmp(Module.szExePath, Extension[Index])) Uses = TRUE;
        } while (!Uses && Module32Next(Modules, &Module));
        CloseHandle(Modules);
        if (!Uses) continue;
        Handle = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, Process.th32ProcessID);
        if (!Handle) continue;
        Log(L"Closing Explorer (PID %lu): it has the VxKex shell extension loaded.", Process.th32ProcessID);
        if (TerminateProcess(Handle, 0)) { WaitForSingleObject(Handle, 5000); Closed = TRUE; }
        CloseHandle(Handle);
    } while (Process32Next(Processes, &Process));
    CloseHandle(Processes);
    if (Closed) Sleep(1500);
    return Closed;
}

static VOID RestoreExplorer(VOID)
{
    unsigned Index;
    // Winlogon normally restarts the shell (AutoRestartShell).
    for (Index = 0; Index < 10 && !ExplorerRunning(); ++Index) Sleep(500);
    if (!ExplorerRunning()) {
        WCHAR Explorer[MAX_PATH];
        if (GetWindowsDirectory(Explorer, ARRAYSIZE(Explorer)) && SUCCEEDED(StringCchCat(Explorer, ARRAYSIZE(Explorer), L"\\explorer.exe")))
            ShellExecute(NULL, NULL, Explorer, NULL, NULL, SW_SHOWNORMAL);
    }
}

//
// Product registration (inside the setup transaction) and Start menu
//

static LONG PutString(HKEY Key, PCWSTR Name, PCWSTR Value)
{
    return RegSetValueEx(Key, Name, 0, REG_SZ, (const BYTE *)Value, (DWORD)((wcslen(Value) + 1) * sizeof(WCHAR)));
}

static LONG RegisterProduct(PKXCFG_SETUP_CONTEXT Context, BOOLEAN Install, HANDLE Transaction, PVOID Parameter)
{
    HKEY Key; LONG Error; DWORD One = 1, Type, Bytes; WCHAR Text[MAX_PATH * 2], Old[MAX_PATH * 2];
    PCWSTR Previous = (PCWSTR)Parameter;
    if (Install && Previous) {
        // Moving: the old directory (with its Logs folder) was removed, so a
        // default log directory below it must follow the installation.
        Error = RegOpenKeyTransacted(Context->MachineSoftware, L"VXsoft\\VxKex", 0,
            KEY_ALL_ACCESS | KEY_WOW64_64KEY, &Key, Transaction, NULL);
        if (Error) return Error;
        Bytes = sizeof(Old) - sizeof(WCHAR);
        if (FAILED(StringCchPrintf(Text, ARRAYSIZE(Text), L"%s\\Logs", Previous))) Error = ERROR_BAD_PATHNAME;
        else if (!RegQueryValueEx(Key, L"LogDir", NULL, &Type, (PBYTE)Old, &Bytes) && Type == REG_SZ) {
            Old[Bytes / sizeof(WCHAR)] = 0;
            if (!_wcsicmp(Old, Text) && SUCCEEDED(StringCchPrintf(Text, ARRAYSIZE(Text), L"%s\\Logs", Context->Target)))
                Error = PutString(Key, L"LogDir", Text);
        }
        RegCloseKey(Key);
        if (Error) return Error;
    }
    if (!Install) {
        Error = RegDeleteKeyTransacted(Context->MachineSoftware, ARP_KEY, KEY_WOW64_64KEY, 0, Transaction, NULL);
        return Error == ERROR_FILE_NOT_FOUND ? 0 : Error;
    }
    Error = RegCreateKeyTransacted(Context->MachineSoftware, ARP_KEY, 0, NULL, 0,
        KEY_ALL_ACCESS | KEY_WOW64_64KEY, NULL, &Key, NULL, Transaction, NULL);
    if (Error) return Error;
    Error = PutString(Key, L"DisplayName", PRODUCT_NAME L" (x64)");
    if (!Error) Error = PutString(Key, L"DisplayVersion", SETUP_VERSION);
    if (!Error) Error = PutString(Key, L"Publisher", L"VxKex Vista");
    if (!Error) Error = PutString(Key, L"URLInfoAbout", L"https://github.com/Yasai-Douhu/VxKex_Vista");
    if (!Error) Error = PutString(Key, L"InstallLocation", Context->Target);
    if (!Error && SUCCEEDED(StringCchPrintf(Text, ARRAYSIZE(Text), L"%s\\KexCfg.exe,0", Context->Target)))
        Error = PutString(Key, L"DisplayIcon", Text);
    if (!Error && SUCCEEDED(StringCchPrintf(Text, ARRAYSIZE(Text), L"\"%s\\VxKexSetup.exe\" /uninstall", Context->Target)))
        Error = PutString(Key, L"UninstallString", Text);
    if (!Error && SUCCEEDED(StringCchPrintf(Text, ARRAYSIZE(Text), L"\"%s\\VxKexSetup.exe\" --silent --uninstall", Context->Target)))
        Error = PutString(Key, L"QuietUninstallString", Text);
    if (!Error && SUCCEEDED(StringCchPrintf(Text, ARRAYSIZE(Text), L"\"%s\\VxKexSetup.exe\"", Context->Target)))
        Error = PutString(Key, L"ModifyPath", Text);
    if (!Error) Error = RegSetValueEx(Key, L"NoRepair", 0, REG_DWORD, (const BYTE *)&One, sizeof(One));
    RegCloseKey(Key); return Error;
}

static const struct { PCWSTR Name, File, Arguments, Description; } Shortcuts[] = {
    {L"VxKex Configuration", L"KexCfg.exe", NULL, L"Configure VxKex for programs and global settings"},
    {L"VxKex Loader", L"VxKexLdr.exe", NULL, L"Run a program with VxKex enabled"},
    {L"VxKex Log Viewer", L"VxlView.exe", NULL, L"View VxKex log files"},
    {L"Uninstall VxKex", L"VxKexSetup.exe", L"/uninstall", L"Update, move or remove VxKex"},
};

static DWORD ShortcutFolder(PWSTR Folder, DWORD Chars)
{
    WCHAR Programs[MAX_PATH]; HRESULT Result = SHGetFolderPath(NULL, CSIDL_COMMON_PROGRAMS, NULL, SHGFP_TYPE_CURRENT, Programs);
    if (FAILED(Result)) return HRESULT_CODE(Result);
    return FAILED(StringCchPrintf(Folder, Chars, L"%s\\VxKex", Programs)) ? ERROR_BAD_PATHNAME : 0;
}

static VOID RemoveShortcuts(VOID)
{
    WCHAR Folder[MAX_PATH], Path[MAX_PATH]; unsigned Index;
    if (ShortcutFolder(Folder, ARRAYSIZE(Folder))) return;
    for (Index = 0; Index < ARRAYSIZE(Shortcuts); ++Index)
        if (SUCCEEDED(StringCchPrintf(Path, ARRAYSIZE(Path), L"%s\\%s.lnk", Folder, Shortcuts[Index].Name))) DeleteFile(Path);
    RemoveDirectory(Folder);
}

static DWORD CreateShortcuts(PCWSTR Target)
{
    WCHAR Folder[MAX_PATH], Path[MAX_PATH], File[MAX_PATH]; unsigned Index; HRESULT Result = S_OK;
    DWORD Error = ShortcutFolder(Folder, ARRAYSIZE(Folder));
    if (Error) return Error;
    if (!CreateDirectory(Folder, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return GetLastError();
    for (Index = 0; Index < ARRAYSIZE(Shortcuts) && SUCCEEDED(Result); ++Index) {
        IShellLinkW *Link; IPersistFile *Persist;
        if (FAILED(StringCchPrintf(Path, ARRAYSIZE(Path), L"%s\\%s.lnk", Folder, Shortcuts[Index].Name)) ||
            FAILED(StringCchPrintf(File, ARRAYSIZE(File), L"%s\\%s", Target, Shortcuts[Index].File))) return ERROR_BAD_PATHNAME;
        Result = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (PVOID *)&Link);
        if (FAILED(Result)) break;
        Link->lpVtbl->SetPath(Link, File);
        Link->lpVtbl->SetWorkingDirectory(Link, Target);
        Link->lpVtbl->SetDescription(Link, Shortcuts[Index].Description);
        if (Shortcuts[Index].Arguments) Link->lpVtbl->SetArguments(Link, Shortcuts[Index].Arguments);
        Result = Link->lpVtbl->QueryInterface(Link, &IID_IPersistFile, (PVOID *)&Persist);
        if (SUCCEEDED(Result)) { Result = Persist->lpVtbl->Save(Persist, Path, TRUE); Persist->lpVtbl->Release(Persist); }
        Link->lpVtbl->Release(Link);
    }
    if (FAILED(Result)) return HRESULT_CODE(Result) ? HRESULT_CODE(Result) : ERROR_GEN_FAILURE;
    SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATH, Folder, NULL);
    return 0;
}

//
// The setup operation (worker thread or silent mode)
//

static DWORD Perform(VOID)
{
    WCHAR Work[MAX_PATH], Package[MAX_PATH], Copy[MAX_PATH];
    VISTA_SETUP_REQUEST Request = {0}; DWORD Error = 0, ShortcutError; BOOL ExplorerClosed;
    BOOL WorkCreated = FALSE;
    Work[0] = 0;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    Log(L"Setup %s: target=%s previous=%s keep=%u move=%u version=%s.", G.Install ? L"install" : L"uninstall",
        G.Target, G.Move ? G.Installed : L"-", G.Keep, G.Move, SETUP_VERSION);
    if (G.Install) {
        Status(L"Extracting setup files...");
        G.Stage = L"extract-package";
        Error = CreateWorkDirectory(Work, ARRAYSIZE(Work));
        if (!Error) { WorkCreated = TRUE; Error = ExtractPayload(Work, Package, ARRAYSIZE(Package)); }
        // The installed setup is used later by Programs and Features.
        if (!Error && FAILED(StringCchPrintf(Copy, ARRAYSIZE(Copy), L"%s\\VxKexSetup.exe", Package))) Error = ERROR_BAD_PATHNAME;
        if (!Error && !CopyFile(G.Self, Copy, TRUE)) Error = GetLastError();
        if (Error) goto Done;
    }
    Status(L"Preparing the shell extension...");
    ExplorerClosed = ReleaseShellExtension(G.IsInstalled ? G.Installed : NULL, G.Target);
    Status(G.Install ? (G.IsInstalled ? L"Updating VxKex..." : L"Installing VxKex...") : L"Removing VxKex...");
    Request.Package = G.Install ? Package : NULL;
    Request.Target = G.Target;
    Request.PreviousTarget = G.Move ? G.Installed : NULL;
    Request.UserSid = G.UserSid;
    Request.Install = (BOOLEAN)G.Install;
    Request.KeepSettings = (BOOLEAN)(G.Install || G.Keep);
    Request.Extra = RegisterProduct;
    Request.ExtraParameter = (PVOID)Request.PreviousTarget;
    Error = VistaSetupExecute(&Request);
    G.Stage = Request.StageName;
    Log(L"Engine result: stage=%s status=%lu.", Request.StageName, Error);
    if (!Error) {
        Status(L"Updating Start menu shortcuts...");
        RemoveShortcuts();
        if (G.Install && G.StartMenu) {
            ShortcutError = CreateShortcuts(G.Target);
            if (ShortcutError) Log(L"Start menu shortcuts could not be created: %lu.", ShortcutError);
        }
    }
    if (ExplorerClosed) { Status(L"Restarting Explorer..."); RestoreExplorer(); }
Done:
    if (WorkCreated) DeleteTree(Work, 0);
    CoUninitialize();
    Log(L"Setup finished: stage=%s status=%lu.", G.Stage ? G.Stage : L"-", Error);
    return Error;
}

static DWORD WINAPI Worker(PVOID Parameter)
{
    UNREFERENCED_PARAMETER(Parameter);
    G.Result = Perform();
    PostMessage(G.Window, WM_SETUP_DONE, 0, 0);
    return 0;
}

//
// User interface
//

static const int InstallControls[] = {IDC_DIRLABEL, IDC_DIRECTORY, IDC_BROWSE, IDC_STARTMENU};
static const int MaintainControls[] = {IDC_DIRLABEL, IDC_DIRECTORY, IDC_REPAIR, IDC_MOVE, IDC_UNINSTALL, IDC_KEEP};
static const int AllOptionControls[] = {IDC_DIRLABEL, IDC_DIRECTORY, IDC_BROWSE, IDC_STARTMENU,
    IDC_REPAIR, IDC_MOVE, IDC_UNINSTALL, IDC_KEEP};

static VOID ShowControls(HWND Window, const int *Ids, unsigned Count, int Show)
{
    unsigned Index;
    for (Index = 0; Index < Count; ++Index) ShowWindow(GetDlgItem(Window, Ids[Index]), Show);
}

static VOID UpdateMaintenanceState(HWND Window)
{
    BOOL Remove = IsDlgButtonChecked(Window, IDC_UNINSTALL) == BST_CHECKED;
    EnableWindow(GetDlgItem(Window, IDC_KEEP), Remove);
    EnableWindow(GetDlgItem(Window, IDC_MOVE), !Remove);
    SetDlgItemText(Window, IDOK, Remove ? L"&Uninstall" : L"&Update");
}

static VOID FormatVersion(DWORD Version, PWSTR Buffer, DWORD Chars)
{
    // KEX_VERSION_DW: bit 31 set, then major(7) minor(8) patch(?) build. Show raw build if unknown.
    if (!Version) StringCchCopy(Buffer, Chars, L"unknown version");
    else StringCchPrintf(Buffer, Chars, L"build %lu", Version & 0xffff);
}

static VOID InitializeDialog(HWND Window)
{
    WCHAR Text[1024], Installed[64]; LOGFONT Font; HFONT DialogFont; HICON Icon;
    G.Window = Window;
    Icon = LoadIcon(GetModuleHandle(NULL), MAKEINTRESOURCE(IDI_SETUP));
    SendMessage(Window, WM_SETICON, ICON_BIG, (LPARAM)Icon);
    SendMessage(Window, WM_SETICON, ICON_SMALL, (LPARAM)Icon);
    DialogFont = (HFONT)SendMessage(Window, WM_GETFONT, 0, 0);
    if (DialogFont && GetObject(DialogFont, sizeof(Font), &Font)) {
        Font.lfWeight = FW_BOLD; Font.lfHeight = Font.lfHeight * 5 / 4;
        G.HeadingFont = CreateFontIndirect(&Font);
        if (G.HeadingFont) SendDlgItemMessage(Window, IDC_HEADING, WM_SETFONT, (WPARAM)G.HeadingFont, FALSE);
    }
    SetWindowText(Window, PRODUCT_NAME L" Setup");
    ShowControls(Window, AllOptionControls, ARRAYSIZE(AllOptionControls), SW_HIDE);
    ShowWindow(GetDlgItem(Window, IDC_PROGRESS), SW_HIDE);
    ShowWindow(GetDlgItem(Window, IDC_STATUS), SW_HIDE);
    if (!G.IsInstalled) {
        SetDlgItemText(Window, IDC_HEADING, L"Install " PRODUCT_NAME);
        StringCchPrintf(Text, ARRAYSIZE(Text),
            L"Setup will install VxKex %s (x64). VxKex lets selected programs written for newer "
            L"versions of Windows run on Windows Vista and Server 2008.\r\n\r\n"
            L"Choose the folder to install VxKex in, then click Install.", SETUP_VERSION);
        SetDlgItemText(Window, IDC_TEXT, Text);
        SetDlgItemText(Window, IDC_DIRLABEL, L"&Destination folder:");
        SetDlgItemText(Window, IDC_DIRECTORY, G.TargetArg ? G.TargetArg : G.Default);
        CheckDlgButton(Window, IDC_STARTMENU, BST_CHECKED);
        SetDlgItemText(Window, IDOK, L"&Install");
        ShowControls(Window, InstallControls, ARRAYSIZE(InstallControls), SW_SHOW);
    } else {
        FormatVersion(G.InstalledVersion, Installed, ARRAYSIZE(Installed));
        SetDlgItemText(Window, IDC_HEADING, L"Update or remove VxKex");
        StringCchPrintf(Text, ARRAYSIZE(Text),
            L"VxKex (%s) is installed on this computer. This setup contains VxKex %s.\r\n\r\n"
            L"Choose what you want to do, then click the button below.", Installed, SETUP_VERSION);
        SetDlgItemText(Window, IDC_TEXT, Text);
        SetDlgItemText(Window, IDC_DIRLABEL, L"Installed in:");
        SetDlgItemText(Window, IDC_DIRECTORY, G.Installed);
        SendDlgItemMessage(Window, IDC_DIRECTORY, EM_SETREADONLY, TRUE, 0);
        StringCchPrintf(Text, ARRAYSIZE(Text), L"&Move the installation to %s", G.Default);
        SetDlgItemText(Window, IDC_MOVE, Text);
        CheckDlgButton(Window, G.Uninstall ? IDC_UNINSTALL : IDC_REPAIR, BST_CHECKED);
        CheckDlgButton(Window, IDC_KEEP, BST_CHECKED);
        ShowControls(Window, MaintainControls, ARRAYSIZE(MaintainControls), SW_SHOW);
        if (!_wcsicmp(G.Installed, G.Default)) ShowWindow(GetDlgItem(Window, IDC_MOVE), SW_HIDE);
        else CheckDlgButton(Window, IDC_MOVE, BST_CHECKED);
        UpdateMaintenanceState(Window);
    }
}

static VOID Browse(HWND Window)
{
    BROWSEINFO Info = {0}; PIDLIST_ABSOLUTE List; WCHAR Path[MAX_PATH], Result[MAX_PATH];
    Info.hwndOwner = Window;
    Info.lpszTitle = L"Choose the folder in which a VxKex folder will be created.";
    Info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    List = SHBrowseForFolder(&Info);
    if (!List) return;
    if (SHGetPathFromIDList(List, Path)) {
        SIZE_T Length = wcslen(Path);
        if (Length && Path[Length - 1] == L'\\') Path[--Length] = 0;
        if (Length >= 6 && !_wcsicmp(Path + Length - 6, L"\\VxKex")) StringCchCopy(Result, ARRAYSIZE(Result), Path);
        else StringCchPrintf(Result, ARRAYSIZE(Result), L"%s\\VxKex", Path);
        SetDlgItemText(Window, IDC_DIRECTORY, Result);
    }
    CoTaskMemFree(List);
}

// Returns FALSE to stay on the options page.
static BOOL CollectOptions(HWND Window)
{
    WCHAR Entered[MAX_PATH], Full[MAX_PATH]; DWORD Length;
    if (!G.IsInstalled) {
        GetDlgItemText(Window, IDC_DIRECTORY, Entered, ARRAYSIZE(Entered));
        Length = GetFullPathName(Entered, ARRAYSIZE(Full), Full, NULL);
        if (!Length || Length >= ARRAYSIZE(Full) || PathIsRelative(Entered) || PathIsUNC(Full) ||
            wcspbrk(Full, L"\"*?<>|")) {
            MessageBox(Window, L"Enter a full local folder path, for example C:\\Program Files\\VxKex.", PRODUCT_NAME, MB_ICONWARNING);
            return FALSE;
        }
        while (Length > 3 && Full[Length - 1] == L'\\') Full[--Length] = 0;
        StringCchCopy(G.Target, ARRAYSIZE(G.Target), Full);
        G.Install = TRUE; G.Move = FALSE; G.Keep = TRUE;
        G.StartMenu = IsDlgButtonChecked(Window, IDC_STARTMENU) == BST_CHECKED;
    } else if (IsDlgButtonChecked(Window, IDC_UNINSTALL) == BST_CHECKED) {
        StringCchCopy(G.Target, ARRAYSIZE(G.Target), G.Installed);
        G.Install = FALSE; G.Move = FALSE; G.StartMenu = FALSE;
        G.Keep = IsDlgButtonChecked(Window, IDC_KEEP) == BST_CHECKED;
        if (!G.Keep && MessageBox(Window,
            L"All VxKex settings, including the per-program compatibility settings, will be removed. Continue?",
            PRODUCT_NAME, MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES) return FALSE;
    } else {
        G.Install = TRUE; G.Keep = TRUE; G.StartMenu = TRUE;
        G.Move = IsWindowVisible(GetDlgItem(Window, IDC_MOVE)) && IsDlgButtonChecked(Window, IDC_MOVE) == BST_CHECKED;
        StringCchCopy(G.Target, ARRAYSIZE(G.Target), G.Move ? G.Default : G.Installed);
    }
    return TRUE;
}

// Mapped VxKex images cannot be replaced; ask the user to close the programs.
static BOOL ConfirmNoVxKexProcesses(HWND Window)
{
    WCHAR List[2048], Text[3072];
    for (;;) {
        FindVxKexProcesses(G.IsInstalled ? G.Installed : NULL, G.Target, List, ARRAYSIZE(List));
        if (!List[0]) return TRUE;
        StringCchPrintf(Text, ARRAYSIZE(Text),
            L"These programs are using VxKex and must be closed before setup can continue:\r\n\r\n%s\r\n"
            L"Close them and click Try Again. Click Continue to try anyway (setup makes no changes if a file is in use).", List);
        switch (MessageBox(Window, Text, PRODUCT_NAME, MB_ICONWARNING | MB_CANCELTRYCONTINUE)) {
        case IDTRYAGAIN: continue;
        case IDCONTINUE: return TRUE;
        default: return FALSE;
        }
    }
}

static VOID StartSetup(HWND Window)
{
    HANDLE Thread;
    if (!CollectOptions(Window)) return;
    if (!ConfirmNoVxKexProcesses(Window)) return;
    ShowControls(Window, AllOptionControls, ARRAYSIZE(AllOptionControls), SW_HIDE);
    SetDlgItemText(Window, IDC_HEADING, G.Install ? (G.IsInstalled ? L"Updating VxKex" : L"Installing VxKex") : L"Removing VxKex");
    SetDlgItemText(Window, IDC_TEXT, L"Please wait while setup applies the changes. Explorer may restart if it is "
        L"using the VxKex shell extension.");
    ShowWindow(GetDlgItem(Window, IDC_PROGRESS), SW_SHOW);
    ShowWindow(GetDlgItem(Window, IDC_STATUS), SW_SHOW);
    SetWindowLongPtr(GetDlgItem(Window, IDC_PROGRESS), GWL_STYLE,
        GetWindowLongPtr(GetDlgItem(Window, IDC_PROGRESS), GWL_STYLE) | PBS_MARQUEE);
    SendDlgItemMessage(Window, IDC_PROGRESS, PBM_SETMARQUEE, TRUE, 40);
    EnableWindow(GetDlgItem(Window, IDOK), FALSE);
    EnableWindow(GetDlgItem(Window, IDCANCEL), FALSE);
    G.Busy = TRUE;
    Thread = CreateThread(NULL, 0, Worker, NULL, 0, NULL);
    if (!Thread) { G.Result = GetLastError(); PostMessage(Window, WM_SETUP_DONE, 0, 0); }
    else CloseHandle(Thread);
}

static VOID FinishSetup(HWND Window)
{
    WCHAR Text[1024], Reason[512]; HWND Progress = GetDlgItem(Window, IDC_PROGRESS);
    G.Busy = FALSE; G.Finished = TRUE;
    SendMessage(Progress, PBM_SETMARQUEE, FALSE, 0);
    SetWindowLongPtr(Progress, GWL_STYLE, GetWindowLongPtr(Progress, GWL_STYLE) & ~PBS_MARQUEE);
    SendMessage(Progress, PBM_SETRANGE32, 0, 100);
    SendMessage(Progress, PBM_SETPOS, 100, 0);
    if (!G.Result) {
        SetDlgItemText(Window, IDC_HEADING, G.Install ? L"VxKex is ready" : L"VxKex was removed");
        if (G.Install) StringCchPrintf(Text, ARRAYSIZE(Text),
            L"VxKex %s was installed in %s.\r\n\r\nTo use VxKex with a program, open its Properties and "
            L"use the VxKex tab, use \"VxKex Configuration\", or start it with \"VxKex Loader\" from the Start menu.",
            SETUP_VERSION, G.Target);
        else StringCchCopy(Text, ARRAYSIZE(Text), G.Keep ?
            L"VxKex was removed. Your compatibility settings were kept for a later installation." :
            L"VxKex and all of its settings were removed.");
        SetDlgItemText(Window, IDC_STATUS, L"Completed successfully.");
    } else {
        ErrorText(G.Result, Reason, ARRAYSIZE(Reason));
        SetDlgItemText(Window, IDC_HEADING, L"Setup did not complete");
        StringCchPrintf(Text, ARRAYSIZE(Text),
            L"Setup failed while performing \"%s\":\r\n%s (%lu)\r\n\r\n"
            L"All changes were rolled back. If a file is in use, close programs that use VxKex and run setup again. "
            L"Details are in %%windir%%\\Temp\\VxKexSetup.log.",
            G.Stage ? G.Stage : L"setup", Reason, G.Result);
        SetDlgItemText(Window, IDC_STATUS, L"");
    }
    SetDlgItemText(Window, IDC_TEXT, Text);
    SetDlgItemText(Window, IDOK, L"&Finish");
    EnableWindow(GetDlgItem(Window, IDOK), TRUE);
    ShowWindow(GetDlgItem(Window, IDCANCEL), SW_HIDE);
    SetFocus(GetDlgItem(Window, IDOK));
}

static INT_PTR CALLBACK DialogProc(HWND Window, UINT Message, WPARAM WParam, LPARAM LParam)
{
    switch (Message) {
    case WM_INITDIALOG:
        InitializeDialog(Window);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(WParam)) {
        case IDOK:
            if (G.Finished) EndDialog(Window, G.Result);
            else if (!G.Busy) StartSetup(Window);
            return TRUE;
        case IDCANCEL:
            if (!G.Busy) EndDialog(Window, G.Finished ? G.Result : ERROR_CANCELLED);
            return TRUE;
        case IDC_BROWSE:
            Browse(Window);
            return TRUE;
        case IDC_REPAIR:
        case IDC_UNINSTALL:
            UpdateMaintenanceState(Window);
            return TRUE;
        }
        break;
    case WM_SETUP_STATUS:
        SetDlgItemText(Window, IDC_STATUS, (PCWSTR)LParam);
        return TRUE;
    case WM_SETUP_DONE:
        FinishSetup(Window);
        return TRUE;
    case WM_DESTROY:
        if (G.HeadingFont) DeleteObject(G.HeadingFont);
        return FALSE;
    }
    return FALSE;
}

//
// Process start-up: arguments, elevation, relocation
//

static PWSTR ArgumentsAfterImage(VOID)
{
    PWSTR Line = GetCommandLine();
    if (*Line == L'"') { ++Line; while (*Line && *Line != L'"') ++Line; if (*Line) ++Line; }
    else while (*Line && *Line != L' ' && *Line != L'\t') ++Line;
    while (*Line == L' ' || *Line == L'\t') ++Line;
    return Line;
}

static DWORD Relaunch(PCWSTR Image, PCWSTR Verb, PCWSTR Prefix, BOOL Wait)
{
    SHELLEXECUTEINFO Info = {sizeof(Info)}; WCHAR Parameters[4096]; DWORD Exit = 0;
    if (FAILED(StringCchPrintf(Parameters, ARRAYSIZE(Parameters), L"%s %s", Prefix, ArgumentsAfterImage()))) return ERROR_FILENAME_EXCED_RANGE;
    Info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    Info.lpVerb = Verb; Info.lpFile = Image; Info.lpParameters = Parameters; Info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteEx(&Info)) return GetLastError();
    if (Info.hProcess) {
        if (Wait && WaitForSingleObject(Info.hProcess, INFINITE) == WAIT_OBJECT_0) GetExitCodeProcess(Info.hProcess, &Exit);
        CloseHandle(Info.hProcess);
    }
    return Exit;
}

// Wait until no other process runs the image at Path (the original setup that
// relaunched this copy), so that the installation directory can be removed.
static VOID WaitForImageRelease(PCWSTR Path)
{
    unsigned Attempt;
    for (Attempt = 0; Attempt < 40; ++Attempt) {
        HANDLE Processes = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        PROCESSENTRY32 Process = {sizeof(Process)}; BOOL Busy = FALSE;
        if (Processes == INVALID_HANDLE_VALUE) return;
        if (Process32First(Processes, &Process)) do {
            HANDLE Handle; WCHAR Image[MAX_PATH]; DWORD Size = ARRAYSIZE(Image);
            if (Process.th32ProcessID == GetCurrentProcessId() || _wcsicmp(Process.szExeFile, L"VxKexSetup.exe")) continue;
            Handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Process.th32ProcessID);
            if (!Handle) continue;
            if (QueryFullProcessImageName(Handle, 0, Image, &Size) && !_wcsicmp(Image, Path)) Busy = TRUE;
            CloseHandle(Handle);
        } while (!Busy && Process32Next(Processes, &Process));
        CloseHandle(Processes);
        if (!Busy) return;
        Sleep(250);
    }
}

// Setup cannot remove or replace its own running image. When started from the
// installation (Programs and Features), continue from a protected copy.
static DWORD RelocateFromInstallation(VOID)
{
    WCHAR Work[MAX_PATH], Copy[MAX_PATH], Prefix[MAX_PATH + 64]; DWORD Error;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    Error = CreateWorkDirectory(Work, ARRAYSIZE(Work));
    CoUninitialize();
    if (Error) return Error;
    if (FAILED(StringCchPrintf(Copy, ARRAYSIZE(Copy), L"%s\\VxKexSetup.exe", Work))) return ERROR_BAD_PATHNAME;
    if (!CopyFile(G.Self, Copy, TRUE)) return GetLastError();
    // The copy is removed at the next restart; it may still be running now.
    MoveFileEx(Copy, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
    MoveFileEx(Work, NULL, MOVEFILE_DELAY_UNTIL_REBOOT);
    if (FAILED(StringCchPrintf(Prefix, ARRAYSIZE(Prefix), L"--relocated \"%s\"", G.Self))) return ERROR_BAD_PATHNAME;
    Log(L"Continuing from %s.", Copy);
    return Relaunch(Copy, NULL, Prefix, FALSE);
}

static VOID ParseArguments(int Count, PWSTR *Args)
{
    int Index;
    for (Index = 1; Index < Count; ++Index) {
        PCWSTR Arg = Args[Index];
        if (!_wcsicmp(Arg, L"/uninstall") || !_wcsicmp(Arg, L"--uninstall")) { G.Uninstall = TRUE; G.ExplicitAction = TRUE; }
        else if (!_wcsicmp(Arg, L"--install")) { G.Uninstall = FALSE; G.ExplicitAction = TRUE; }
        else if (!_wcsicmp(Arg, L"--silent") || !_wcsicmp(Arg, L"/S")) G.Silent = TRUE;
        else if (!_wcsicmp(Arg, L"--remove-settings")) G.RemoveSettings = TRUE;
        else if (!_wcsicmp(Arg, L"--relocated") && Index + 1 < Count) { G.Relocated = TRUE; WaitForImageRelease(Args[++Index]); }
        else if (!_wcsicmp(Arg, L"--user-sid") && Index + 1 < Count) G.UserSidArg = Args[++Index];
        else if (!_wcsicmp(Arg, L"--target") && Index + 1 < Count) G.TargetArg = Args[++Index];
    }
}

static int Message(PCWSTR Text, UINT Flags)
{
    if (G.Silent) { Log(L"%s", Text); return IDOK; }
    return MessageBox(NULL, Text, PRODUCT_NAME L" Setup", Flags);
}

VOID __cdecl SetupEntry(VOID)
{
    int Count; PWSTR *Args = CommandLineToArgvW(GetCommandLine(), &Count); DWORD Error = 0, Length;
    INITCOMMONCONTROLSEX Controls = {sizeof(Controls), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    if (!Args) ExitProcess(GetLastError());
    ParseArguments(Count, Args);
    InitCommonControlsEx(&Controls);
    Length = GetModuleFileName(NULL, G.Self, ARRAYSIZE(G.Self));
    if (!Length || Length >= ARRAYSIZE(G.Self)) ExitProcess(ERROR_BAD_PATHNAME);
    if (!NativeVista64()) {
        Message(L"This version of VxKex can only be installed on Windows Vista or Windows Server 2008 (x64).", MB_ICONERROR);
        ExitProcess(ERROR_OLD_WIN_VERSION);
    }
    if (!Elevated()) {
        // Record the invoking user before UAC so that their settings are used.
        PWSTR Sid; WCHAR Prefix[256];
        Error = VistaSetupCurrentSid(&Sid);
        if (!Error) {
            StringCchPrintf(Prefix, ARRAYSIZE(Prefix), L"--user-sid %s", Sid);
            LocalFree(Sid);
            Error = Relaunch(G.Self, L"runas", Prefix, G.Silent);
        }
        ExitProcess(Error);
    }
    if (G.UserSidArg) G.UserSid = (PWSTR)G.UserSidArg;
    else if (VistaSetupCurrentSid(&G.UserSid)) G.UserSid = NULL;
    // Per-user settings apply only to real accounts, not to SYSTEM or services.
    if (G.UserSid && _wcsnicmp(G.UserSid, L"S-1-5-21-", 9)) G.UserSid = NULL;
    G.IsInstalled = !VistaSetupQueryInstalled(G.Installed, ARRAYSIZE(G.Installed), &G.InstalledVersion) && G.Installed[0];
    Error = VistaSetupDefaultTarget(G.Default, ARRAYSIZE(G.Default));
    if (Error) ExitProcess(Error);
    if (!G.Relocated && ((G.IsInstalled && VistaSetupPathWithin(G.Installed, G.Self)) ||
        (G.TargetArg && VistaSetupPathWithin(G.TargetArg, G.Self)))) {
        Error = RelocateFromInstallation();
        if (Error) Message(L"Setup could not start from a temporary location.", MB_ICONERROR);
        ExitProcess(Error);
    }
    if (G.Silent) {
        G.StartMenu = TRUE;
        if (G.Uninstall) {
            if (!G.IsInstalled) { Log(L"Nothing to uninstall."); ExitProcess(ERROR_PRODUCT_UNINSTALLED); }
            G.Install = FALSE; G.Keep = !G.RemoveSettings; G.Move = FALSE;
            StringCchCopy(G.Target, ARRAYSIZE(G.Target), G.Installed);
        } else {
            G.Install = TRUE; G.Keep = TRUE;
            StringCchCopy(G.Target, ARRAYSIZE(G.Target), G.TargetArg ? G.TargetArg : G.IsInstalled ? G.Installed : G.Default);
            G.Move = G.IsInstalled && _wcsicmp(G.Target, G.Installed);
        }
        {
            WCHAR List[2048];
            FindVxKexProcesses(G.IsInstalled ? G.Installed : NULL, G.Target, List, ARRAYSIZE(List));
            if (List[0]) Log(L"Processes using VxKex:\r\n%s", List);
        }
        Error = Perform();
        ExitProcess(Error);
    }
    Error = (DWORD)DialogBox(GetModuleHandle(NULL), MAKEINTRESOURCE(IDD_SETUP), NULL, DialogProc);
    ExitProcess(Error == (DWORD)-1 ? GetLastError() : Error);
}
