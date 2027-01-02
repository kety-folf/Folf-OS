#include "linux_calls.h"
#include "cpu_state.h"
#include "processors.h"
#include "program.h"
#include "string.h"
#include "tasks.h"
#include "user_memory.h"

#include <stddef.h>

// The names are the ones from Linux, so that they can be looked up.
enum LinuxCall {
    CALL_read = 0,
    CALL_write = 1,
    CALL_open = 2,
    CALL_close = 3,
    CALL_stat = 4,
    CALL_fstat = 5,
    CALL_lstat = 6,
    CALL_poll = 7,
    CALL_lseek = 8,
    CALL_mmap = 9,
    CALL_mprotect = 10,
    CALL_munmap = 11,
    CALL_brk = 12,
    CALL_rt_sigaction = 13,
    CALL_rt_sigprocmask = 14,
    CALL_rt_sigreturn = 15,
    CALL_ioctl = 16,
    CALL_pread64 = 17,
    CALL_pwrite64 = 18,
    CALL_readv = 19,
    CALL_writev = 20,
    CALL_access = 21,
    CALL_pipe = 22,
    CALL_select = 23,
    CALL_sched_yield = 24,
    CALL_msync = 26,
    CALL_mincore = 27,
    CALL_madvise = 28,
    CALL_shmget = 29,
    CALL_shmat = 30,
    CALL_shmctl = 31,
    CALL_dup = 32,
    CALL_dup2 = 33,
    CALL_pause = 34,
    CALL_getitimer = 36,
    CALL_alarm = 37,
    CALL_setitimer = 38,
    CALL_nanosleep = 35,
    CALL_getpid = 39,
    CALL_socket = 41,
    CALL_connect = 42,
    CALL_accept = 43,
    CALL_sendto = 44,
    CALL_recvfrom = 45,
    CALL_sendmsg = 46,
    CALL_recvmsg = 47,
    CALL_shutdown = 48,
    CALL_bind = 49,
    CALL_listen = 50,
    CALL_getsockname = 51,
    CALL_getpeername = 52,
    CALL_socketpair = 53,
    CALL_setsockopt = 54,
    CALL_getsockopt = 55,
    CALL_clone = 56,
    CALL_fork = 57,
    CALL_vfork = 58,
    CALL_execve = 59,
    CALL_exit = 60,
    CALL_wait4 = 61,
    CALL_kill = 62,
    CALL_uname = 63,
    CALL_shmdt = 67,
    CALL_fcntl = 72,
    CALL_flock = 73,
    CALL_fsync = 74,
    CALL_fdatasync = 75,
    CALL_truncate = 76,
    CALL_ftruncate = 77,
    CALL_getcwd = 79,
    CALL_chdir = 80,
    CALL_fchdir = 81,
    CALL_rename = 82,
    CALL_mkdir = 83,
    CALL_rmdir = 84,
    CALL_creat = 85,
    CALL_link = 86,
    CALL_unlink = 87,
    CALL_symlink = 88,
    CALL_readlink = 89,
    CALL_chmod = 90,
    CALL_fchmod = 91,
    CALL_chown = 92,
    CALL_fchown = 93,
    CALL_lchown = 94,
    CALL_umask = 95,
    CALL_gettimeofday = 96,
    CALL_getrlimit = 97,
    CALL_getrusage = 98,
    CALL_sysinfo = 99,
    CALL_times = 100,
    CALL_getuid = 102,
    CALL_getgid = 104,
    CALL_setuid = 105,
    CALL_setgid = 106,
    CALL_geteuid = 107,
    CALL_getegid = 108,
    CALL_setpgid = 109,
    CALL_getppid = 110,
    CALL_getpgrp = 111,
    CALL_setsid = 112,
    CALL_setreuid = 113,
    CALL_setregid = 114,
    CALL_getgroups = 115,
    CALL_setgroups = 116,
    CALL_setresuid = 117,
    CALL_getresuid = 118,
    CALL_setresgid = 119,
    CALL_getresgid = 120,
    CALL_getpgid = 121,
    CALL_setfsuid = 122,
    CALL_setfsgid = 123,
    CALL_getsid = 124,
    CALL_rt_sigpending = 127,
    CALL_rt_sigtimedwait = 128,
    CALL_rt_sigsuspend = 130,
    CALL_sigaltstack = 131,
    CALL_sched_getparam = 143,
    CALL_sched_getscheduler = 145,
    CALL_arch_prctl = 158,
    CALL_gettid = 186,
    CALL_tkill = 200,
    CALL_time = 201,
    CALL_epoll_create = 213,
    CALL_futex = 202,
    CALL_sched_getaffinity = 204,
    CALL_getdents64 = 217,
    CALL_set_tid_address = 218,
    CALL_fadvise64 = 221,
    CALL_clock_gettime = 228,
    CALL_clock_getres = 229,
    CALL_clock_nanosleep = 230,
    CALL_exit_group = 231,
    CALL_epoll_wait = 232,
    CALL_epoll_ctl = 233,
    CALL_tgkill = 234,
    CALL_inotify_init = 253,
    CALL_inotify_add_watch = 254,
    CALL_inotify_rm_watch = 255,
    CALL_waitid = 247,
    CALL_openat = 257,
    CALL_mkdirat = 258,
    CALL_fchownat = 260,
    CALL_newfstatat = 262,
    CALL_unlinkat = 263,
    CALL_renameat = 264,
    CALL_linkat = 265,
    CALL_symlinkat = 266,
    CALL_readlinkat = 267,
    CALL_fchmodat = 268,
    CALL_utimensat = 280,
    CALL_faccessat = 269,
    CALL_pselect6 = 270,
    CALL_ppoll = 271,
    CALL_set_robust_list = 273,
    CALL_epoll_pwait = 281,
    CALL_signalfd = 282,
    CALL_timerfd_create = 283,
    CALL_eventfd = 284,
    CALL_timerfd_settime = 286,
    CALL_timerfd_gettime = 287,
    CALL_accept4 = 288,
    CALL_signalfd4 = 289,
    CALL_eventfd2 = 290,
    CALL_epoll_create1 = 291,
    CALL_dup3 = 292,
    CALL_pipe2 = 293,
    CALL_inotify_init1 = 294,
    CALL_prlimit64 = 302,
    CALL_sendmmsg = 307,
    CALL_sched_setattr = 314,
    CALL_renameat2 = 316,
    CALL_getrandom = 318,
    CALL_memfd_create = 319,
    CALL_close_range = 436,
    CALL_faccessat2 = 439,
    CALL_fchmodat2 = 452,
    CALL_epoll_pwait2 = 441,
};

#define HERE LINUX_CURRENT_FOLDER
#define CREATE_FLAGS 01101 // O_CREAT, O_TRUNC and O_WRONLY
#define CLOSE_ON_START 02000000 // O_CLOEXEC
#define KEEP_LINK 0x100 // AT_SYMLINK_NOFOLLOW
#define REMOVE_FOLDER 0x200 // AT_REMOVEDIR

// These two can block other signals while they wait.
static int64_t wait_time(uint64_t address, uint64_t count, uint64_t time, uint64_t signals, uint64_t size) {
    int64_t problem = linux_block_for_call(signals, size);

    return problem != 0 ? problem : linux_unblock_after_call(linux_wait_time(address, count, time));
}

static int64_t select_time(int count, const uint64_t sets[3], uint64_t time, uint64_t signals_address) {
    uint64_t signals[2] = { 0 }; // their address and size

    if (signals_address != 0) {
        if (!user_memory_check(signals_address, sizeof(signals), false)) {
            return LINUX_BAD_ADDRESS;
        }
        memcpy(signals, (const void*) signals_address, sizeof(signals));
    }
    int64_t problem = linux_block_for_call(signals[0], signals[1]);
    return problem != 0 ? problem : linux_unblock_after_call(linux_select(count, sets, time, false));
}

static int64_t wait_watch(const uint64_t values[6], bool is_exact) {
    int64_t wait = (int) values[3];
    int64_t problem = is_exact ? linux_read_wait(values[3], &wait) : 0;

    if (problem == 0) {
        problem = linux_block_for_call(values[4], values[5]);
    }
    return problem != 0 ? problem : linux_unblock_after_call(linux_wait_watch(values[0], values[1], values[2], wait));
}

static struct Task* get_program() {
    return tasks_program(tasks_current());
}

int64_t linux_run_call(uint64_t number, const uint64_t values[6]) {
    uint64_t a = values[0], b = values[1], c = values[2], d = values[3], e = values[4], f = values[5];

    switch (number) {
        // files
        case CALL_read: return linux_read(a, b, c);
        case CALL_write: return linux_write(a, b, c);
        case CALL_open: return linux_open(HERE, a, b, c);
        case CALL_openat: return linux_open(a, b, c, d);
        case CALL_creat: return linux_open(HERE, a, CREATE_FLAGS, b);
        case CALL_close: return linux_close(a);
        case CALL_close_range: return linux_close_range(a, b, c);
        case CALL_lseek: return linux_seek(a, b, c);
        case CALL_pread64: return linux_read_at(a, b, c, d);
        case CALL_pwrite64: return linux_write_at(a, b, c, d);
        case CALL_readv: return linux_read_list(a, b, c);
        case CALL_writev: return linux_write_list(a, b, c);
        case CALL_fsync:
        case CALL_fdatasync: return linux_save(a);
        case CALL_truncate: return linux_cut_path(a, b);
        case CALL_ftruncate: return linux_cut(a, b);
        case CALL_dup: return linux_copy_number(a, 0, false);
        case CALL_dup2: return a == b ? (linux_get_file(a) != NULL ? (int64_t) a : LINUX_BAD_FILE) : linux_set_number(a, b, false);
        case CALL_dup3: return a == b ? LINUX_BAD_VALUE : linux_set_number(a, b, c & CLOSE_ON_START);
        case CALL_fcntl: return linux_file_settings(a, b, c);
        case CALL_flock: return linux_lock_file(a, b);
        case CALL_ioctl: return linux_device_settings(a, b, c);
        case CALL_pipe: return linux_make_pipe(a, 0);
        case CALL_pipe2: return linux_make_pipe(a, b);
        case CALL_poll: return linux_wait(a, b, (int) c);
        case CALL_ppoll: return wait_time(a, b, c, d, e);
        case CALL_select: return linux_select(a, &values[1], e, true);
        case CALL_pselect6: return select_time(a, &values[1], e, f);

        case CALL_epoll_create: return (int) a > 0 ? linux_make_watch(0) : LINUX_BAD_VALUE;
        case CALL_epoll_create1: return linux_make_watch(a);
        case CALL_epoll_ctl: return linux_change_watch(a, b, c, d);
        case CALL_epoll_wait: return linux_wait_watch(a, b, c, (int) d);
        case CALL_epoll_pwait: return wait_watch(values, false);
        case CALL_epoll_pwait2: return wait_watch(values, true);

        // files that tell what happened
        case CALL_eventfd: return linux_make_counter(a, 0);
        case CALL_eventfd2: return linux_make_counter(a, b);
        case CALL_timerfd_create: return linux_make_timer(a, b);
        case CALL_timerfd_settime: return linux_change_timer(a, b, c, d);
        case CALL_timerfd_gettime: return linux_read_timer(a, b);
        case CALL_signalfd: return linux_make_signal_file(a, b, c, 0);
        case CALL_signalfd4: return linux_make_signal_file(a, b, c, d);
        case CALL_inotify_init: return linux_make_changes(0);
        case CALL_inotify_init1: return linux_make_changes(a);
        case CALL_inotify_add_watch: return linux_watch_path(a, b, c);
        case CALL_inotify_rm_watch: return linux_unwatch(a, b);

        // sockets
        case CALL_socket: return linux_make_socket(a, b, c);
        case CALL_socketpair: return linux_make_socket_pair(a, b, c, d);
        case CALL_bind: return linux_name_socket(a, b, (uint32_t) c);
        case CALL_listen: return linux_listen(a, b);
        case CALL_accept: return linux_accept(a, b, c, 0);
        case CALL_accept4: return linux_accept(a, b, c, d);
        case CALL_connect: return linux_connect(a, b, (uint32_t) c);
        case CALL_shutdown: return linux_end_socket(a, b);
        case CALL_getsockname: return linux_get_socket_address(a, b, c, false);
        case CALL_getpeername: return linux_get_socket_address(a, b, c, true);
        case CALL_sendto: return linux_send(a, b, c, d, e, (uint32_t) f);
        case CALL_recvfrom: return linux_receive(a, b, c, d, e, f);
        case CALL_sendmsg: return linux_send_message(a, b, c);
        case CALL_sendmmsg: return linux_send_messages(a, b, (uint32_t) c, d);
        case CALL_recvmsg: return linux_receive_message(a, b, c);
        case CALL_setsockopt: return linux_set_socket(a, b, c, d, (uint32_t) e);
        case CALL_getsockopt: return linux_get_socket(a, b, c, d, e);

        // names and folders
        case CALL_stat: return linux_get_info(HERE, a, b, 0);
        case CALL_lstat: return linux_get_info(HERE, a, b, KEEP_LINK);
        case CALL_fstat: return linux_get_open_info(a, b);
        case CALL_newfstatat: return linux_get_info(a, b, c, d);
        case CALL_access: return linux_check_access(HERE, a, b);
        case CALL_faccessat:
        case CALL_faccessat2: return linux_check_access(a, b, c);
        case CALL_readlink: return linux_read_link(HERE, a, b, (int) c);
        case CALL_readlinkat: return linux_read_link(a, b, c, (int) d);
        case CALL_chmod: return linux_set_access(HERE, a, b, 0);
        case CALL_fchmodat: return linux_set_access(a, b, c, 0);
        case CALL_fchmodat2: return linux_set_access(a, b, c, d);
        case CALL_chown: return linux_set_owner(HERE, a, b, c, 0);
        case CALL_lchown: return linux_set_owner(HERE, a, b, c, KEEP_LINK);
        case CALL_fchownat: return linux_set_owner(a, b, c, d, e);
        case CALL_fchown: return linux_set_open_owner(a, b, c);
        case CALL_fchmod: return linux_set_open_access(a, b);
        case CALL_utimensat: return linux_set_times(a, b, c, d);
        case CALL_fadvise64: // only advice
            return linux_get_file(a) != NULL ? 0 : LINUX_BAD_FILE;
        case CALL_getdents64: return linux_list_folder(a, b, c);
        case CALL_mkdir: return linux_make_folder(HERE, a, b);
        case CALL_mkdirat: return linux_make_folder(a, b, c);
        case CALL_unlink: return linux_remove(HERE, a, false);
        case CALL_rmdir: return linux_remove(HERE, a, true);
        case CALL_unlinkat: return linux_remove(a, b, c & REMOVE_FOLDER);
        case CALL_rename: return linux_rename(HERE, a, HERE, b, 0);
        case CALL_renameat: return linux_rename(a, b, c, d, 0);
        case CALL_renameat2: return linux_rename(a, b, c, d, e);
        case CALL_link: return linux_add_name(HERE, a, HERE, b, 0);
        case CALL_linkat: return linux_add_name(a, b, c, d, e);
        case CALL_symlink: return linux_make_link(a, HERE, b);
        case CALL_symlinkat: return linux_make_link(a, b, c);
        case CALL_memfd_create: return linux_make_memory_file(a, b);
        case CALL_getcwd: return linux_get_folder(a, b);
        case CALL_chdir: return linux_change_folder(a);
        case CALL_fchdir: return linux_change_open_folder(a);

        // memory
        case CALL_brk: return linux_set_memory_end(a);
        case CALL_mmap: return linux_map(a, b, c, d, e, f);
        case CALL_munmap: return linux_unmap(a, b);
        case CALL_mprotect: return linux_protect(a, b, c);
        case CALL_mincore: return linux_check_memory(a, b, c);
        case CALL_madvise: return linux_advise_memory(a, b, c);
        case CALL_msync: return linux_save_memory(a, b, c);
        case CALL_shmget: return linux_find_segment(a, b, c);
        case CALL_shmat: return linux_use_segment(a, b, c);
        case CALL_shmdt: return linux_leave_segment(a);
        case CALL_shmctl: return linux_change_segment(a, b, c);

        // time and other information
        case CALL_clock_gettime: return linux_get_time(a, b);
        case CALL_clock_getres: return linux_get_clock_step(a, b);
        case CALL_gettimeofday: return linux_get_time_of_day(a);
        case CALL_time: return linux_get_seconds(a);
        case CALL_times: return linux_get_times(a);
        case CALL_nanosleep: return linux_sleep(1, 0, a, b);
        case CALL_clock_nanosleep: return linux_sleep(a, b, c, d);
        case CALL_uname: return linux_get_names(a);
        case CALL_getrlimit: return linux_get_limit(a, b);
        case CALL_prlimit64: return c == 0 ? linux_get_limit(b, d) : LINUX_NOT_PERMITTED;
        case CALL_getrusage: return linux_get_usage(b);
        case CALL_sysinfo: return linux_get_system(a);
        case CALL_getrandom: return linux_get_random(a, b);
        case CALL_getuid:
        case CALL_getgid:
        case CALL_geteuid:
        case CALL_getegid:
        case CALL_setfsuid: // these two give the old one, and never a problem
        case CALL_setfsgid: return linux_get_user();
        case CALL_setuid:
        case CALL_setgid: return linux_set_users(a, a, a);
        case CALL_setreuid:
        case CALL_setregid: return linux_set_users(a, b, b);
        case CALL_setresuid:
        case CALL_setresgid: return linux_set_users(a, b, c);
        case CALL_getresuid:
        case CALL_getresgid: return linux_get_users(a, b, c);
        case CALL_getgroups: return linux_get_groups(a, b);
        case CALL_setgroups: return linux_set_groups(a, b);

        // the program itself
        case CALL_exit: linux_exit_thread(a & 0xFF);
        case CALL_exit_group: program_exit(a & 0xFF);
        case CALL_getpid: return tasks_number(get_program());
        case CALL_gettid: return tasks_number(tasks_current());
        case CALL_set_tid_address: return linux_set_number_address(a);
        case CALL_getppid: return get_program()->parent != NULL ? tasks_number(get_program()->parent) : 0;
        case CALL_arch_prctl: return linux_set_thread(a, b);
        case CALL_rt_sigaction: return linux_set_signal(a, b, c, d);
        case CALL_rt_sigprocmask: return linux_block_signals(a, b, c, d);
        case CALL_rt_sigpending: return linux_get_waiting_signals(a, b);
        case CALL_rt_sigtimedwait: return linux_wait_for_signals(a, b, c, d);
        case CALL_rt_sigsuspend: return linux_wait_signal(a, b);
        case CALL_pause: return linux_wait_signal(0, 0);
        case CALL_alarm: return linux_set_alarm(a);
        case CALL_setitimer: return linux_set_timer(a, b, c);
        case CALL_getitimer: return linux_get_timer(a, b);
        case CALL_rt_sigreturn: return linux_end_signal(tasks_current()->linux_thread->state);
        case CALL_kill: return linux_send_signal((int) a, b);
        case CALL_tkill: return linux_send_thread_signal(-1, (int) a, b);
        case CALL_tgkill: return (int) a > 0 ? linux_send_thread_signal((int) a, (int) b, c) : LINUX_BAD_VALUE;
        case CALL_umask: {
            uint32_t old = tasks_current()->linux_program->forbidden;
            tasks_current()->linux_program->forbidden = a & 0777;
            return old;
        }

        // other programs
        case CALL_fork:
        case CALL_vfork: return linux_fork(0, 0, 0, 0, 0);
        case CALL_clone: return linux_fork(a, b, c, d, e);
        case CALL_execve: return linux_replace(a, b, c);
        case CALL_wait4: return linux_wait_child((int) a, b, c, d);
        case CALL_waitid: return linux_wait_any_child(a, (int) b, c, d, e);
        case CALL_getpgrp: return linux_get_group(0);
        case CALL_getpgid: return linux_get_group((int) a);
        case CALL_getsid: return linux_get_session((int) a);
        case CALL_setpgid: return linux_set_group((int) a, (int) b);
        case CALL_setsid: return linux_leave_group();

        case CALL_sched_getparam: return linux_get_priority(b);
        case CALL_sched_getscheduler: return 0; // the normal kind
        case CALL_sched_yield:
            tasks_yield();
            return 0;

        case CALL_sched_setattr: return 0; // every program is just as important here
        case CALL_sched_getaffinity: return linux_get_processors((int) a, b, c);
        case CALL_futex: return linux_use_number(a, b, c, d, e, f);

        case CALL_sigaltstack: return linux_set_signal_stack(tasks_current()->linux_thread->state, a, b);
        case CALL_set_robust_list: return 0;

        default: return LINUX_UNKNOWN_CALL;
    }
}

// Called by exceptions.asm when a program uses "syscall".
void linux_call(struct CpuState* state) {
    __asm__ volatile ("sti");
    kernel_lock();

    const uint64_t values[6] = { state->rdi, state->rsi, state->rdx, state->r10, state->r8, state->r9 };
    struct LinuxProgram* program = tasks_current()->linux_program;
    int64_t call = state->rax;

    if (program != NULL) {
        tasks_current()->linux_thread->state = state;
        state->rax = linux_run_call(call, values);
        linux_release_files(tasks_current()->linux_thread);
    } else {
        state->rax = LINUX_UNKNOWN_CALL;
    }
    tasks_wait_if_paused();
    if (tasks_current()->is_stop_wanted) {
        program_stop();
    }
    if (program != NULL) {
        linux_run_signals(state, call);
    }

    kernel_unlock();
}
