#pragma once
// Transactional setup engine shared by VistaSetup.exe (CLI) and
// VxKexSetup.exe (GUI). All registry and file changes of one request are made
// in a single KTM transaction and are committed only if every stage succeeds.

typedef LONG (*VISTA_SETUP_EXTRA)(PKXCFG_SETUP_CONTEXT Context, BOOLEAN Install,
    HANDLE Transaction, PVOID Parameter);

typedef struct _VISTA_SETUP_REQUEST {
    PCWSTR Package;         // Absolute package directory (install only).
    PCWSTR Target;          // Absolute installation directory.
    PCWSTR PreviousTarget;  // Optional: existing installation to move from (install only).
    PCWSTR UserSid;         // Optional: user whose preferences are kept/removed.
    BOOLEAN Install, KeepSettings, CheckOnly;
    VISTA_SETUP_EXTRA Extra;// Optional: runs inside the transaction after the engine.
    PVOID ExtraParameter;
    PCWSTR StageName;       // Output: last stage attempted.
} VISTA_SETUP_REQUEST, *PVISTA_SETUP_REQUEST;

DWORD VistaSetupExecute(PVISTA_SETUP_REQUEST Request);
DWORD VistaSetupCheckPackageVersion(PCWSTR Package);
// Installed KexDir and InstalledVersion. Returns ERROR_FILE_NOT_FOUND if none.
DWORD VistaSetupQueryInstalled(PWSTR Directory, DWORD Chars, PDWORD Version);
// %ProgramFiles%\VxKex (native 64-bit Program Files).
DWORD VistaSetupDefaultTarget(PWSTR Directory, DWORD Chars);
DWORD VistaSetupCurrentSid(PWSTR *Sid);
BOOL VistaSetupPathWithin(PCWSTR Parent, PCWSTR Child);
