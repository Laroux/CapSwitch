// CapSwitch 2.0 | Windows x86 (32-bit) | Run build.cmd with Zig 0.13.0 on PATH.
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <stdio.h>
#include <string.h>

static const wchar_t stopName[]=L"Local\\CapSwitch2.Stop";
static const wchar_t readyName[]=L"Local\\CapSwitch2.Ready";
static const UINT failure=WM_APP+10;
static HANDLE stopEvent,ready;
static HHOOK hook;
static wchar_t exe[MAX_PATH];

static void logEvent(const char *event,DWORD code){
    wchar_t file[MAX_PATH];
    DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",file,MAX_PATH);
    if(!n || n>MAX_PATH-40) return;
    wcscat(file,L"\\CapSwitch2");
    CreateDirectory(file,nullptr);
    wcscat(file,L"\\events.log");
    HANDLE f=CreateFile(file,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,
                        nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE) return;
    SYSTEMTIME t; GetLocalTime(&t);
    char line[160];
    int len=snprintf(line,sizeof line,"%04u-%02u-%02u %02u:%02u:%02u  %s  code=%lu\r\n",
        t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,event,code);
    DWORD written;
    if(len>0 && len<(int)sizeof line) WriteFile(f,line,len,&written,nullptr);
    CloseHandle(f);
}

enum Action { Pass, Block, Language, Toggle };
struct State {
    bool caps=false,left=false,right=false;
    Action key(DWORD vk,bool down){
        if(vk==VK_CAPITAL){
            bool first=down && !caps;
            caps=down;
            return first? Language:Block;
        }
        if(vk!=VK_LSHIFT && vk!=VK_RSHIFT) return Pass;
        bool both=left && right;
        (vk==VK_LSHIFT?left:right)=down;
        return !both && left && right ? Toggle:Pass;
    }
};
static State keys;

static bool requestLanguage(HWND window){
    return window && PostMessage(window,WM_INPUTLANGCHANGEREQUEST,
                                  INPUTLANGCHANGE_FORWARD,(LPARAM)HKL_NEXT);
}
static LRESULT CALLBACK keyboard(int code,WPARAM msg,LPARAM data){
    if(code==HC_ACTION){
        const auto &k=*reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
        // Ignore our own simulated Caps Lock and other software-generated input.
        if(!(k.flags & LLKHF_INJECTED)){
            // A release can be missed while Windows displays a secure desktop.
            if(!(k.flags & LLKHF_UP)){
                if(k.vkCode==VK_LSHIFT || k.vkCode==VK_RSHIFT){
                    keys.left=(GetAsyncKeyState(VK_LSHIFT)&0x8000)!=0;
                    keys.right=(GetAsyncKeyState(VK_RSHIFT)&0x8000)!=0;
                }
            }
            Action a=keys.key(k.vkCode,!(k.flags & LLKHF_UP));
            if(a==Language){
                HWND target=GetForegroundWindow();
                GUITHREADINFO info={}; info.cbSize=sizeof info;
                if(target && GetGUIThreadInfo(GetWindowThreadProcessId(target,nullptr),&info)
                   && info.hwndFocus) target=info.hwndFocus;
                if(!requestLanguage(target)) PostThreadMessage(GetCurrentThreadId(),failure,1,GetLastError());
                return 1;
            }
            if(a==Block) return 1;
            if(a==Toggle){
                INPUT pair[2]={};
                pair[0].type=pair[1].type=INPUT_KEYBOARD;
                pair[0].ki.wVk=pair[1].ki.wVk=VK_CAPITAL;
                pair[1].ki.dwFlags=KEYEVENTF_KEYUP;
                UINT count=SendInput(2,pair,sizeof(INPUT));
                if(count!=2){
                    DWORD error=GetLastError();
                    if(count==1) SendInput(1,pair+1,sizeof(INPUT));
                    PostThreadMessage(GetCurrentThreadId(),failure,2,error);
                }
            }
        }
    }
    return CallNextHookEx(nullptr,code,msg,data);
}

static int worker(){
    stopEvent=OpenEvent(SYNCHRONIZE,FALSE,stopName);
    ready=OpenEvent(EVENT_MODIFY_STATE,FALSE,readyName);
    if(!stopEvent || !ready) return 3;
    HANDLE lock=CreateMutex(nullptr,FALSE,L"Local\\CapSwitch2.Keyboard");
    if(!lock || GetLastError()==ERROR_ALREADY_EXISTS) return 4;
    MSG m;
    PeekMessage(&m,nullptr,0,0,PM_NOREMOVE);
    hook=SetWindowsHookEx(WH_KEYBOARD_LL,keyboard,GetModuleHandle(nullptr),0);
    if(!hook){ logEvent("hook failed",GetLastError()); return 5; }
    SetEvent(ready);
    logEvent("keyboard ready",0);
    int rc=0;
    for(;;){
        DWORD w=MsgWaitForMultipleObjectsEx(1,&stopEvent,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if(w==WAIT_OBJECT_0) break;
        if(w==WAIT_FAILED){rc=6; break;}
        while(PeekMessage(&m,nullptr,0,0,PM_REMOVE)){
            if(m.message==failure && !m.hwnd)
                logEvent(m.wParam==1?"layout request failed":"toggle failed",(DWORD)m.lParam);
            else DispatchMessage(&m);
        }
    }
    UnhookWindowsHookEx(hook);
    ResetEvent(ready);
    return rc;
}

static int supervise(){
    HANDLE lock=CreateMutex(nullptr,FALSE,L"Local\\CapSwitch2.Supervisor");
    if(!lock) return 7;
    if(GetLastError()==ERROR_ALREADY_EXISTS) return 0;
    stopEvent=CreateEvent(nullptr,TRUE,FALSE,stopName);
    ready=CreateEvent(nullptr,TRUE,FALSE,readyName);
    if(!stopEvent || !ready) return 8;
    ResetEvent(stopEvent);
    logEvent("started",0);
    DWORD delay=1000;
    for(;;){
        ResetEvent(ready);
        STARTUPINFO si={}; si.cb=sizeof si;
        PROCESS_INFORMATION pi={};
        wchar_t command[]=L"CapSwitch2.exe /worker";
        ULONGLONG start=GetTickCount64();
        if(CreateProcess(exe,command,nullptr,nullptr,FALSE,0,nullptr,nullptr,&si,&pi)){
            CloseHandle(pi.hThread);
            WaitForSingleObject(pi.hProcess,INFINITE);
            DWORD rc=0; GetExitCodeProcess(pi.hProcess,&rc);
            CloseHandle(pi.hProcess);
            ResetEvent(ready);
            if(WaitForSingleObject(stopEvent,0)==WAIT_OBJECT_0) break;
            logEvent("worker exited, retrying",rc);
        }else logEvent("launch failed, retrying",GetLastError());
        if(GetTickCount64()-start>60000) delay=1000;
        if(WaitForSingleObject(stopEvent,delay)==WAIT_OBJECT_0) break;
        if(delay<30000) delay*=2;
    }
    logEvent("stopped",0);
    return 0;
}

static int test(){
    State s;
    if(s.key(VK_CAPITAL,true)!=Language || s.key(VK_CAPITAL,true)!=Block ||
       s.key(VK_CAPITAL,false)!=Block || s.key(VK_CAPITAL,true)!=Language ||
       s.key(VK_CAPITAL,false)!=Block || s.key('A',true)!=Pass) return 11;
    for(int i=0;i<2;++i){
        DWORD a=i?VK_LSHIFT:VK_RSHIFT,b=i?VK_RSHIFT:VK_LSHIFT;
        if(s.key(a,true)!=Pass || s.key(a,true)!=Pass || s.key(b,true)!=Toggle ||
           s.key(b,true)!=Pass || s.key(a,false)!=Pass || s.key(a,true)!=Toggle ||
           s.key(a,false)!=Pass || s.key(b,false)!=Pass) return 12;
    }
    HWND w=CreateWindow(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
    MSG m;
    if(!requestLanguage(w) || !PeekMessage(&m,w,WM_INPUTLANGCHANGEREQUEST,
        WM_INPUTLANGCHANGEREQUEST,PM_REMOVE) || m.lParam!=(LPARAM)HKL_NEXT ||
        m.wParam!=INPUTLANGCHANGE_FORWARD) return 13;
    HKL old=GetKeyboardLayout(0);
    DispatchMessage(&m);
    HKL changed=GetKeyboardLayout(0);
    ActivateKeyboardLayout(old,0);
    DestroyWindow(w);
    if(GetKeyboardLayoutList(0,nullptr)>1 && changed==old) return 14;
    return 0;
}
int WINAPI WinMain(HINSTANCE,HINSTANCE,LPSTR args,int){
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
    if(!strcmp(args,"/test")) return test();
    if(!strcmp(args,"/worker")) return worker();
    if(!strcmp(args,"/stop")){
        HANDLE e=OpenEvent(EVENT_MODIFY_STATE,FALSE,stopName);
        return e && !SetEvent(e)? 9:0;
    }
    if(!strcmp(args,"/status")){
        HANDLE e=OpenEvent(SYNCHRONIZE,FALSE,readyName);
        return e && WaitForSingleObject(e,0)==WAIT_OBJECT_0?0:1;
    }
    DWORD n=GetModuleFileName(nullptr,exe,MAX_PATH);
    if(!n || n>=MAX_PATH || *args) return 10;
    return supervise();
}
