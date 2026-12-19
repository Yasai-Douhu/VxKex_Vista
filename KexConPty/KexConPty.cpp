// ConPTY API adaptation for NT 6.0 (Vista / Server 2008), using a real
// WinPTY 0.4.3 console agent. Loaded by KxBase (conpty.c) from
// %KexDir%\ConPTY. Ported from the NT 6.3 VxKex-NEXT provider: the Win8
// ConDrv pass-through is removed (NT 6.0 has no ConDrv) and WinPTY is loaded
// by full path because AddDllDirectory / LOAD_LIBRARY_SEARCH_* are absent.
// No fake successful spawn, stripped security attributes, or disk EXE patches.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <strsafe.h>
#include <cstdio>
#include <cstdarg>
#include "third_party/winpty.h"

#define API extern "C" __declspec(dllexport)
#define PTY_ATTRIBUTE ((DWORD_PTR)0x20016)
#define HANDLE_LIST_ATTRIBUTE ((DWORD_PTR)0x20002)
static const unsigned MAX_LISTS=128,MAX_ATTRIBUTES=64;
struct WinptyApi {
#define FN(n) decltype(&n) n;
 FN(winpty_config_new) FN(winpty_config_free) FN(winpty_config_set_initial_size)
 FN(winpty_config_set_agent_timeout) FN(winpty_open) FN(winpty_free)
 FN(winpty_conin_name) FN(winpty_conout_name) FN(winpty_set_size)
 FN(winpty_spawn_config_new) FN(winpty_spawn_config_free) FN(winpty_spawn)
 FN(winpty_error_free) FN(winpty_error_code)
#undef FN
};
static WinptyApi wp;
static INIT_ONCE backendOnce=INIT_ONCE_STATIC_INIT;
static LONG liveContexts,livePumps,liveLists;
static LONG64 nextToken;
static SRWLOCK registryLock=SRWLOCK_INIT;
struct Context;
struct Pump {Context *context;BOOL input;};
struct Context {
 Context *next;HANDLE token;LONG refs,closing;BOOL spawned;
 CRITICAL_SECTION rpc;winpty_t *pty;
 HANDLE hostIn,hostOut,agentIn,agentOut,inputThread,outputThread,childProcess;
 Pump inputPump,outputPump;
};
struct AttributeList {
 LPPROC_THREAD_ATTRIBUTE_LIST list;DWORD capacity,count;
 DWORD_PTR nativeAttributes[MAX_ATTRIBUTES];HANDLE console;
};
static Context *contexts;
static AttributeList lists[MAX_LISTS];
static unsigned nextEvict;

static void Trace(const char *format,...){
 WCHAR path[MAX_PATH];if(!GetEnvironmentVariableW(L"KEX_CONPTY_TRACE",path,MAX_PATH))return;
 char line[512];va_list args;va_start(args,format);int length=_vsnprintf_s(line,sizeof(line),_TRUNCATE,format,args);va_end(args);
 if(length<=0)return;HANDLE file=CreateFileW(path,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
 if(file!=INVALID_HANDLE_VALUE){DWORD bytes;WriteFile(file,line,(DWORD)length,&bytes,NULL);CloseHandle(file);}
}

static BOOL ValidateChannel(HANDLE channel,ACCESS_MASK required){
 // The ConPTY contract takes synchronous streams, not OVERLAPPED handles.
 // Query the actual NT file mode/access instead of reporting success for an
 // unusable channel and discovering the error only in a worker thread.
 struct IO_STATUS {union {LONG status;PVOID pointer;};ULONG_PTR information;} status;
 typedef LONG (NTAPI *QUERY_FILE)(HANDLE,IO_STATUS*,PVOID,ULONG,ULONG);
 QUERY_FILE query=(QUERY_FILE)GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryInformationFile");
 ULONG mode=0,access=0;
 if(GetFileType(channel)!=FILE_TYPE_PIPE||!query)return FALSE;
 if(query(channel,&status,&mode,sizeof(mode),16)<0||!(mode&0x30))return FALSE;
 if(query(channel,&status,&access,sizeof(access),8)<0||(access&required)!=required)return FALSE;
 return TRUE;
}

static BOOL CALLBACK LoadBackend(PINIT_ONCE,void*,void**) {
 HMODULE self,module;WCHAR path[MAX_PATH];
 if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCWSTR)LoadBackend,&self))return FALSE;
 DWORD n=GetModuleFileNameW(self,path,MAX_PATH);
 if(!n||n>=MAX_PATH){SetLastError(ERROR_INSUFFICIENT_BUFFER);return FALSE;}
 WCHAR *slash=wcsrchr(path,L'\\');if(!slash){SetLastError(ERROR_BAD_PATHNAME);return FALSE;}slash[1]=0;
 if(FAILED(StringCchCatW(path,MAX_PATH,L"winpty.dll"))){SetLastError(ERROR_INSUFFICIENT_BUFFER);return FALSE;}
 // winpty.dll sits beside this provider; it finds winpty-agent.exe next to itself.
 module=LoadLibraryExW(path,NULL,LOAD_WITH_ALTERED_SEARCH_PATH);
 DWORD loadErr=module?0:GetLastError();
 if(!module){SetLastError(loadErr);return FALSE;}
#define LOAD(n) wp.n=(decltype(wp.n))GetProcAddress(module,#n);if(!wp.n){FreeLibrary(module);SetLastError(ERROR_PROC_NOT_FOUND);return FALSE;}
 LOAD(winpty_config_new) LOAD(winpty_config_free) LOAD(winpty_config_set_initial_size)
 LOAD(winpty_config_set_agent_timeout) LOAD(winpty_open) LOAD(winpty_free)
 LOAD(winpty_conin_name) LOAD(winpty_conout_name) LOAD(winpty_set_size)
 LOAD(winpty_spawn_config_new) LOAD(winpty_spawn_config_free) LOAD(winpty_spawn)
 LOAD(winpty_error_free) LOAD(winpty_error_code)
#undef LOAD
 return TRUE; // Retained while contexts may hold backend code/data pointers.
}
static DWORD BackendError(winpty_error_ptr_t error,DWORD fallback=ERROR_GEN_FAILURE) {
 if(!error)return fallback;DWORD code=wp.winpty_error_code(error);wp.winpty_error_free(error);
 if(code==WINPTY_ERROR_OUT_OF_MEMORY)return ERROR_NOT_ENOUGH_MEMORY;
 if(code==WINPTY_ERROR_AGENT_EXE_MISSING)return ERROR_FILE_NOT_FOUND;
 if(code==WINPTY_ERROR_AGENT_TIMEOUT)return ERROR_TIMEOUT;
 if(code==WINPTY_ERROR_LOST_CONNECTION||code==WINPTY_ERROR_AGENT_DIED)return ERROR_BROKEN_PIPE;
 return fallback;
}
static void CloseOne(HANDLE &handle){if(handle&&handle!=INVALID_HANDLE_VALUE){CloseHandle(handle);}handle=NULL;}
static void Release(Context *c){if(InterlockedDecrement(&c->refs))return;
 CloseOne(c->hostIn);CloseOne(c->hostOut);CloseOne(c->agentIn);CloseOne(c->agentOut);
 CloseOne(c->inputThread);CloseOne(c->outputThread);CloseOne(c->childProcess);DeleteCriticalSection(&c->rpc);
 InterlockedDecrement(&liveContexts);HeapFree(GetProcessHeap(),0,c);
}
static Context *Acquire(HANDLE token){Context *found=NULL;AcquireSRWLockShared(&registryLock);
 for(Context *c=contexts;c;c=c->next)if(c->token==token){InterlockedIncrement(&c->refs);found=c;break;}
 ReleaseSRWLockShared(&registryLock);if(!found)SetLastError(ERROR_INVALID_HANDLE);return found;
}
// node-pty supplies synchronous server handles before its Node clients connect.
// ERROR_PIPE_LISTENING is that transient state, not EOF. Do not call
// ConnectNamedPipe here: the caller owns the server connection handshake.
// Wait only through initial unconnected-server states; broken/disconnected pipes still terminate the pump.
static BOOL ReadChannel(Context *c,HANDLE handle,char *data,DWORD capacity,DWORD *count,PBOOL connected,BOOL drain){BOOL reported=FALSE;
 for(;;){
  BOOL closing=InterlockedCompareExchange(&c->closing,0,0)!=0;
  if(closing&&!drain){SetLastError(ERROR_OPERATION_ABORTED);return FALSE;}
  // DuplicateHandle shares a synchronous FILE_OBJECT with the caller. An idle
  // ReadFile can hold its I/O lock and block node-pty's ConnectNamedPipe even
  // after the client has connected. Peek first and read only available bytes;
  // the PTY exclusively owns consumption of this input stream.
  DWORD available=0;
  if(PeekNamedPipe(handle,NULL,0,NULL,&available,NULL)){
   *connected=TRUE;
   if(available)return ReadFile(handle,data,available<capacity?available:capacity,count,NULL);
   if(closing){SetLastError(ERROR_OPERATION_ABORTED);return FALSE;}
   Sleep(5);continue;
  }
  // NT6.3 PeekNamedPipe reports BAD_PIPE for an initially unconnected server,
  // whereas ReadFile reports PIPE_LISTENING. Once connected, neither is EOF
  // retryable: do not revive a stream after the client has disconnected.
  DWORD error=GetLastError();if(closing||*connected||(error!=ERROR_PIPE_LISTENING&&error!=ERROR_BAD_PIPE)){SetLastError(error);return FALSE;}
  if(!reported){Trace("Await input connection pid=%lu error=%lu\r\n",GetCurrentProcessId(),error);reported=TRUE;}Sleep(5);
 }
}
static BOOL WriteAll(Context *c,HANDLE handle,const char *data,DWORD count,BOOL drain){BOOL reported=FALSE;
 while(count&&(drain||!InterlockedCompareExchange(&c->closing,0,0))){
  DWORD done=0;if(!WriteFile(handle,data,count,&done,NULL)){
   DWORD error=GetLastError();if(error!=ERROR_PIPE_LISTENING||InterlockedCompareExchange(&c->closing,0,0)){SetLastError(error);return FALSE;}
   if(!reported){Trace("Await output connection pid=%lu error=%lu\r\n",GetCurrentProcessId(),error);reported=TRUE;}Sleep(5);continue;
  }
  if(!done){SetLastError(ERROR_BROKEN_PIPE);return FALSE;}data+=done;count-=done;
 }
 if(count){SetLastError(ERROR_OPERATION_ABORTED);return FALSE;}return TRUE;
}
static DWORD WINAPI RunPump(void *parameter){Pump *p=(Pump*)parameter;Context *c=p->context;
 HANDLE from=p->input?c->hostIn:c->agentOut,to=p->input?c->agentIn:c->hostOut;char bytes[16384];DWORD count,error=0;ULONGLONG transferred=0;BOOL connected=FALSE,drain=!p->input;
 InterlockedIncrement(&livePumps);
 while(!InterlockedCompareExchange(&c->closing,0,0)||drain){
  if(!ReadChannel(c,from,bytes,sizeof(bytes),&count,&connected,drain)){error=GetLastError();break;}if(!count)break;
  if(!WriteAll(c,to,bytes,count,drain)){error=GetLastError();break;}transferred+=count;
 }
 // Propagate EOF to the agent (input) or host (output), without closing the
 // caller's original channel handles. Context lifetime is reference counted.
 HANDLE old=(HANDLE)InterlockedExchangePointer((PVOID volatile*)(p->input?&c->agentIn:&c->hostOut),NULL);
 if(old&&old!=INVALID_HANDLE_VALUE)CloseHandle(old);
 Trace("Pump end pid=%lu input=%d bytes=%llu error=%lu\r\n",GetCurrentProcessId(),p->input,transferred,error);
 InterlockedDecrement(&livePumps);Release(c);return 0;
}
static void Stop(Context *c){
 // Wait briefly for winpty-agent's auto-shutdown final console scrape to drain
 // when the child has already exited before tearing down the PTY.
 HANDLE child=(HANDLE)InterlockedCompareExchangePointer((PVOID volatile*)&c->childProcess,NULL,NULL);
 if(c->outputThread&&child&&WaitForSingleObject(child,0)==WAIT_OBJECT_0)
  WaitForSingleObject(c->outputThread,250);
 InterlockedExchange(&c->closing,1);
 EnterCriticalSection(&c->rpc);if(c->pty){wp.winpty_free(c->pty);c->pty=NULL;}LeaveCriticalSection(&c->rpc);
 // Reissue cancellation to cover the check-before-ReadFile race. Workers keep
 // their own references if a driver does not complete cancellation promptly.
 for(unsigned n=0;n<200;n++){
  BOOL finished=TRUE;
  if(c->inputThread&&WaitForSingleObject(c->inputThread,0)!=WAIT_OBJECT_0){CancelSynchronousIo(c->inputThread);finished=FALSE;}
  if(c->outputThread&&WaitForSingleObject(c->outputThread,0)!=WAIT_OBJECT_0){CancelSynchronousIo(c->outputThread);finished=FALSE;}
  if(finished)break;Sleep(5);
 }
}

API HRESULT WINAPI KexPtyCreate(COORD size,HANDLE input,HANDLE output,DWORD flags,PHANDLE result){
 if(!result)return E_INVALIDARG;*result=NULL;
 if(size.X<=0||size.Y<=0)return E_INVALIDARG;
 if(flags){Trace("Create pid=%lu rejected flags=%08lx\r\n",GetCurrentProcessId(),flags);return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);} // Cursor inheritance not implemented.
 if(!ValidateChannel(input,FILE_READ_DATA)||!ValidateChannel(output,FILE_WRITE_DATA)){Trace("Create pid=%lu bad-channel inType=%lu outType=%lu\r\n",GetCurrentProcessId(),GetFileType(input),GetFileType(output));return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);}
 if(!InitOnceExecuteOnce(&backendOnce,LoadBackend,NULL,NULL)){DWORD err=GetLastError();Trace("Create pid=%lu backend failed=%lu\r\n",GetCurrentProcessId(),err);return HRESULT_FROM_WIN32(err);}
 Context *c=(Context*)HeapAlloc(GetProcessHeap(),HEAP_ZERO_MEMORY,sizeof(Context));if(!c)return E_OUTOFMEMORY;
 c->refs=1;InitializeCriticalSection(&c->rpc);InterlockedIncrement(&liveContexts);
 DWORD error=ERROR_GEN_FAILURE;winpty_error_ptr_t e=NULL;winpty_config_t *cfg=NULL;
 if(!DuplicateHandle(GetCurrentProcess(),input,GetCurrentProcess(),&c->hostIn,0,FALSE,DUPLICATE_SAME_ACCESS)||
    !DuplicateHandle(GetCurrentProcess(),output,GetCurrentProcess(),&c->hostOut,0,FALSE,DUPLICATE_SAME_ACCESS)){error=GetLastError();goto fail;}
 cfg=wp.winpty_config_new(0,&e);if(!cfg){error=BackendError(e);goto fail;}
 wp.winpty_config_set_initial_size(cfg,size.X,size.Y);wp.winpty_config_set_agent_timeout(cfg,5000);
 c->pty=wp.winpty_open(cfg,&e);wp.winpty_config_free(cfg);cfg=NULL;
 if(!c->pty){error=BackendError(e);goto fail;}
 c->agentIn=CreateFileW(wp.winpty_conin_name(c->pty),GENERIC_WRITE,0,NULL,OPEN_EXISTING,0,NULL);
 if(c->agentIn==INVALID_HANDLE_VALUE){error=GetLastError();goto fail;}
 c->agentOut=CreateFileW(wp.winpty_conout_name(c->pty),GENERIC_READ,0,NULL,OPEN_EXISTING,0,NULL);
 if(c->agentOut==INVALID_HANDLE_VALUE){error=GetLastError();goto fail;}
 c->inputPump.context=c;c->inputPump.input=TRUE;c->outputPump.context=c;
 InterlockedIncrement(&c->refs);c->inputThread=CreateThread(NULL,0,RunPump,&c->inputPump,0,NULL);
 if(!c->inputThread){error=GetLastError();Release(c);goto fail;}
 InterlockedIncrement(&c->refs);c->outputThread=CreateThread(NULL,0,RunPump,&c->outputPump,0,NULL);
 if(!c->outputThread){error=GetLastError();Release(c);goto fail;}
 c->token=(HANDLE)(ULONG_PTR)(0x4b50000000000001ull+(ULONGLONG)InterlockedIncrement64(&nextToken)*4);
 AcquireSRWLockExclusive(&registryLock);c->next=contexts;contexts=c;ReleaseSRWLockExclusive(&registryLock);
 *result=c->token;Trace("Create pid=%lu token=%p size=%dx%d OK\r\n",GetCurrentProcessId(),c->token,size.X,size.Y);return S_OK;
fail:
 Trace("Create pid=%lu failed=%lu\r\n",GetCurrentProcessId(),error);if(cfg)wp.winpty_config_free(cfg);Stop(c);Release(c);return HRESULT_FROM_WIN32(error);
}
API HRESULT WINAPI KexPtyResize(HANDLE console,COORD size){if(size.X<=0||size.Y<=0)return E_INVALIDARG;
 Context *c=Acquire(console);if(!c)return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);
 winpty_error_ptr_t e=NULL;DWORD error=ERROR_INVALID_HANDLE;BOOL ok=FALSE;
 EnterCriticalSection(&c->rpc);if(!c->closing&&c->pty){ok=wp.winpty_set_size(c->pty,size.X,size.Y,&e);if(!ok)error=BackendError(e);}LeaveCriticalSection(&c->rpc);
 Trace("Resize token=%p size=%dx%d ok=%d error=%lu\r\n",console,size.X,size.Y,ok,ok?0:error);Release(c);return ok?S_OK:HRESULT_FROM_WIN32(error);
}
API void WINAPI KexPtyClose(HANDLE console){Context *found=NULL;AcquireSRWLockExclusive(&registryLock);
 for(Context **p=&contexts;*p;p=&(*p)->next)if((*p)->token==console){found=*p;*p=found->next;break;}
 ReleaseSRWLockExclusive(&registryLock);if(!found){if(console)SetLastError(ERROR_INVALID_HANDLE);return;}
 Trace("Close pid=%lu token=%p\r\n",GetCurrentProcessId(),console);Stop(found);Release(found);
 Trace("Cleanup contexts=%ld pumps=%ld lists=%ld\r\n",InterlockedCompareExchange(&liveContexts,0,0),InterlockedCompareExchange(&livePumps,0,0),InterlockedCompareExchange(&liveLists,0,0));
}

API BOOL WINAPI KexPtyTrackList(LPPROC_THREAD_ATTRIBUTE_LIST list,DWORD capacity){
 if(!list||!capacity||capacity>MAX_ATTRIBUTES){SetLastError(ERROR_NOT_SUPPORTED);return FALSE;}
 BOOL ok=FALSE;AcquireSRWLockExclusive(&registryLock);
 for(unsigned i=0;i<MAX_LISTS;i++)if(lists[i].list==list){ZeroMemory(&lists[i],sizeof(lists[i]));lists[i].list=list;lists[i].capacity=capacity;ok=TRUE;break;}
 if(!ok)for(unsigned i=0;i<MAX_LISTS;i++)if(!lists[i].list){lists[i].list=list;lists[i].capacity=capacity;InterlockedIncrement(&liveLists);ok=TRUE;break;}
 // Callers that free lists without DeleteProcThreadAttributeList or HeapFree
 // (e.g. Go's LocalFree) would otherwise exhaust the table. Recycle a slot.
 if(!ok){unsigned i=nextEvict++%MAX_LISTS;ZeroMemory(&lists[i],sizeof(lists[i]));lists[i].list=list;lists[i].capacity=capacity;ok=TRUE;}
 ReleaseSRWLockExclusive(&registryLock);return ok;
}
API void WINAPI KexPtyDeleteList(LPPROC_THREAD_ATTRIBUTE_LIST list){AcquireSRWLockExclusive(&registryLock);
 for(unsigned i=0;i<MAX_LISTS;i++)if(lists[i].list==list){ZeroMemory(&lists[i],sizeof(lists[i]));InterlockedDecrement(&liveLists);break;}ReleaseSRWLockExclusive(&registryLock);
}
API BOOL WINAPI KexPtyHeapFree(HANDLE heap,DWORD flags,PVOID memory,PBOOL handled){
 *handled=FALSE;if(!memory||!InterlockedCompareExchange(&liveLists,0,0))return FALSE;
 AttributeList saved={};AcquireSRWLockExclusive(&registryLock);
 for(unsigned i=0;i<MAX_LISTS;i++)if(lists[i].list==memory){
  // Some existing Rust consumers release the opaque list's Vec allocation
  // without DeleteProcThreadAttributeList. Follow the actual HeapFree lifetime
  // so our bookkeeping does not retain freed addresses or exhaust the table.
  // Detach BEFORE calling the allocator. Application Verifier / loader hooks
  // may call HeapFree while holding their own locks: never call an external
  // allocator under registryLock, or those locks can form an inversion.
  *handled=TRUE;saved=lists[i];ZeroMemory(&lists[i],sizeof(lists[i]));InterlockedDecrement(&liveLists);break;
 }
 ReleaseSRWLockExclusive(&registryLock);if(!*handled)return FALSE;
 BOOL result=HeapFree(heap,flags,memory);DWORD error=GetLastError();
 if(!result){AcquireSRWLockExclusive(&registryLock);BOOL exists=FALSE;
  for(unsigned i=0;i<MAX_LISTS;i++)if(lists[i].list==memory){exists=TRUE;break;}
  if(!exists)for(unsigned i=0;i<MAX_LISTS;i++)if(!lists[i].list){lists[i]=saved;InterlockedIncrement(&liveLists);break;}
  ReleaseSRWLockExclusive(&registryLock);
 }
 SetLastError(error);return result;
}
API void WINAPI KexPtyRecordAttribute(LPPROC_THREAD_ATTRIBUTE_LIST list,DWORD_PTR attr){AcquireSRWLockExclusive(&registryLock);
 for(unsigned i=0;i<MAX_LISTS;i++)if(lists[i].list==list){AttributeList &a=lists[i];BOOL seen=FALSE;for(DWORD j=0;j<a.count;j++)if(a.nativeAttributes[j]==attr)seen=TRUE;
  if(!seen&&a.count<MAX_ATTRIBUTES)a.nativeAttributes[a.count++]=attr;break;}ReleaseSRWLockExclusive(&registryLock);
}
API BOOL WINAPI KexPtyUpdateAttribute(LPPROC_THREAD_ATTRIBUTE_LIST list,DWORD flags,DWORD_PTR attr,PVOID value,SIZE_T bytes,PVOID previous,PSIZE_T returned){
 if(attr!=PTY_ATTRIBUTE||!list||flags||previous||returned||!value||bytes!=sizeof(HANDLE)){SetLastError(ERROR_INVALID_PARAMETER);return FALSE;}
 Context *c=Acquire((HANDLE)value);if(!c){SetLastError(ERROR_INVALID_HANDLE);return FALSE;}
 BOOL ok=FALSE;DWORD error=ERROR_INVALID_PARAMETER;AcquireSRWLockExclusive(&registryLock);
 for(unsigned i=0;i<MAX_LISTS;i++)if(lists[i].list==list){AttributeList &a=lists[i];
  if(a.console){error=ERROR_OBJECT_NAME_EXISTS;break;}if(a.count>=a.capacity){error=ERROR_INSUFFICIENT_BUFFER;break;}
  a.console=c->token;ok=TRUE;break;}
 ReleaseSRWLockExclusive(&registryLock);Release(c);
 Trace("Update pid=%lu token=%p ok=%d\r\n",GetCurrentProcessId(),value,ok);
 if(!ok)SetLastError(error);return ok;
}
static HANDLE ConsoleFor(LPSTARTUPINFOW si,DWORD flags,DWORD *nativeCount,DWORD_PTR *nativeAttrs=NULL){HANDLE console=NULL;*nativeCount=0;
 if(!(flags&EXTENDED_STARTUPINFO_PRESENT)||!si||si->cb<sizeof(STARTUPINFOEXW))return NULL;
 LPPROC_THREAD_ATTRIBUTE_LIST list=((STARTUPINFOEXW*)si)->lpAttributeList;AcquireSRWLockShared(&registryLock);
 for(unsigned i=0;i<MAX_LISTS;i++)if(lists[i].list==list&&list){console=lists[i].console;*nativeCount=lists[i].count;
  if(nativeAttrs)for(DWORD j=0;j<lists[i].count&&j<MAX_ATTRIBUTES;j++)nativeAttrs[j]=lists[i].nativeAttributes[j];break;}
 ReleaseSRWLockShared(&registryLock);return console;
}
API BOOL WINAPI KexPtyHasAttribute(LPSTARTUPINFOW si,DWORD flags){DWORD count;return ConsoleFor(si,flags,&count)!=NULL;}
static BOOL IsSecurityNativeAttribute(DWORD_PTR attr){
 switch(attr){
 case 0x20007: // PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY
 case 0x20009: // PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES
 case 0x2000B: // PROC_THREAD_ATTRIBUTE_PROTECTION_LEVEL
 case 0x2000E: // PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY
 case 0x2000F: // PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY
 case 0x20010: // PROC_THREAD_ATTRIBUTE_WIN32K_FILTER
 case 0x20018: // PROC_THREAD_ATTRIBUTE_MITIGATION_AUDIT_POLICY
  return TRUE;
 default:
  return FALSE;
 }
}
static BOOL IsConsoleOrNullStdHandle(HANDLE handle){
 if(!handle||handle==INVALID_HANDLE_VALUE)return TRUE;
 return GetFileType(handle)==FILE_TYPE_CHAR;
}
API BOOL WINAPI KexPtyCreateProcessW(LPCWSTR app,LPWSTR cmd,LPSECURITY_ATTRIBUTES pa,LPSECURITY_ATTRIBUTES ta,BOOL inherit,DWORD flags,LPVOID environment,LPCWSTR cwd,LPSTARTUPINFOW si,LPPROCESS_INFORMATION pi,PBOOL handled){
 DWORD nativeCount=0;DWORD_PTR nativeAttrs[MAX_ATTRIBUTES]={};
 HANDLE token=ConsoleFor(si,flags,&nativeCount,nativeAttrs);
 *handled=token!=NULL;if(!token)return FALSE;
 if(!pi){SetLastError(ERROR_INVALID_PARAMETER);return FALSE;}ZeroMemory(pi,sizeof(*pi));
 const DWORD allowedFlags=EXTENDED_STARTUPINFO_PRESENT|CREATE_UNICODE_ENVIRONMENT|CREATE_SUSPENDED|CREATE_NO_WINDOW|CREATE_NEW_PROCESS_GROUP|
  CREATE_NEW_CONSOLE|DETACHED_PROCESS|CREATE_BREAKAWAY_FROM_JOB|CREATE_DEFAULT_ERROR_MODE|CREATE_PRESERVE_CODE_AUTHZ_LEVEL|
  CREATE_SEPARATE_WOW_VDM|CREATE_SHARED_WOW_VDM|NORMAL_PRIORITY_CLASS|IDLE_PRIORITY_CLASS|HIGH_PRIORITY_CLASS|
  BELOW_NORMAL_PRIORITY_CLASS|ABOVE_NORMAL_PRIORITY_CLASS;
 const DWORD allowedSiFlags=STARTF_USESTDHANDLES|STARTF_USESHOWWINDOW|STARTF_FORCEONFEEDBACK|STARTF_FORCEOFFFEEDBACK|
  STARTF_USEPOSITION|STARTF_USESIZE|STARTF_USECOUNTCHARS|STARTF_USEFILLATTRIBUTE;
 BOOL hasSecurityAttr=FALSE;
 for(DWORD j=0;j<nativeCount&&j<MAX_ATTRIBUTES;j++)if(IsSecurityNativeAttribute(nativeAttrs[j])){hasSecurityAttr=TRUE;break;}
 BOOL badStdHandles=(si->dwFlags&STARTF_USESTDHANDLES)&&(!IsConsoleOrNullStdHandle(si->hStdInput)||!IsConsoleOrNullStdHandle(si->hStdOutput)||!IsConsoleOrNullStdHandle(si->hStdError));
 // WinPTY's agent cannot preserve security/mitigation attributes, custom ACLs, or non-console stdio redirections.
 if(hasSecurityAttr||pa||ta||(flags&~allowedFlags)||
    (environment&&!(flags&CREATE_UNICODE_ENVIRONMENT))||si->lpReserved||si->cbReserved2||si->lpReserved2||
    (si->dwFlags&~allowedSiFlags)||badStdHandles){
  char attrBuf[128]="";size_t pos=0;
  for(DWORD j=0;j<nativeCount&&j<MAX_ATTRIBUTES&&pos+12<sizeof(attrBuf);j++){
   int n=_snprintf_s(attrBuf+pos,sizeof(attrBuf)-pos,_TRUNCATE,"%s%Ix",j?",":"",(SIZE_T)nativeAttrs[j]);
   if(n>0)pos+=(size_t)n;
  }
  Trace("Spawn rejected flags=%08lx attrs=%lu[%s] pa=%p ta=%p inherit=%d siFlags=%08lx show=%u in=%p out=%p err=%p\r\n",
   flags,nativeCount,attrBuf,pa,ta,inherit,si->dwFlags,(unsigned)si->wShowWindow,si->hStdInput,si->hStdOutput,si->hStdError);
  SetLastError(ERROR_NOT_SUPPORTED);return FALSE;
 }
 Context *c=Acquire(token);if(!c)return FALSE;BOOL ok=FALSE;DWORD error=ERROR_INVALID_HANDLE,createError=0;
 LPWCH inherited=NULL;LPWSTR current=NULL;winpty_spawn_config_t *cfg=NULL;winpty_error_ptr_t e=NULL;
 if(!environment){inherited=GetEnvironmentStringsW();if(!inherited){error=GetLastError();goto done;}environment=inherited;}
 if(!cwd){DWORD n=GetCurrentDirectoryW(0,NULL);current=(LPWSTR)HeapAlloc(GetProcessHeap(),0,n*sizeof(WCHAR));if(!current){error=ERROR_NOT_ENOUGH_MEMORY;goto done;}
  if(!GetCurrentDirectoryW(n,current)){error=GetLastError();goto done;}cwd=current;}
 EnterCriticalSection(&c->rpc);
 if(c->closing||!c->pty){error=ERROR_INVALID_HANDLE;goto unlock;}
 if(c->spawned){error=ERROR_ALREADY_EXISTS;goto unlock;}
 cfg=wp.winpty_spawn_config_new(WINPTY_SPAWN_FLAG_AUTO_SHUTDOWN,app,cmd,cwd,(LPCWSTR)environment,&e);
 if(!cfg){error=BackendError(e);goto unlock;}
 c->spawned=TRUE;
 ok=wp.winpty_spawn(c->pty,cfg,&pi->hProcess,&pi->hThread,&createError,&e);
 if(!ok){error=BackendError(e,createError?createError:ERROR_GEN_FAILURE);}
 else if((flags&CREATE_SUSPENDED)&&SuspendThread(pi->hThread)==(DWORD)-1){
  error=GetLastError();TerminateProcess(pi->hProcess,1);CloseHandle(pi->hThread);CloseHandle(pi->hProcess);
  ZeroMemory(pi,sizeof(*pi));ok=FALSE;
 }else{
  pi->dwProcessId=GetProcessId(pi->hProcess);pi->dwThreadId=GetThreadId(pi->hThread);
  HANDLE childDup=NULL;
  if(DuplicateHandle(GetCurrentProcess(),pi->hProcess,GetCurrentProcess(),&childDup,SYNCHRONIZE,FALSE,0))
   InterlockedExchangePointer((PVOID volatile*)&c->childProcess,childDup);
 }
 wp.winpty_spawn_config_free(cfg);
unlock:LeaveCriticalSection(&c->rpc);
done:Trace("Spawn pid=%lu child=%lu ok=%d error=%lu flags=%08lx\r\n",GetCurrentProcessId(),pi->dwProcessId,ok,ok?0:error,flags);if(inherited)FreeEnvironmentStringsW(inherited);if(current)HeapFree(GetProcessHeap(),0,current);Release(c);if(!ok)SetLastError(error);return ok;
}
API void WINAPI KexPtyQueryDiagnostics(PULONG allocated,PULONG pumps,PULONG trackedLists){
 if(allocated)*allocated=InterlockedCompareExchange(&liveContexts,0,0);
 if(pumps)*pumps=InterlockedCompareExchange(&livePumps,0,0);
 if(trackedLists)*trackedLists=InterlockedCompareExchange(&liveLists,0,0);
}
