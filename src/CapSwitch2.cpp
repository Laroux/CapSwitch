// CapSwitch | Windows x86 | build.cmd with Zig 0.13.0
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include "version.h"
#include <shellapi.h>
#include <shlobj.h>
#include <wtsapi32.h>
#include <stdio.h>
#include <wchar.h>

// Objects are per-session. Test builds cannot control the production processes.
#ifdef CAPS_TEST
#define NAME(x) L"Local\\CapSwitchChecks." L##x
static const DWORD heartbeatMs=200, timeoutMs=3400, refreshMs=1300;
#else
#define NAME(x) L"Local\\CapSwitch2." L##x
static const DWORD heartbeatMs=2000, timeoutMs=12000, refreshMs=60000;
#endif
static const DWORD pathCap=32768;
static wchar_t exe[pathCap];
static const char *role="Control";
static DWORD sessionId;

struct Handle {
    HANDLE h;
    explicit Handle(HANDLE value):h(value){}
    Handle(const Handle&)=delete;
    ~Handle(){if(h && h!=INVALID_HANDLE_VALUE) CloseHandle(h);}
    operator HANDLE() const {return h;}
};
static bool locked(HANDLE h,DWORD ms){
    DWORD w=WaitForSingleObject(h,ms);
    return w==WAIT_OBJECT_0 || w==WAIT_ABANDONED;
}

struct MutexGuard {
    Handle mutex;
    bool held;
    MutexGuard(const wchar_t *name,DWORD ms):mutex(CreateMutex(nullptr,FALSE,name)),
        held(mutex && locked(mutex,ms)){}
    void release(){if(held){ReleaseMutex(mutex);held=false;}}
    ~MutexGuard(){release();}
};

// The hook thread never calls this function. Bound growth even when a reader
// prevents renaming the file, and try rotation again on the next entry.
static bool appendLog(const char *event,DWORD code){
    static wchar_t file[pathCap],backup[pathCap];
    wchar_t *base=file+8;
    DWORD n=GetEnvironmentVariable(L"LOCALAPPDATA",base,pathCap-8);
    if(!n || n>=pathCap-50) return false;
    if(base[0]==L'\\' && base[1]==L'\\' && base[2]!=L'?'){
        memcpy(file,L"\\\\?\\UNC\\",8*sizeof(wchar_t));
        memmove(base,base+2,(n-1)*sizeof(wchar_t));
        base=file;
    }else if(n>=3 && base[1]==L':' && base[2]==L'\\'){
        base-=4;
        memcpy(base,L"\\\\?\\",4*sizeof(wchar_t));
    }
    wcscat(base,L"\\CapSwitch2");
    if(!CreateDirectory(base,nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS) return false;
    wcscat(base,L"\\events.log");
    wcscpy(backup,base);
    wcscat(backup,L".1");
    MutexGuard lock(NAME("Log"),300);
    if(!lock.held) return false;
    SYSTEMTIME t; GetSystemTime(&t);
    char line[256];
    int len=snprintf(line,sizeof line,
        "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ [session=%lu pid=%lu %s] %s code=%lu\r\n",
        t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,t.wMilliseconds,
        sessionId,GetCurrentProcessId(),role,event,code);
    if(len<=0 || len>=(int)sizeof line) return false;
    WIN32_FILE_ATTRIBUTE_DATA info={};
    if(GetFileAttributesEx(base,GetFileExInfoStandard,&info) &&
       (info.nFileSizeHigh || info.nFileSizeLow>1048576u-(DWORD)len)){
        if(!MoveFileEx(base,backup,MOVEFILE_REPLACE_EXISTING)){
            OutputDebugString(L"CapSwitch2: log rotation deferred");
            if(info.nFileSizeHigh || info.nFileSizeLow>2097152u-(DWORD)len) return false;
        }
    }
    Handle f(CreateFile(base,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                        nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr));
    DWORD written=0;
    return f.h!=INVALID_HANDLE_VALUE && WriteFile(f,line,len,&written,nullptr) && written==(DWORD)len;
}
static void logEvent(const char *event,DWORD code){
    if(!appendLog(event,code)) OutputDebugString(L"CapSwitch2: log write failed");
}

enum Action { Pass, Block, Language, Toggle };
struct State {
    bool caps=false,left=false,right=false;
    DWORD lastDown=0;
    Action key(DWORD vk,bool down,DWORD time=0){
        if(vk==VK_CAPITAL){
            // A suppressed key need not appear down in GetAsyncKeyState.
            // Recover a missed release after a gap longer than normal typematic repeats.
            bool first=down && (!caps || time-lastDown>2000);
            caps=down;
            if(down) lastDown=time;
            return first? Language:Block;
        }
        if(vk!=VK_LSHIFT && vk!=VK_RSHIFT) return Pass;
        bool both=left && right;
        (vk==VK_LSHIFT?left:right)=down;
        return !both && left && right ? Toggle:Pass;
    }
};
// Only the hook thread touches keys and hook. Other threads use messages.
static State keys;
static HHOOK hook;
static DWORD workerId;
static const UINT actionMsg=WM_APP+10, checkMsg=WM_APP+11, ackMsg=WM_APP+12,
                  errorMsg=WM_APP+13, resetMsg=WM_APP+14;
static volatile LONG queueError;
static bool sendWorker(UINT message,WPARAM wp,LPARAM lp){
    if(PostThreadMessage(workerId,message,wp,lp)) return true;
    InterlockedExchange(&queueError,(LONG)GetLastError());
    return false;
}
static bool requestLanguage(HWND window){
    if(!window){SetLastError(ERROR_INVALID_WINDOW_HANDLE);return false;}
    return PostMessage(window,WM_INPUTLANGCHANGEREQUEST,INPUTLANGCHANGE_FORWARD,(LPARAM)HKL_NEXT)!=0;
}

static Action classify(State &state,const KBDLLHOOKSTRUCT &k){
    if(k.flags & LLKHF_INJECTED) return Pass;
    return state.key(k.vkCode,!(k.flags & LLKHF_UP),k.time);
}
static LRESULT CALLBACK keyboard(int code,WPARAM msg,LPARAM data){
#ifndef CAPS_TEST
    if(code==HC_ACTION){
        Action a=classify(keys,*reinterpret_cast<const KBDLLHOOKSTRUCT*>(data));
        if(a==Language || a==Toggle){
            HWND target=a==Language?GetForegroundWindow():nullptr;
            sendWorker(actionMsg,a,(LPARAM)target);
        }
        if(a==Language || a==Block) return 1;
    }
#endif
    return CallNextHookEx(nullptr,code,msg,data);
}

static void perform(WPARAM action,HWND target){
    if(action==Language){
        GUITHREADINFO info={}; info.cbSize=sizeof info;
        DWORD tid=target?GetWindowThreadProcessId(target,nullptr):0;
        if(tid && GetGUIThreadInfo(tid,&info) && info.hwndActive==target && info.hwndFocus)
            target=info.hwndFocus;
        if(!requestLanguage(target)) logEvent("layout request failed",GetLastError());
    }else if(action==Toggle){
        INPUT pair[2]={};
        pair[0].type=pair[1].type=INPUT_KEYBOARD;
        pair[0].ki.wVk=pair[1].ki.wVk=VK_CAPITAL;
        pair[1].ki.dwFlags=KEYEVENTF_KEYUP;
        SetLastError(0);
        UINT count=SendInput(2,pair,sizeof(INPUT));
        if(count!=2){
            DWORD error=GetLastError();
            if(count==1 && SendInput(1,pair+1,sizeof(INPUT))!=1)
                logEvent("key release failed",GetLastError());
            logEvent("toggle failed",error);
        }
    }
}

static bool renewHook(){
    // Swap without pumping messages. Never reset a held Shift on a normal refresh.
    HHOOK next=SetWindowsHookEx(WH_KEYBOARD_LL,keyboard,GetModuleHandle(nullptr),0);
    if(!next){sendWorker(errorMsg,1,GetLastError());return false;}
    HHOOK old=hook; hook=next;
    if(old && !UnhookWindowsHookEx(old)){
        DWORD err=GetLastError();
        if(err!=ERROR_INVALID_HOOK_HANDLE && err!=ERROR_INVALID_HANDLE){
            sendWorker(errorMsg,2,err);
            return false;
        }
        keys=State{};
        sendWorker(errorMsg,3,err);
    }
    return true;
}

#ifdef CAPS_TEST
// Fault controls are compiled out of the release binary.
static bool fault(const wchar_t *marker){
    return DeleteFile(marker)!=0;
}
#endif

struct HookContext {
    HANDLE done,started;
};
static DWORD WINAPI hookLoop(void *data){
    auto &ctx=*static_cast<HookContext*>(data);
    MSG m;
    PeekMessage(&m,nullptr,0,0,PM_NOREMOVE);
    DWORD rc=0;
    if(!renewHook()) rc=5;
    else if(!SetEvent(ctx.started)) rc=6;
    ULONGLONG refresh=GetTickCount64()+refreshMs;
    while(!rc){
        DWORD w=MsgWaitForMultipleObjectsEx(1,&ctx.done,heartbeatMs,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(w==WAIT_OBJECT_0) break;
        if(w==WAIT_FAILED){rc=6;break;}
#ifdef CAPS_TEST
        if(fault(L"stall-hook.once")) Sleep(INFINITE);
        if(fault(L"remove-hook.once") && !UnhookWindowsHookEx(hook)){rc=5;break;}
#endif
        bool reset=false,pulse=false,probe=false;
        for(int i=0;i<64 && PeekMessage(&m,nullptr,0,0,PM_REMOVE);++i){
            if(m.message==WM_QUIT){rc=6;break;}
            if(m.hwnd){DispatchMessage(&m);continue;}
            if(m.message==resetMsg) reset=true;
            if(m.message==checkMsg){pulse=true;probe|=m.wParam!=0;}
        }
        if(rc) break;
        if(reset) keys=State{};
        if(reset || probe || GetTickCount64()>=refresh){
            if(!renewHook()){rc=5;break;}
            refresh=GetTickCount64()+refreshMs;
        }
        if(pulse && !sendWorker(ackMsg,probe,0)) rc=6;
    }
    if(hook && !UnhookWindowsHookEx(hook)) sendWorker(errorMsg,2,GetLastError());
    return rc;
}

static bool resumed;
static void CALLBACK desktopChanged(HWINEVENTHOOK,DWORD,HWND,LONG,LONG,DWORD,DWORD){
    // Out-of-context notifications run on the registering message-loop thread.
    resumed=true;
}
static LRESULT CALLBACK sessionProc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_WTSSESSION_CHANGE || (msg==WM_POWERBROADCAST &&
       (wp==PBT_APMRESUMEAUTOMATIC || wp==PBT_APMRESUMESUSPEND))) resumed=true;
    return DefWindowProc(w,msg,wp,lp);
}

struct SessionWindow {
    HWND window=nullptr;
    HWINEVENTHOOK desktop=nullptr;
    bool registered=false;
    ~SessionWindow(){
        if(desktop && !UnhookWinEvent(desktop)) logEvent("desktop cleanup failed",GetLastError());
        if(registered && !WTSUnRegisterSessionNotification(window)) logEvent("session cleanup failed",GetLastError());
        if(window && !DestroyWindow(window)) logEvent("window cleanup failed",GetLastError());
    }
};

static void reportHook(WPARAM type,DWORD error){
    logEvent(type==1?"hook failed":type==2?"unhook failed":"missing hook replaced",error);
}

static int worker(){
    role="Worker";
    Handle stop(OpenEvent(SYNCHRONIZE,FALSE,NAME("Stop")));
    Handle beat(OpenEvent(EVENT_MODIFY_STATE,FALSE,NAME("Beat")));
    Handle ping(OpenEvent(SYNCHRONIZE,FALSE,NAME("Ping")));
    Handle pong(OpenEvent(EVENT_MODIFY_STATE,FALSE,NAME("Pong")));
    if(!stop || !beat || !ping || !pong) return 3;
    Handle lock(CreateMutex(nullptr,FALSE,NAME("Keyboard")));
    if(!lock || GetLastError()==ERROR_ALREADY_EXISTS) return 4;
    WNDCLASS wc={}; wc.lpfnWndProc=sessionProc; wc.hInstance=GetModuleHandle(nullptr);
    wc.lpszClassName=L"CapSwitch2.Session";
    if(!RegisterClass(&wc)) return 6;
    SessionWindow session;
    session.window=CreateWindow(wc.lpszClassName,L"",WS_POPUP,0,0,0,0,nullptr,nullptr,wc.hInstance,nullptr);
    if(!session.window) return 6;
    session.registered=WTSRegisterSessionNotification(session.window,NOTIFY_FOR_THIS_SESSION)!=0;
    if(!session.registered) logEvent("session notifications unavailable",GetLastError());
    session.desktop=SetWinEventHook(EVENT_SYSTEM_DESKTOPSWITCH,EVENT_SYSTEM_DESKTOPSWITCH,
                                    nullptr,desktopChanged,0,0,WINEVENT_OUTOFCONTEXT);
    if(!session.desktop) logEvent("desktop notifications unavailable",GetLastError());
    workerId=GetCurrentThreadId();
    MSG m;
    PeekMessage(&m,nullptr,0,0,PM_NOREMOVE);
    Handle done(CreateEvent(nullptr,TRUE,FALSE,nullptr)),started(CreateEvent(nullptr,TRUE,FALSE,nullptr));
    if(!done || !started) return 8;
    HookContext ctx={done,started};
    DWORD hookId=0;
    Handle thread(CreateThread(nullptr,0,hookLoop,&ctx,0,&hookId));
    if(!thread) return 6;
    HANDLE init[]={thread,started};
    DWORD startup=WaitForMultipleObjects(2,init,FALSE,timeoutMs);
    int rc=startup==WAIT_OBJECT_0+1?0:5;
    if(!rc) logEvent("keyboard ready",0);
    ULONGLONG pulse=0;
    HANDLE waits[]={stop,thread,ping};
    while(!rc){
        ULONGLONG now=GetTickCount64();
        DWORD wait=resumed || now>=pulse ? 0 : (DWORD)(pulse-now);
        DWORD w=MsgWaitForMultipleObjectsEx(3,waits,wait,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(w==WAIT_OBJECT_0) break;
        if(w==WAIT_OBJECT_0+1 || w==WAIT_FAILED){rc=6;break;}
#ifdef CAPS_TEST
        if(fault(L"stall-worker.once")) Sleep(INFINITE);
#endif
        for(int i=0;i<64 && PeekMessage(&m,nullptr,0,0,PM_REMOVE);++i){
            if(m.message==WM_QUIT){rc=6;break;}
            if(!m.hwnd && m.message==actionMsg) perform(m.wParam,(HWND)m.lParam);
            else if(!m.hwnd && m.message==errorMsg) reportHook(m.wParam,(DWORD)m.lParam);
            else if(!m.hwnd && m.message==ackMsg){
                // Only a completed round trip is a heartbeat.
                if(!SetEvent(beat) || (m.wParam && !SetEvent(pong))){rc=6;break;}
            }else DispatchMessage(&m);
        }
        LONG err=InterlockedExchange(&queueError,0);
        if(err) logEvent("queue failed",(DWORD)err);
        if(resumed){
            resumed=false;
            if(!PostThreadMessage(hookId,resetMsg,0,0)){rc=6;break;}
        }
        now=GetTickCount64();
        bool check=w==WAIT_OBJECT_0+2;
        if(check || now>=pulse){
            if(!PostThreadMessage(hookId,checkMsg,check,0)){rc=6;break;}
            pulse=now+heartbeatMs;
        }
    }
    // Never let the hook thread outlive its stack-owned context.
    if(!SetEvent(done) || WaitForSingleObject(thread,1500)!=WAIT_OBJECT_0) ExitProcess(16);
    DWORD result=0;
    if(!GetExitCodeThread(thread,&result)) rc=6;
    else if(result) rc=(int)result;
    while(PeekMessage(&m,nullptr,errorMsg,errorMsg,PM_REMOVE)) reportHook(m.wParam,(DWORD)m.lParam);
    return rc;
}

// The supervisor alone owns the job. Windows terminates its members on last close.
static DWORD runWorker(HANDLE stop,HANDLE beat){
    Handle job(CreateJobObject(nullptr,nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits={};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(!job || !SetInformationJobObject(job,JobObjectExtendedLimitInformation,&limits,sizeof limits)){
        logEvent("job failed",GetLastError());return 15;
    }
    if(!ResetEvent(beat)) return 8;
    STARTUPINFO si={}; si.cb=sizeof si;
    PROCESS_INFORMATION pi={};
    wchar_t cmd[]=L"CapSwitch2.exe /worker";
    if(!CreateProcess(exe,cmd,nullptr,nullptr,FALSE,CREATE_SUSPENDED,nullptr,nullptr,&si,&pi)){
        logEvent("launch failed",GetLastError());return 15;
    }
    Handle child(pi.hProcess),thread(pi.hThread);
    if(!AssignProcessToJobObject(job,child) || ResumeThread(thread)==(DWORD)-1){
        logEvent("worker setup failed",GetLastError());
        if(!TerminateProcess(child,15)) logEvent("terminate failed",GetLastError());
        return 15;
    }
    HANDLE waits[]={stop,child,beat};
    for(;;){
        DWORD w=WaitForMultipleObjects(3,waits,FALSE,timeoutMs);
        if(w==WAIT_OBJECT_0+2) continue;
        if(w==WAIT_OBJECT_0+1){
            DWORD rc=0;
            if(!GetExitCodeProcess(child,&rc)){logEvent("exit query failed",GetLastError());return 6;}
            return rc;
        }
        if(w==WAIT_OBJECT_0 && WaitForSingleObject(child,2000)==WAIT_OBJECT_0) return 0;
        if(w==WAIT_FAILED) logEvent("watchdog wait failed",GetLastError());
        else logEvent("worker timeout",16);
        if(!TerminateJobObject(job,16)) logEvent("job termination failed",GetLastError());
        if(WaitForSingleObject(child,2000)!=WAIT_OBJECT_0) logEvent("shutdown timeout",16);
        return 16;
    }
}

static int supervise(){
    role="Supervisor";
    // Serialize Stop publication/reset with /stop, including orphan cleanup.
    MutexGuard gate(NAME("StartupGate"),8000);
    if(!gate.held) return 9;
    Handle lock(CreateMutex(nullptr,FALSE,NAME("Supervisor")));
    if(!lock) return 7;
    if(GetLastError()==ERROR_ALREADY_EXISTS) return 0;
    Handle stop(CreateEvent(nullptr,TRUE,FALSE,NAME("Stop")));
    Handle beat(CreateEvent(nullptr,FALSE,FALSE,NAME("Beat")));
    Handle ping(CreateEvent(nullptr,FALSE,FALSE,NAME("Ping")));
    Handle pong(CreateEvent(nullptr,FALSE,FALSE,NAME("Pong")));
    if(!stop || !beat || !ping || !pong) return 8;
    // Allow a pre-2.0.1 orphan or a worker still exiting its job to finish.
    for(int i=0;;++i){
        Handle old(OpenMutex(SYNCHRONIZE,FALSE,NAME("Keyboard")));
        if(!old){if(GetLastError()!=ERROR_FILE_NOT_FOUND) return 4;break;}
        if(i==40 || !SetEvent(stop)) return 4;
        Sleep(50);
    }
#ifdef CAPS_TEST
    if(fault(L"slow-start.once")) Sleep(350);
#endif
    if(!ResetEvent(stop)) return 8;
    gate.release();
    logEvent("started",0);
    DWORD delay=1000;
    for(;;){
        if(WaitForSingleObject(stop,0)==WAIT_OBJECT_0) break;
        ULONGLONG start=GetTickCount64();
        DWORD rc=runWorker(stop,beat);
        if(WaitForSingleObject(stop,0)==WAIT_OBJECT_0) break;
        logEvent("worker exited, retrying",rc);
        if(GetTickCount64()-start>60000) delay=1000;
        DWORD w=WaitForSingleObject(stop,delay);
        if(w==WAIT_OBJECT_0) break;
        if(w!=WAIT_TIMEOUT) return 6;
        delay=delay>=16000?30000:delay*2;
    }
    logEvent("stopped",0);
    return 0;
}

static int status(){
    Handle guard(CreateMutex(nullptr,FALSE,NAME("Check")));
    if(!guard || !locked(guard,3000)) return 9;
    Handle ping(OpenEvent(EVENT_MODIFY_STATE,FALSE,NAME("Ping")));
    Handle pong(OpenEvent(EVENT_MODIFY_STATE|SYNCHRONIZE,FALSE,NAME("Pong")));
    int result=1;
    if(ping && pong){
        if(!ResetEvent(pong) || !SetEvent(ping)) result=9;
        else {
            DWORD w=WaitForSingleObject(pong,2500);
            result=w==WAIT_OBJECT_0?0:(w==WAIT_TIMEOUT?1:9);
        }
    }
    ReleaseMutex(guard);
    return result;
}

static int stopApp(){
    MutexGuard gate(NAME("StartupGate"),8000);
    if(!gate.held) return 9;
    {
        Handle stop(OpenEvent(EVENT_MODIFY_STATE,FALSE,NAME("Stop")));
        if(!stop) return GetLastError()==ERROR_FILE_NOT_FOUND?2:9;
        if(!SetEvent(stop)) return 9;
    }
    for(int i=0;i<120;++i){
        Sleep(50);
        Handle a(OpenMutex(SYNCHRONIZE,FALSE,NAME("Supervisor")));
        if(!a && GetLastError()!=ERROR_FILE_NOT_FOUND) return 9;
        Handle b(OpenMutex(SYNCHRONIZE,FALSE,NAME("Keyboard")));
        if(!b && GetLastError()!=ERROR_FILE_NOT_FOUND) return 9;
        if(!a && !b) return 0;
    }
    return 9;
}

static bool sameFile(const wchar_t *a,const wchar_t *b){
    const DWORD share=FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE;
    Handle x(CreateFile(a,0,share,nullptr,OPEN_EXISTING,0,nullptr));
    Handle y(CreateFile(b,0,share,nullptr,OPEN_EXISTING,0,nullptr));
    BY_HANDLE_FILE_INFORMATION i={},j={};
    return GetFileInformationByHandle(x,&i) && GetFileInformationByHandle(y,&j) &&
        i.dwVolumeSerialNumber==j.dwVolumeSerialNumber && i.nFileIndexHigh==j.nFileIndexHigh &&
        i.nFileIndexLow==j.nFileIndexLow;
}

// Never overwrite an unrelated shortcut. Validate what the Shell actually saved.
static int shortcut(bool add){
    static wchar_t path[pathCap],target[pathCap];
#ifdef CAPS_TEST
    DWORD n=GetEnvironmentVariable(L"CAPS_TEST_DIR",path,pathCap);
    if(!n || n>=pathCap-32) return 17;
    wcscat(path,L"\\CapSwitchChecks.lnk");
#else
    PWSTR folder=nullptr;
    HRESULT hr=SHGetKnownFolderPath(FOLDERID_Startup,0,nullptr,&folder);
    if(FAILED(hr) || !folder || wcslen(folder)>=pathCap-32){CoTaskMemFree(folder);return 17;}
    wcscpy(path,folder);
    CoTaskMemFree(folder);
    wcscat(path,L"\\CapSwitch2.lnk");
#endif
    IShellLinkW *link=nullptr;
    IPersistFile *file=nullptr;
    int result=17;
    if(SUCCEEDED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,
        IID_IShellLinkW,(void**)&link))){
        if(SUCCEEDED(link->QueryInterface(IID_IPersistFile,(void**)&file))){
            if(GetFileAttributes(path)!=INVALID_FILE_ATTRIBUTES){
                if(SUCCEEDED(file->Load(path,STGM_READ)) &&
                   link->GetPath(target,pathCap,nullptr,SLGP_RAWPATH)==S_OK &&
                   sameFile(target,exe) && link->GetArguments(target,pathCap)==S_OK && !*target)
                    result=add || DeleteFile(path)?0:17;
            }else if(GetLastError()==ERROR_FILE_NOT_FOUND){
                if(!add || (link->SetPath(exe)==S_OK &&
                    link->GetPath(target,pathCap,nullptr,SLGP_RAWPATH)==S_OK &&
                    sameFile(target,exe) && SUCCEEDED(file->Save(path,TRUE)))) result=0;
            }
            file->Release();
        }
        link->Release();
    }
    return result;
}

static int test(){
    State s;
    if(s.key(VK_CAPITAL,true,100)!=Language || s.key(VK_CAPITAL,true,500)!=Block ||
       s.key(VK_CAPITAL,true,4000)!=Language || s.key(VK_CAPITAL,false)!=Block ||
       s.key(VK_CAPITAL,true,4100)!=Language || s.key(VK_CAPITAL,false)!=Block ||
       s.key('A',true)!=Pass) return 11;
    for(int i=0;i<2;++i){
        DWORD a=i?VK_LSHIFT:VK_RSHIFT,b=i?VK_RSHIFT:VK_LSHIFT;
        if(s.key(a,true)!=Pass || s.key(a,true)!=Pass || s.key(b,true)!=Toggle ||
           s.key(b,true)!=Pass || s.key(a,false)!=Pass || s.key(a,true)!=Toggle ||
           s.key(a,false)!=Pass || s.key(b,false)!=Pass) return 12;
    }
    // Also cover the exact event filter used by the low-level callback.
    KBDLLHOOKSTRUCT k={};
    k.vkCode=VK_LSHIFT; k.time=100;
    if(classify(s,k)!=Pass) return 12;
    k.vkCode='A';
    if(classify(s,k)!=Pass) return 12;
    k.vkCode=VK_RSHIFT; k.time=30100; k.flags=LLKHF_INJECTED;
    if(classify(s,k)!=Pass || s.right) return 12;
    k.flags=0;
    if(classify(s,k)!=Toggle || classify(s,k)!=Pass) return 12;
    k.flags=LLKHF_UP;
    if(classify(s,k)!=Pass || s.right) return 12;
    s=State{};
    k.vkCode=VK_CAPITAL; k.flags=LLKHF_INJECTED;
    if(classify(s,k)!=Pass || s.caps) return 11;
    k.flags=0; k.time=0xffffff00;
    if(classify(s,k)!=Language) return 11;
    k.time=50;
    if(classify(s,k)!=Block) return 11;
    HWND w=CreateWindow(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
    if(!w) return 13;
    MSG m;
    HKL old=GetKeyboardLayout(0);
    int count=GetKeyboardLayoutList(0,nullptr),rc=0;
    if(!old || !count || !requestLanguage(w) || !PeekMessage(&m,w,WM_INPUTLANGCHANGEREQUEST,
        WM_INPUTLANGCHANGEREQUEST,PM_REMOVE) || m.lParam!=(LPARAM)HKL_NEXT ||
        m.wParam!=INPUTLANGCHANGE_FORWARD) rc=13;
    else {
        DispatchMessage(&m);
        HKL changed=GetKeyboardLayout(0);
        if(!ActivateKeyboardLayout(old,0) || GetKeyboardLayout(0)!=old ||
           !changed || (count>1 && changed==old)) rc=14;
    }
    if(!DestroyWindow(w) && !rc) return 13;
    return rc;
}

static int command(const wchar_t *arg){
    if(!arg) return supervise();
    if(!_wcsicmp(arg,L"/test")) return test();
    if(!_wcsicmp(arg,L"/worker")) return worker();
    if(!_wcsicmp(arg,L"/status")) return status();
    if(!_wcsicmp(arg,L"/stop")) return stopApp();
    if(!_wcsicmp(arg,L"/restart")){
        int rc=stopApp();
        if(rc!=0 && rc!=2) return rc;
        STARTUPINFO si={}; si.cb=sizeof si;
        PROCESS_INFORMATION pi={};
        wchar_t cmd[]=L"CapSwitch2.exe";
        if(!CreateProcess(exe,cmd,nullptr,nullptr,FALSE,0,nullptr,nullptr,&si,&pi)) return 15;
        Handle child(pi.hProcess),thread(pi.hThread);
        for(int i=0;i<50;++i){
            if(WaitForSingleObject(child,100)==WAIT_OBJECT_0) return 15;
            int state=status();
            if(state!=1) return state;
        }
        return 1;
    }
    if(!_wcsicmp(arg,L"/install") || !_wcsicmp(arg,L"/uninstall")){
        if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 17;
        int rc=shortcut(!_wcsicmp(arg,L"/install"));
        CoUninitialize();
        return rc;
    }
    if(!_wcsicmp(arg,L"/version")){
        const char text[]="CapSwitch " CAPS_VERSION_STRING "\r\n";
        HANDLE out=GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD written=0;
        if(!out || out==INVALID_HANDLE_VALUE){
            MessageBox(nullptr,L"CapSwitch " CAPS_VERSION_W,L"CapSwitch",MB_OK|MB_ICONINFORMATION);
            return 0;
        }
        return WriteFile(out,text,sizeof(text)-1,&written,nullptr) && written==sizeof(text)-1?0:9;
    }
    if(!_wcsicmp(arg,L"/help") || !_wcsicmp(arg,L"/?")){
        MessageBox(nullptr,L"No arguments: start CapSwitch\n/status   Check worker and renew hook\n"
            L"/stop   Stop both processes\n/restart   Restart CapSwitch\n/test   Run self-test\n"
            L"/install   Add Startup shortcut\n/uninstall   Remove Startup shortcut\n/version   Show version",
            L"CapSwitch " CAPS_VERSION_W,MB_OK|MB_ICONINFORMATION);
        return 0;
    }
    return 10;
}
int WINAPI WinMain(HINSTANCE,HINSTANCE,LPSTR,int){
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
#ifdef CAPS_TEST
    // Fault markers must only be consumed in the test runner's private directory.
    static wchar_t box[pathCap],cwd[pathCap];
    DWORD len=GetEnvironmentVariable(L"CAPS_TEST_DIR",box,pathCap);
    if(!len || len>=pathCap || !GetCurrentDirectory(pathCap,cwd) || _wcsicmp(box,cwd)) return 10;
#endif
    ProcessIdToSessionId(GetCurrentProcessId(),&sessionId);
    DWORD n=GetModuleFileName(nullptr,exe,pathCap);
    if(!n || n>=pathCap) return 10;
    int argc=0;
    LPWSTR *argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(!argv) return 10;
    int result=argc==1?command(nullptr):(argc==2?command(argv[1]):10);
    LocalFree(argv);
    return result;
}
