// CapSwitch 2.0.1 | Windows x86 | build.cmd with Zig 0.13.0
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wtsapi32.h>
#include <stdio.h>
#include <wchar.h>

#define NAME(x) L"Local\\CapSwitch2." L##x
static wchar_t exe[MAX_PATH];
static const DWORD heartbeatMs=2000, timeoutMs=12000, refreshMs=60000;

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

// Both processes append under a single lock. Never block keyboard callbacks on disk.
static void logEvent(const char *event,DWORD code){
    wchar_t file[MAX_PATH],backup[MAX_PATH];
    DWORD n=GetEnvironmentVariable(L"LOCALAPPDATA",file,MAX_PATH);
    if(!n || n>MAX_PATH-48) return;
    wcscat(file,L"\\CapSwitch2");
    if(!CreateDirectory(file,nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS) return;
    wcscat(file,L"\\events.log");
    wcscpy(backup,file);
    wcscat(backup,L".1");
    SYSTEMTIME t; GetLocalTime(&t);
    char line[160];
    int len=snprintf(line,sizeof line,"%04d-%02d-%02d %02d:%02d:%02d  %s  code=%lu\r\n",
        t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,event,code);
    if(len<=0 || len>=(int)sizeof line) return;
    Handle guard(CreateMutex(nullptr,FALSE,NAME("Log")));
    if(!guard || !locked(guard,300)) return;
    WIN32_FILE_ATTRIBUTE_DATA info={};
    bool ok=true;
    if(GetFileAttributesEx(file,GetFileExInfoStandard,&info) &&
       (info.nFileSizeHigh || info.nFileSizeLow>1048576u-(DWORD)len))
        ok=MoveFileEx(file,backup,MOVEFILE_REPLACE_EXISTING)!=0;
    if(ok){
        Handle f(CreateFile(file,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,
                            nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr));
        DWORD written=0;
        ok=f.h!=INVALID_HANDLE_VALUE && WriteFile(f,line,len,&written,nullptr) && written==(DWORD)len;
    }
    ReleaseMutex(guard);
    if(!ok) OutputDebugString(L"CapSwitch: cannot append or rotate log");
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
static State keys;
static HHOOK hook;
static DWORD queueError;
static const UINT actionMsg=WM_APP+10;
static bool requestLanguage(HWND window){
    if(!window){SetLastError(ERROR_INVALID_WINDOW_HANDLE);return false;}
    return PostMessage(window,WM_INPUTLANGCHANGEREQUEST,INPUTLANGCHANGE_FORWARD,(LPARAM)HKL_NEXT)!=0;
}

static LRESULT CALLBACK keyboard(int code,WPARAM msg,LPARAM data){
    if(code==HC_ACTION){
        const auto &k=*reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
        if(!(k.flags & LLKHF_INJECTED)){
            bool down=!(k.flags & LLKHF_UP);
            if(down && (k.vkCode==VK_LSHIFT || k.vkCode==VK_RSHIFT)){
                keys.left=(GetAsyncKeyState(VK_LSHIFT)&0x8000)!=0;
                keys.right=(GetAsyncKeyState(VK_RSHIFT)&0x8000)!=0;
            }
            Action a=keys.key(k.vkCode,down,k.time);
            if(a==Language || a==Toggle){
                HWND target=a==Language?GetForegroundWindow():nullptr;
                if(!PostThreadMessage(GetCurrentThreadId(),actionMsg,a,(LPARAM)target))
                    queueError=GetLastError();
            }
            if(a==Language || a==Block) return 1;
        }
    }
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
    // Replace on the hook thread, without pumping messages between the two calls.
    HHOOK next=SetWindowsHookEx(WH_KEYBOARD_LL,keyboard,GetModuleHandle(nullptr),0);
    if(!next){logEvent("hook failed",GetLastError());return false;}
    HHOOK old=hook; hook=next;
    if(old && !UnhookWindowsHookEx(old)){
        DWORD err=GetLastError();
        if(err!=ERROR_INVALID_HOOK_HANDLE && err!=ERROR_INVALID_HANDLE){
            logEvent("unhook failed",err);
            return false;
        }
        logEvent("missing hook replaced",err);
    }
    return true;
}
static bool resumed;
static LRESULT CALLBACK sessionProc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_WTSSESSION_CHANGE || (msg==WM_POWERBROADCAST &&
       (wp==PBT_APMRESUMEAUTOMATIC || wp==PBT_APMRESUMESUSPEND))){
        keys=State{};
        resumed=true;
    }
    return DefWindowProc(w,msg,wp,lp);
}

static int worker(){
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
    HWND window=CreateWindow(wc.lpszClassName,L"",WS_POPUP,0,0,0,0,nullptr,nullptr,wc.hInstance,nullptr);
    if(!window) return 6;
    bool registered=WTSRegisterSessionNotification(window,NOTIFY_FOR_THIS_SESSION)!=0;
    if(!registered) logEvent("session notifications unavailable",GetLastError());
    if(!renewHook()) return 5;
    logEvent("keyboard ready",0);
    ULONGLONG refresh=GetTickCount64()+refreshMs, pulse=0;
    HANDLE waits[]={stop,ping};
    int rc=0;
    for(;;){
        ULONGLONG now=GetTickCount64();
        DWORD wait=resumed || now>=pulse ? 0 : (DWORD)(pulse-now);
        DWORD w=MsgWaitForMultipleObjectsEx(2,waits,wait,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(w==WAIT_OBJECT_0) break;
        if(w==WAIT_FAILED){rc=6;break;}
        MSG m;
        for(int i=0;i<64 && PeekMessage(&m,nullptr,0,0,PM_REMOVE);++i){
            if(!m.hwnd && m.message==actionMsg) perform(m.wParam,(HWND)m.lParam);
            else DispatchMessage(&m);
        }
        if(queueError){logEvent("queue failed",queueError);queueError=0;}
        now=GetTickCount64();
        bool check=w==WAIT_OBJECT_0+1;
        if(resumed || check || now>=refresh){
            if(!renewHook()){rc=5;break;}
            resumed=false;
            refresh=now+refreshMs;
        }
        if(check && !SetEvent(pong)){rc=6;break;}
        if(now>=pulse){
            if(!SetEvent(beat)){rc=6;break;}
            pulse=now+heartbeatMs;
        }
    }
    if(!UnhookWindowsHookEx(hook)) logEvent("unhook failed",GetLastError());
    if(registered && !WTSUnRegisterSessionNotification(window)) logEvent("session cleanup failed",GetLastError());
    DestroyWindow(window);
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
    if(!ResetEvent(stop)) return 8;
    logEvent("started",0);
    DWORD delay=1000;
    for(;;){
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

// Only manage a shortcut pointing to this exact executable.
static int shortcut(bool add){
    wchar_t path[MAX_PATH],target[MAX_PATH]={};
    if(FAILED(SHGetFolderPath(nullptr,CSIDL_STARTUP,nullptr,SHGFP_TYPE_CURRENT,path))
        || wcslen(path)>MAX_PATH-24) return 17;
    wcscat(path,L"\\CapSwitch2.lnk");
    IShellLinkW *link=nullptr;
    IPersistFile *file=nullptr;
    int result=17;
    if(SUCCEEDED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,
        IID_IShellLinkW,(void**)&link))){
        if(SUCCEEDED(link->QueryInterface(IID_IPersistFile,(void**)&file))){
            if(GetFileAttributes(path)!=INVALID_FILE_ATTRIBUTES){
                if(SUCCEEDED(file->Load(path,STGM_READ)) &&
                   link->GetPath(target,MAX_PATH,nullptr,SLGP_RAWPATH)==S_OK &&
                   !_wcsicmp(target,exe) && link->GetArguments(target,MAX_PATH)==S_OK && !*target)
                    result=add || DeleteFile(path)?0:17;
            }else if(GetLastError()==ERROR_FILE_NOT_FOUND){
                if(!add || (SUCCEEDED(link->SetPath(exe)) && SUCCEEDED(file->Save(path,TRUE)))) result=0;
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
    if(!DestroyWindow(w)) return 13;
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
        if(!CreateProcess(exe,nullptr,nullptr,nullptr,FALSE,0,nullptr,nullptr,&si,&pi)) return 15;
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
    if(!_wcsicmp(arg,L"/help") || !_wcsicmp(arg,L"/?")){
        MessageBox(nullptr,L"No arguments: start CapSwitch\n/status   Check worker and renew hook\n"
            L"/stop   Stop both processes\n/restart   Restart CapSwitch\n/test   Run self-test\n"
            L"/install   Add Startup shortcut\n/uninstall   Remove Startup shortcut",
            L"CapSwitch 2.0.1",MB_OK|MB_ICONINFORMATION);
        return 0;
    }
    return 10;
}
int WINAPI WinMain(HINSTANCE,HINSTANCE,LPSTR,int){
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
    DWORD n=GetModuleFileName(nullptr,exe,MAX_PATH);
    if(!n || n>=MAX_PATH) return 10;
    int argc=0;
    LPWSTR *argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(!argv) return 10;
    int result=argc==1?command(nullptr):(argc==2?command(argv[1]):10);
    LocalFree(argv);
    return result;
}
