// What a running copy costs, from the kernel's own counters (macOS): tools/perf/meter <pid> <seconds> [label]
// Prints per second: CPU ms, instructions, cycles, CPU energy, context switches, wakeups, system calls, threads made, GPU ms;
// then CPU ms a second by thread name for the threads alive at both ends ([Game] threads together).
#include <libproc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>
#include <mach/mach_time.h>
#include <IOKit/IOKitLib.h>
#include <CoreFoundation/CoreFoundation.h>

static double gpu_ms(int pid) {  // the AGX user clients' own totals
    uint64_t sum = 0; io_iterator_t it; char want[32]; snprintf(want, sizeof want, "pid %d,", pid);
    io_iterator_t accs; if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOAccelerator"), &accs)) return 0;
    for (io_object_t a; (a = IOIteratorNext(accs)); IOObjectRelease(a)) {
        if (IORegistryEntryGetChildIterator(a, kIOServicePlane, &it)) continue;
        for (io_object_t c; (c = IOIteratorNext(it)); IOObjectRelease(c)) {
            CFTypeRef who = IORegistryEntryCreateCFProperty(c, CFSTR("IOUserClientCreator"), NULL, 0); char s[128] = "";
            if (who) { CFStringGetCString(who, s, sizeof s, kCFStringEncodingUTF8); CFRelease(who); }
            if (strncmp(s, want, strlen(want))) continue;
            CFTypeRef use = IORegistryEntryCreateCFProperty(c, CFSTR("AppUsage"), NULL, 0); if (!use) continue;
            if (CFGetTypeID(use) == CFArrayGetTypeID()) for (CFIndex i = 0; i < CFArrayGetCount(use); i++) {
                CFNumberRef n = CFDictionaryGetValue(CFArrayGetValueAtIndex(use, i), CFSTR("accumulatedGPUTime")); int64_t v = 0;
                if (n) { CFNumberGetValue(n, kCFNumberSInt64Type, &v); sum += v; }
            }
            CFRelease(use);
        }
        IOObjectRelease(it);
    }
    IOObjectRelease(accs); return sum / 1e6;
}
typedef struct { uint64_t id; double ms; char name[64]; } T;
typedef struct { struct rusage_info_v6 r; struct proc_taskinfo t; double gpu, at; int n; T th[1024]; } S;
static double tb;
static void snap(int pid, S* s) {
    memset(s, 0, sizeof *s);
    if (proc_pid_rusage(pid, RUSAGE_INFO_V6, (rusage_info_t*)&s->r)) { perror("rusage"); exit(1); }
    proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &s->t, sizeof s->t);
    s->gpu = gpu_ms(pid); s->at = mach_absolute_time() * tb / 1e9;
    uint64_t ids[1024]; int got = proc_pidinfo(pid, PROC_PIDLISTTHREADS, 0, ids, sizeof ids) / 8;
    for (int i = 0; i < got; i++) { struct proc_threadinfo ti;
        if (proc_pidinfo(pid, PROC_PIDTHREADINFO, ids[i], &ti, sizeof ti) <= 0) continue;
        T* t = &s->th[s->n++]; t->id = ids[i]; t->ms = (ti.pth_user_time + ti.pth_system_time) / 1e6;
        snprintf(t->name, 64, "%s", strncmp(ti.pth_name, "[Game]", 6) ? (ti.pth_name[0] ? ti.pth_name : "(no name)") : "[Game]"); }
}
int main(int c, char** v) {
    if (c < 3) return 1;
    mach_timebase_info_data_t m; mach_timebase_info(&m); tb = (double)m.numer / m.denom;
    int pid = atoi(v[1]); static S a, b; snap(pid, &a); usleep(atof(v[2]) * 1e6); snap(pid, &b);
    double s = b.at - a.at;
#define D(f) ((double)(b.r.f - a.r.f) / s)
    printf("%-14s cpu %6.1f ms/s (sys %5.1f)  instr %7.1f M/s  cycles %6.1f M/s  energy %6.1f mW  csw %6.0f/s  wake %5.0f/s  syscalls %6.0f/s  gpu %6.1f ms/s  mem %4.0f MB\n",
        c > 3 ? v[3] : "", (D(ri_user_time) + D(ri_system_time)) * tb / 1e6, D(ri_system_time) * tb / 1e6, D(ri_instructions) / 1e6, D(ri_cycles) / 1e6,
        D(ri_energy_nj) / 1e6, (b.t.pti_csw - a.t.pti_csw) / s, D(ri_pkg_idle_wkups) + D(ri_interrupt_wkups),
        ((double)(uint32_t)(b.t.pti_syscalls_mach - a.t.pti_syscalls_mach) + (uint32_t)(b.t.pti_syscalls_unix - a.t.pti_syscalls_unix)) / s, (b.gpu - a.gpu) / s, b.r.ri_phys_footprint / 1048576.0);
    if (c > 4) return 0;
    T sum[128]; int n = 0;
    for (int i = 0; i < b.n; i++) for (int j = 0; j < a.n; j++) if (a.th[j].id == b.th[i].id) {
        double d = (b.th[i].ms - a.th[j].ms) / s; int k = 0; while (k < n && strcmp(sum[k].name, b.th[i].name)) k++;
        if (k == n) { if (n == 128) continue; sum[n] = b.th[i]; sum[n++].ms = 0; } sum[k].ms += d; }
    for (int i = 0; i < n; i++) for (int j = i + 1; j < n; j++) if (sum[j].ms > sum[i].ms) { T t = sum[i]; sum[i] = sum[j]; sum[j] = t; }
    for (int i = 0; i < n && sum[i].ms > 0.15; i++) printf("    %6.2f  %s\n", sum[i].ms, sum[i].name);
    return 0;
}
