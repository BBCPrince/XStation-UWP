/* Whole returns (0.1.4.547, 2026-12-29; player crashes guest+0x292F530 on .519, .520, .542): private memory cannot be filled before others
 * see it, so for the ~20 us a piece is open but not filled yet every other thread of the game is held. Used only where a view is not possible.
 * One holder at a time; the two recorders in probe.c that also hold threads take the same gate (two threads holding each other would never go on).
 * Nothing is allocated, printed or locked while threads are held. */
#ifndef XS_HOLD_H
#define XS_HOLD_H
extern SRWLOCK xs_hold_gate;
#ifdef XS_HOLD_HERE
SRWLOCK xs_hold_gate=SRWLOCK_INIT;
#define XS_HOLD_MAX 512
typedef LONG (NTAPI *XsNextThread)(HANDLE,HANDLE,ACCESS_MASK,ULONG,ULONG,PHANDLE);
static XsNextThread xs_next_thread;
static HANDLE xs_held[XS_HOLD_MAX];
static unsigned xs_held_n;
static uint64_t xs_hold_4ms, xs_hold_8ms, xs_hold_list_us, xs_holds, xs_hold_us, xs_hold_worst_us, xs_hold_missed;
static LONG64 xs_hold_began, xs_hold_hz;
static int xs_hold_priority; /* the holder must not wait for a processor while everybody stands */
static uint64_t xs_hold_play, xs_hold_play_4ms, xs_hold_play_worst_us, xs_hold_unread; /* outside a team load; threads whose registers could not be read (ended meanwhile) */
static int xs_hold_ready(void) { /* before the first use, on any thread */
    static volatile LONG asked;
    if (!asked) {
        LARGE_INTEGER f; HMODULE nt=GetModuleHandleW(L"ntdll.dll");
        QueryPerformanceFrequency(&f); xs_hold_hz=f.QuadPart;
        xs_next_thread=nt ? (XsNextThread)(void *)GetProcAddress(nt,"NtGetNextThread") : NULL;
        InterlockedExchange(&asked,1);
    }
    return xs_next_thread!=NULL;
}
/* 0: not now (no way to list the threads, or a recorder that holds a thread waits for the caller's own lock) */
static int xs_hold_others(void) {
    const DWORD self=GetCurrentThreadId();
    LARGE_INTEGER t;
    if (!xs_hold_ready()) return 0;
    for (int n=0; !TryAcquireSRWLockExclusive(&xs_hold_gate); ++n) { if (n>=2000) { ++xs_hold_missed; return 0; } if (n<1000) YieldProcessor(); else SwitchToThread(); }
    xs_hold_priority=GetThreadPriority(GetCurrentThread());
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_TIME_CRITICAL);
    QueryPerformanceCounter(&t); xs_hold_began=t.QuadPart; xs_held_n=0;
    HANDLE prev=NULL; int close_prev=0;
    while (xs_held_n<XS_HOLD_MAX) {
        HANDLE found=NULL;
        const LONG st=xs_next_thread(GetCurrentProcess(),prev,THREAD_SUSPEND_RESUME|THREAD_GET_CONTEXT|THREAD_QUERY_LIMITED_INFORMATION,0,0,&found);
        if (prev && close_prev) CloseHandle(prev);
        prev=NULL;
        if (st<0 || !found) break;
        close_prev=GetThreadId(found)==self || SuspendThread(found)==(DWORD)-1;
        if (!close_prev) xs_held[xs_held_n++]=found;
        prev=found;
    }
    if (prev && close_prev) CloseHandle(prev);
    QueryPerformanceCounter(&t); xs_hold_list_us+=(uint64_t)((t.QuadPart-xs_hold_began)*1000000/xs_hold_hz);
    /* SuspendThread only asks; reading the registers waits until the thread really stands */
    for (unsigned i=0;i<xs_held_n;++i) {
        CONTEXT c; c.ContextFlags=CONTEXT_CONTROL;
        if (!GetThreadContext(xs_held[i],&c)) ++xs_hold_unread;
    }
    return 1;
}
/* 1: everybody stands. A recorder has the gate for well under a millisecond at a time; only if it stays taken for 250 ms (it could wait for the
 * caller's own lock) the caller goes on without: counted */
static uint64_t xs_hold_unheld;
static int xs_hold_sure(void) {
    if (!xs_hold_ready()) { ++xs_hold_unheld; return 0; }
    const ULONGLONG began=GetTickCount64();
    for (unsigned n=0;;++n) {
        if (xs_hold_others()) return 1;
        if (GetTickCount64()-began>=250) { ++xs_hold_unheld; return 0; }
        Sleep(n>20 ? 1 : 0);
    }
}
static void xs_let_go(void) {
    for (unsigned i=0;i<xs_held_n;++i) { ResumeThread(xs_held[i]); CloseHandle(xs_held[i]); }
    xs_held_n=0;
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    const uint64_t us=(uint64_t)((t.QuadPart-xs_hold_began)*1000000/xs_hold_hz);
    ++xs_holds; xs_hold_us+=us; xs_hold_4ms+=us>=4000; xs_hold_8ms+=us>=8000; if (us>xs_hold_worst_us) xs_hold_worst_us=us;
    if (xs_team_room<1000) { ++xs_hold_play; xs_hold_play_4ms+=us>=4000; if (us>xs_hold_play_worst_us) xs_hold_play_worst_us=us; }
    const int back=xs_hold_priority;
    ReleaseSRWLockExclusive(&xs_hold_gate);
    if (back!=THREAD_PRIORITY_ERROR_RETURN) SetThreadPriority(GetCurrentThread(),back);
}
#endif
#endif
