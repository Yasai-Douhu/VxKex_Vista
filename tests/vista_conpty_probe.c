// Generic ConPTY probe for VxKex on NT 6.0. Resolves the ConPTY API through
// GetProcAddress(kernel32) like Go/node/Rust do, spawns a console child on the
// pseudo console with CREATE_SUSPENDED (as Antigravity's language server
// does), resumes it and prints what arrives on the output pipe.
// Also checks that a HANDLE_LIST containing a console handle is accepted.
#define _WIN32_WINNT 0x0600
#include <windows.h>
#include <stdio.h>
typedef HRESULT (WINAPI *CPC)(COORD,HANDLE,HANDLE,DWORD,PVOID*);
typedef void (WINAPI *CLPC)(PVOID);
int wmain(int argc, wchar_t **argv)
{
	HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
	CPC create = (CPC) GetProcAddress(k32, "CreatePseudoConsole");
	CLPC close = (CLPC) GetProcAddress(k32, "ClosePseudoConsole");
	HANDLE inR, inW, outR, outW; PVOID pc = NULL; HRESULT hr;
	SIZE_T size = 0; LPPROC_THREAD_ATTRIBUTE_LIST list; STARTUPINFOEXW si; PROCESS_INFORMATION pi;
	wchar_t cmd[512]; char buf[4096]; DWORD n, total = 0, code = 0, start;
	HANDLE con;
	lstrcpynW(cmd, argc > 1 ? argv[1] : L"cmd.exe /c echo VXKEX_PTY_OK & ver", 512);
	setvbuf(stdout, NULL, _IONBF, 0);
	printf("CreatePseudoConsole=%p ClosePseudoConsole=%p\n", create, close);

	// HANDLE_LIST with a console handle (Git/Go stdio pattern).
	con = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	InitializeProcThreadAttributeList(NULL, 1, 0, &size);
	list = (LPPROC_THREAD_ATTRIBUTE_LIST) HeapAlloc(GetProcessHeap(), 0, size);
	InitializeProcThreadAttributeList(list, 1, 0, &size);
	printf("handle_list(console %p type %lu) update=%d err=%lu\n", con, GetFileType(con),
		UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &con, sizeof(con), NULL, NULL), GetLastError());
	DeleteProcThreadAttributeList(list); HeapFree(GetProcessHeap(), 0, list);

	if (!create) return 2;
	CreatePipe(&inR, &inW, NULL, 0); CreatePipe(&outR, &outW, NULL, 0);
	{ COORD sz; sz.X = 100; sz.Y = 30; hr = create(sz, inR, outW, 0, &pc); }
	printf("CreatePseudoConsole hr=%08lx hpc=%p\n", hr, pc);
	if (FAILED(hr)) return 3;
	CloseHandle(inR); CloseHandle(outW);

	size = 0; InitializeProcThreadAttributeList(NULL, 1, 0, &size);
	list = (LPPROC_THREAD_ATTRIBUTE_LIST) HeapAlloc(GetProcessHeap(), 0, size);
	InitializeProcThreadAttributeList(list, 1, 0, &size);
	printf("pty attribute update=%d err=%lu\n",
		UpdateProcThreadAttribute(list, 0, 0x20016, pc, sizeof(pc), NULL, NULL), GetLastError());
	ZeroMemory(&si, sizeof(si)); si.StartupInfo.cb = sizeof(si); si.lpAttributeList = list;
	si.StartupInfo.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES; si.StartupInfo.wShowWindow = SW_HIDE;
	if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE,
		EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
		NULL, NULL, &si.StartupInfo, &pi)) {
		printf("CreateProcessW failed %lu\n", GetLastError()); return 4;
	}
	printf("child pid=%lu resume=%lu\n", pi.dwProcessId, ResumeThread(pi.hThread));
	WaitForSingleObject(pi.hProcess, 10000);
	GetExitCodeProcess(pi.hProcess, &code);
	start = GetTickCount();
	while (GetTickCount() - start < 3000) {
		DWORD avail = 0;
		if (!PeekNamedPipe(outR, NULL, 0, NULL, &avail, NULL)) break;
		if (!avail) { Sleep(50); continue; }
		if (!ReadFile(outR, buf, sizeof(buf) - 1, &n, NULL) || !n) break;
		buf[n] = 0; total += n;
		{ DWORD i; for (i = 0; i < n; i++) if (buf[i] == 27) buf[i] = '^'; }
		printf("%s", buf);
	}
	printf("\nchild exit=%lu bytes=%lu\n", code, total);
	close(pc);
	DeleteProcThreadAttributeList(list); HeapFree(GetProcessHeap(), 0, list);
	return strstr(buf, "VXKEX_PTY_OK") || total ? 0 : 5;
}
