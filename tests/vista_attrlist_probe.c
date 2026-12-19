// Which dwAttributeCount values does NT 6.0 InitializeProcThreadAttributeList accept?
#define _WIN32_WINNT 0x0600
#include <windows.h>
#include <stdio.h>
int main(void)
{
	DWORD n;
	for (n = 0; n <= 12; n++) {
		SIZE_T size = 0; BOOL ok; DWORD err;
		SetLastError(0);
		ok = InitializeProcThreadAttributeList(NULL, n, 0, &size);
		err = GetLastError();
		printf("count=%lu ok=%d err=%lu size=%Iu\n", n, ok, err, size);
	}
	return 0;
}
