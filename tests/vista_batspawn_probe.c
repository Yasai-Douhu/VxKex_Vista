// Does NT 6.0 CreateProcessW accept a .cmd/.bat lpApplicationName together
// with EXTENDED_STARTUPINFO_PRESENT (Go's os/exec always uses it)?
#define _WIN32_WINNT 0x0600
#include <windows.h>
#include <stdio.h>
static void Try(const wchar_t *label, DWORD flags, BOOL list)
{
	wchar_t app[] = L"C:\\vxtest\\t.cmd", cmd[] = L"\"C:\\vxtest\\t.cmd\" arg1";
	STARTUPINFOEXW si; PROCESS_INFORMATION pi; SIZE_T size = 0; HANDLE r, w; SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
	DWORD code = 0; BOOL ok;
	CreatePipe(&r, &w, &sa, 0);
	ZeroMemory(&si, sizeof(si)); si.StartupInfo.cb = (flags & EXTENDED_STARTUPINFO_PRESENT) ? sizeof(si) : sizeof(STARTUPINFOW);
	si.StartupInfo.dwFlags = STARTF_USESTDHANDLES; si.StartupInfo.hStdOutput = w; si.StartupInfo.hStdError = w; si.StartupInfo.hStdInput = NULL;
	if (list) {
		InitializeProcThreadAttributeList(NULL, 1, 0, &size);
		si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST) HeapAlloc(GetProcessHeap(), 0, size);
		InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size);
		UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &w, sizeof(w), NULL, NULL);
	}
	ok = CreateProcessW(app, cmd, NULL, NULL, TRUE, flags | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, NULL, NULL, &si.StartupInfo, &pi);
	printf("%-28S ok=%d err=%lu", label, ok, ok ? 0 : GetLastError());
	CloseHandle(w);
	if (ok) { char b[256]; DWORD n = 0; WaitForSingleObject(pi.hProcess, 5000); GetExitCodeProcess(pi.hProcess, &code); ReadFile(r, b, 255, &n, NULL); b[n] = 0; printf(" exit=%lu out=%s", code, b); }
	printf("\n"); CloseHandle(r);
}
int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	Try(L"plain", 0, FALSE);
	Try(L"extended, no list", EXTENDED_STARTUPINFO_PRESENT, FALSE);
	Try(L"extended + handle list", EXTENDED_STARTUPINFO_PRESENT, TRUE);
	return 0;
}
