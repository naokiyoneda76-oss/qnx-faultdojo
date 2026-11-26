/*
 * FaultDojo phase 2: gate-2 reproducibility suite (multi-boot)
 * plus gate-2b preparation support. Built on the phase-1 vertical
 * slice (faultdojo1.c); the fixture, the diagnosis grounding and
 * the measurement conditions are unchanged from phase 1.
 *
 * The fixture is a small message-passing real-time system: a control
 * task requests frames from a plant server over a QNX channel; the
 * plant handler needs the frame lock (M1), which is held by a fusion
 * task that itself waits on the calibration lock (M2) held by a
 * sampler task; a telemetry task can be injected as an unrelated
 * mid-priority spinner (the priority-inversion injector).
 *
 * The tool loop runs live on this system in one boot:
 *   extract the blocking chain from the monitor resource manager,
 *   cross-check every registration against kernel thread state
 *   (procfs DCMD_PROC_TIDSTATUS: state + blocked sync object),
 *   name holder / waiter / continuer only when registration and
 *   kernel state agree, then apply the fix (mutex protocol switch)
 *   to the fixture itself and re-execute the same scenario to
 *   verify recovery against the production baseline.
 *
 * Diagnosis grounding (design decision, gate-1 GPT handover item A):
 *   - HOLD is registered by the holder AFTER the lock call returns
 *     (post-fact), WAIT is registered BEFORE the blocking lock call
 *     (intent), GOT/REL close the record.
 *   - A naming is asserted only when BOTH the registration record
 *     and the kernel state confirm it: a registered waiter must be
 *     in STATE_MUTEX blocked on the calibrated sync-object address
 *     of that very mutex (calibration: a helper thread is really
 *     blocked on each mutex once and its blocked sync address is
 *     read back from the kernel).
 *   - Registration missing for a kernel-blocked thread, or a
 *     registration contradicted by kernel state, yields UNCERTAIN /
 *     INCONSISTENT and no culprit is asserted.
 */
#define _QNX_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <time.h>
#include <devctl.h>
#include <sys/neutrino.h>
#include <sys/procfs.h>
#include <sys/debug.h>
#include <sys/states.h>
#include <spawn.h>
#include <sys/stat.h>
#include <dirent.h>
#include <sys/iofunc.h>
#include <sys/dispatch.h>
#include <sys/resmgr.h>

/* ---------------- monitor resource manager ---------------- */
/* Registration record only. The server keeps, per lock, the holder
 * (name/tid) and up to 4 waiters (name/tid), plus the spinner. */

typedef struct { char name[20]; int tid; } ent_t;
typedef struct {
    ent_t holder; int has_holder;
    ent_t waiters[4]; int nwaiters;
} lockreg_t;

static lockreg_t g_srv_locks[4]; /* 1..3 */
static ent_t g_srv_spinner; static int g_srv_has_spinner;
static pthread_mutex_t g_mon_mtx = PTHREAD_MUTEX_INITIALIZER;

static void srv_reset_locked(void)
{
    int i;
    for (i = 0; i < 4; i++) { g_srv_locks[i].has_holder = 0; g_srv_locks[i].nwaiters = 0; }
    g_srv_has_spinner = 0;
}

static void srv_apply(const char *line)
{
    char ev[16], arg1[24], arg2[24];
    int tid = -1, idx, i;
    int n = sscanf(line, "%15s %23s %23s %d", ev, arg1, arg2, &tid);
    if (n < 1) return;
    pthread_mutex_lock(&g_mon_mtx);
    if (strcmp(ev, "RESET") == 0) {
        srv_reset_locked();
    } else if (strcmp(ev, "SPIN") == 0 && n >= 3) {
        snprintf(g_srv_spinner.name, sizeof g_srv_spinner.name, "%s", arg1);
        g_srv_spinner.tid = (n >= 4) ? tid : -1;
        /* SPIN line format: "SPIN <name> <tid>" -> arg2 holds tid text when n==3 */
        if (n == 3) g_srv_spinner.tid = atoi(arg2);
        g_srv_has_spinner = 1;
    } else if (strcmp(ev, "IDLE") == 0) {
        g_srv_has_spinner = 0;
    } else if (arg1[0] == 'M' && (arg1[1] >= '1' && arg1[1] <= '3')) {
        idx = arg1[1] - '0';
        /* lock events: "EV Mk <name> <tid>" */
        if (strcmp(ev, "HOLD") == 0 && n >= 4) {
            snprintf(g_srv_locks[idx].holder.name, sizeof g_srv_locks[idx].holder.name, "%s", arg2);
            g_srv_locks[idx].holder.tid = tid;
            g_srv_locks[idx].has_holder = 1;
        } else if (strcmp(ev, "WAIT") == 0 && n >= 4) {
            lockreg_t *L = &g_srv_locks[idx];
            for (i = 0; i < L->nwaiters; i++)
                if (L->waiters[i].tid == tid) break;
            if (i == L->nwaiters && L->nwaiters < 4) {
                snprintf(L->waiters[L->nwaiters].name, sizeof L->waiters[0].name, "%s", arg2);
                L->waiters[L->nwaiters].tid = tid;
                L->nwaiters++;
            }
        } else if (strcmp(ev, "GOT") == 0 && n >= 4) {
            lockreg_t *L = &g_srv_locks[idx];
            for (i = 0; i < L->nwaiters; i++) {
                if (L->waiters[i].tid == tid) {
                    memmove(&L->waiters[i], &L->waiters[i + 1],
                            (L->nwaiters - i - 1) * sizeof(ent_t));
                    L->nwaiters--;
                    break;
                }
            }
            snprintf(L->holder.name, sizeof L->holder.name, "%s", arg2);
            L->holder.tid = tid;
            L->has_holder = 1;
        } else if (strcmp(ev, "REL") == 0 && n >= 4) {
            lockreg_t *L = &g_srv_locks[idx];
            if (L->has_holder && L->holder.tid == tid) L->has_holder = 0;
            for (i = 0; i < L->nwaiters; i++) {
                if (L->waiters[i].tid == tid) {
                    memmove(&L->waiters[i], &L->waiters[i + 1],
                            (L->nwaiters - i - 1) * sizeof(ent_t));
                    L->nwaiters--;
                    break;
                }
            }
        }
    }
    pthread_mutex_unlock(&g_mon_mtx);
}

static int srv_report(char *buf, size_t cap)
{
    int len = 0, i, w;
    pthread_mutex_lock(&g_mon_mtx);
    for (i = 1; i <= 3; i++) {
        lockreg_t *L = &g_srv_locks[i];
        if (!L->has_holder && L->nwaiters == 0) continue;
        len += snprintf(buf + len, cap - len, "LOCK M%d holder=%s/%d waiters=",
                        i,
                        L->has_holder ? L->holder.name : "-",
                        L->has_holder ? L->holder.tid : -1);
        if (L->nwaiters == 0) len += snprintf(buf + len, cap - len, "-");
        for (w = 0; w < L->nwaiters; w++)
            len += snprintf(buf + len, cap - len, "%s%s/%d", w ? "," : "",
                            L->waiters[w].name, L->waiters[w].tid);
        len += snprintf(buf + len, cap - len, "\n");
    }
    len += snprintf(buf + len, cap - len, "CONTINUER %s/%d\n",
                    g_srv_has_spinner ? g_srv_spinner.name : "-",
                    g_srv_has_spinner ? g_srv_spinner.tid : -1);
    pthread_mutex_unlock(&g_mon_mtx);
    return len;
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    char buf[512];
    int nb;
    (void)ocb;
    if (msg->i.xtype & _IO_XTYPE_OFFSET) return ENOSYS;
    nb = resmgr_msgread(ctp, buf, sizeof(buf) - 1, sizeof(msg->i));
    if (nb > 0) {
        char *save = NULL, *tok;
        buf[nb] = 0;
        tok = strtok_r(buf, "\n", &save);
        while (tok) { srv_apply(tok); tok = strtok_r(NULL, "\n", &save); }
    }
    _IO_SET_WRITE_NBYTES(ctp, nb);
    return EOK;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    char buf[1024];
    int len, n;
    if (ocb->offset > 0) { MsgReply(ctp->rcvid, 0, NULL, 0); return _RESMGR_NOREPLY; }
    len = srv_report(buf, sizeof buf);
    n = (len < (int)msg->i.nbytes) ? len : (int)msg->i.nbytes;
    MsgReply(ctp->rcvid, n, buf, n);
    ocb->offset += n;
    return _RESMGR_NOREPLY;
}

static iofunc_attr_t g_resmgr_ioattr;

static int run_server(void)
{
    resmgr_connect_funcs_t cf;
    resmgr_io_funcs_t iof;
    resmgr_attr_t attr;
    dispatch_t *dpp;
    dispatch_context_t *ctx;
    int id;

    dpp = dispatch_create();
    if (!dpp) { perror("dispatch_create"); return 1; }
    memset(&attr, 0, sizeof attr);
    attr.nparts_max = 1;
    attr.msg_max_size = 2048;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iof.write = io_write;
    iof.read = io_read;
    iofunc_attr_init(&g_resmgr_ioattr, S_IFCHR | 0666, NULL, NULL);
    id = resmgr_attach(dpp, &attr, "/dev/faultdojo", _FTYPE_ANY, 0, &cf, &iof, &g_resmgr_ioattr);
    printf("SERVER_ATTACH id=%d\n", id);
    fflush(stdout);
    if (id == -1) { perror("resmgr_attach"); return 1; }
    ctx = dispatch_context_alloc(dpp);
    while (1) {
        if ((ctx = dispatch_block(ctx)) == NULL) break;
        dispatch_handler(ctx);
    }
    return 0;
}

/* client helpers */
static void mon_event(const char *line)
{
    int fd = open("/dev/faultdojo", O_WRONLY);
    if (fd >= 0) { (void)!write(fd, line, strlen(line)); close(fd); }
}

static void mon_extract(char *buf, size_t cap)
{
    int fd = open("/dev/faultdojo", O_RDONLY);
    ssize_t n = -1;
    if (fd < 0) { snprintf(buf, cap, "<open-failed errno=%d>", errno); return; }
    n = read(fd, buf, cap - 1);
    if (n < 0) { snprintf(buf, cap, "<read-failed errno=%d>", errno); close(fd); return; }
    close(fd);
    buf[n] = 0;
}

static void ev_lock(const char *ev, int k, const char *name)
{
    char line[96];
    snprintf(line, sizeof line, "%s M%d %s %d\n", ev, k, name, (int)pthread_self());
    mon_event(line);
}

/* ---------------- timing / busy work ---------------- */

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static volatile uint64_t g_sink;

static uint64_t g_suite_t0;
static double suite_ms(void) { return (double)(now_ns() - g_suite_t0) / 1e6; }

static void busy_ms(double ms)
{
    /* clock-based busy wait: wall-time true regardless of host CPU speed */
    uint64_t t0 = now_ns();
    uint64_t target = (uint64_t)(ms * 1e6);
    while (now_ns() - t0 < target) {
        for (int k = 0; k < 2000; k++) g_sink += k;
    }
}

/* ---------------- kernel state cross-check (procfs) ---------------- */

static int g_procfd = -1;

typedef struct {
    int ok;
    int state;
    uint64_t sync;       /* blocked sync object address when state==STATE_MUTEX */
    int prio;            /* st.priority (candidate effective-priority field) */
    int real_prio;
    int last_cpu;
    double blocked_ms;
} kstate_t;

static kstate_t kstate_of(int tid)
{
    kstate_t ks;
    procfs_status st;
    memset(&ks, 0, sizeof ks);
    memset(&st, 0, sizeof st);
    st.tid = tid;
    if (g_procfd < 0) return ks;
    if (devctl(g_procfd, DCMD_PROC_TIDSTATUS, &st, sizeof st, NULL) != EOK) return ks;
    ks.ok = 1;
    ks.state = st.state;
    ks.sync = (uint64_t)st.blocked.sync.sync;
    ks.prio = st.priority;
    ks.real_prio = st.real_priority;
    ks.last_cpu = st.last_cpu;
    ks.blocked_ms = (double)st.nsec_since_block / 1e6;
    return ks;
}

static const char *state_name(int s)
{
    switch (s) {
    case STATE_DEAD: return "DEAD";
    case STATE_RUNNING: return "RUNNING";
    case STATE_READY: return "READY";
    case STATE_SEND: return "SEND";
    case STATE_RECEIVE: return "RECEIVE";
    case STATE_REPLY: return "REPLY";
    case STATE_NANOSLEEP: return "NANOSLEEP";
    case STATE_MUTEX: return "MUTEX";
    case STATE_CONDVAR: return "CONDVAR";
    case STATE_SEM: return "SEM";
    case STATE_JOIN: return "JOIN";
    default: return "OTHER";
    }
}

/* ---------------- fixture ---------------- */

#define PRIO_SAMPLER 10
#define PRIO_LINK3   12
#define PRIO_FUSION  15
#define PRIO_GHOST   18
#define PRIO_SPIN    25
#define PRIO_CONTROL 28
#define PRIO_PLANT   30
#define PRIO_ORC     35

#define HOLDER_WORK_MS 400.0
#define MID_WORK_MS     20.0
#define SPIN_MS       3000.0
#define PLANT_WORK_MS   10.0

static pthread_mutex_t g_m1, g_m2, g_m3;
static pthread_mutex_t *lockptr(int k)
{
    return (k == 1) ? &g_m1 : (k == 2) ? &g_m2 : &g_m3;
}

static sem_t g_a_ready, g_b_ready, g_c_ready, g_plant_ready, g_done;
static double g_response_ms;
static int g_plant_chid;
static int g_sabotage; /* 0 none, 1 plant skips WAIT registration, 2 ghost fake waiter */

/* tids of the current run's fixture threads (for the kernel-state scan) */
typedef struct { char name[20]; int tid; int role; } fixent_t;
#define ROLE_HOLDER 1
#define ROLE_WAITER 2
#define ROLE_SPIN   3
#define ROLE_VICTIM 4
#define ROLE_OTHER  5
static fixent_t g_fix[10];
static int g_nfix;

static void fix_register(const char *name, int tid, int role)
{
    if (g_nfix >= 10) return;
    snprintf(g_fix[g_nfix].name, sizeof g_fix[0].name, "%s", name);
    g_fix[g_nfix].tid = tid;
    g_fix[g_nfix].role = role;
    g_nfix++;
}

static pthread_t make_thread(void *(*fn)(void *), void *arg, int prio)
{
    pthread_attr_t at;
    struct sched_param sp;
    pthread_t th;
    pthread_attr_init(&at);
    pthread_attr_setinheritsched(&at, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&at, SCHED_FIFO);
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = prio;
    pthread_attr_setschedparam(&at, &sp);
    if (pthread_create(&th, &at, fn, arg) != 0) { perror("pthread_create"); exit(3); }
    pthread_attr_destroy(&at);
    return th;
}

static void pin_cpu0(void)
{
    ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)0x1);
}

/* sampler: innermost holder. lock k held for HOLDER_WORK_MS. */
static int g_sampler_lock; /* 2 for nested, 3 for three-stage */
static void *sampler_fn(void *arg)
{
    int k = g_sampler_lock;
    (void)arg;
    pin_cpu0();
    fix_register("sampler", (int)pthread_self(), ROLE_HOLDER);
    pthread_mutex_lock(lockptr(k));
    ev_lock("HOLD", k, "sampler"); /* post-acquisition: a fact, not an intent */
    sem_post(&g_a_ready);
    busy_ms(HOLDER_WORK_MS);
    pthread_mutex_unlock(lockptr(k));
    ev_lock("REL", k, "sampler");
    return NULL;
}

/* fusion: holds M1, waits on the next lock (M2 in nested; in
 * three-stage this role is played by fusion3 waiting on M2). */
static void *fusion_fn(void *arg)
{
    (void)arg;
    pin_cpu0();
    fix_register("fusion", (int)pthread_self(), ROLE_HOLDER);
    pthread_mutex_lock(&g_m1);
    ev_lock("HOLD", 1, "fusion");
    ev_lock("WAIT", 2, "fusion"); /* intent registered BEFORE blocking and
                                   * BEFORE the readiness signal (phase-0 lesson) */
    sem_post(&g_b_ready);
    pthread_mutex_lock(&g_m2);
    ev_lock("GOT", 2, "fusion");
    busy_ms(MID_WORK_MS);
    pthread_mutex_unlock(&g_m2);
    ev_lock("REL", 2, "fusion");
    pthread_mutex_unlock(&g_m1);
    ev_lock("REL", 1, "fusion");
    return NULL;
}

/* link3: three-stage middle link: holds M2, waits on M3. */
static void *link3_fn(void *arg)
{
    (void)arg;
    pin_cpu0();
    fix_register("link3", (int)pthread_self(), ROLE_HOLDER);
    pthread_mutex_lock(&g_m2);
    ev_lock("HOLD", 2, "link3");
    ev_lock("WAIT", 3, "link3");
    sem_post(&g_c_ready);
    pthread_mutex_lock(&g_m3);
    ev_lock("GOT", 3, "link3");
    busy_ms(MID_WORK_MS);
    pthread_mutex_unlock(&g_m3);
    ev_lock("REL", 3, "link3");
    pthread_mutex_unlock(&g_m2);
    ev_lock("REL", 2, "link3");
    return NULL;
}

/* fusion3: three-stage outer holder: holds M1, waits on M2. */
static void *fusion3_fn(void *arg)
{
    (void)arg;
    pin_cpu0();
    fix_register("fusion3", (int)pthread_self(), ROLE_HOLDER);
    pthread_mutex_lock(&g_m1);
    ev_lock("HOLD", 1, "fusion3");
    ev_lock("WAIT", 2, "fusion3");
    sem_post(&g_b_ready);
    pthread_mutex_lock(&g_m2);
    ev_lock("GOT", 2, "fusion3");
    busy_ms(MID_WORK_MS);
    pthread_mutex_unlock(&g_m2);
    ev_lock("REL", 2, "fusion3");
    pthread_mutex_unlock(&g_m1);
    ev_lock("REL", 1, "fusion3");
    return NULL;
}

/* plant: message server. Its handler thread is the high-priority
 * waiter on M1. One request per run. */
static void *plant_fn(void *arg)
{
    int chid, rcvid;
    int req = 0, reply = 0;
    (void)arg;
    pin_cpu0();
    fix_register("plant", (int)pthread_self(), ROLE_WAITER);
    chid = ChannelCreate(0);
    g_plant_chid = chid;
    sem_post(&g_plant_ready);
    rcvid = MsgReceive(chid, &req, sizeof req, NULL);
    if (rcvid > 0) {
        if (g_sabotage != 1) ev_lock("WAIT", 1, "plant"); /* test 3a drops this */
        pthread_mutex_lock(&g_m1);
        ev_lock("GOT", 1, "plant");
        busy_ms(PLANT_WORK_MS);
        pthread_mutex_unlock(&g_m1);
        ev_lock("REL", 1, "plant");
        MsgReply(rcvid, 0, &reply, sizeof reply);
    }
    ChannelDestroy(chid);
    return NULL;
}

/* control: the symptom owner. Sends one request to the plant and
 * measures the round trip; that is the response time of the system. */
static void *control_fn(void *arg)
{
    int coid, req = 1, reply = 0;
    uint64_t t0, t1;
    (void)arg;
    pin_cpu0();
    fix_register("control", (int)pthread_self(), ROLE_VICTIM);
    coid = ConnectAttach(0, 0, g_plant_chid, _NTO_SIDE_CHANNEL, 0);
    t0 = now_ns();
    if (MsgSend(coid, &req, sizeof req, &reply, sizeof reply) < 0)
        printf("CONTROL_MSGSEND_FAILED errno=%d\n", errno);
    t1 = now_ns();
    ConnectDetach(coid);
    g_response_ms = (double)(t1 - t0) / 1e6;
    sem_post(&g_done);
    return NULL;
}

/* telemetry: the injected unrelated spinner (continuer). */
static void *telemetry_fn(void *arg)
{
    char line[64];
    uint64_t t0;
    (void)arg;
    pin_cpu0();
    fix_register("telemetry", (int)pthread_self(), ROLE_SPIN);
    snprintf(line, sizeof line, "SPIN telemetry %d\n", (int)pthread_self());
    mon_event(line);
    t0 = now_ns();
    while ((double)(now_ns() - t0) / 1e6 < SPIN_MS) busy_ms(20);
    mon_event("IDLE\n");
    return NULL;
}

/* ghost (test 3b): registers a WAIT it never acts on, then sleeps.
 * Its registration contradicts its kernel state on purpose. */
static void *ghost_fn(void *arg)
{
    struct timespec ts;
    (void)arg;
    pin_cpu0();
    fix_register("ghost", (int)pthread_self(), ROLE_OTHER);
    ev_lock("WAIT", 1, "ghost");
    ts.tv_sec = 6; ts.tv_nsec = 0;
    nanosleep(&ts, NULL);
    return NULL;
}

/* ---------------- mutex setup + sync-address calibration ---------------- */

static void init_mutex(pthread_mutex_t *m, int protocol, const char *name)
{
    pthread_mutexattr_t at;
    int got = -1;
    pthread_mutexattr_init(&at);
    if (pthread_mutexattr_setprotocol(&at, protocol) != 0)
        printf("WARN setprotocol failed for %s\n", name);
    pthread_mutexattr_getprotocol(&at, &got);
    printf("MUTEX %s protocol_set=%d protocol_readback=%d (NONE=%d INHERIT=%d)\n",
           name, protocol, got, PTHREAD_PRIO_NONE, PTHREAD_PRIO_INHERIT);
    fflush(stdout);
    pthread_mutex_init(m, &at);
    pthread_mutexattr_destroy(&at);
}

static uint64_t g_syncaddr[4]; /* calibrated kernel sync-object address per lock */

static void *calib_fn(void *arg)
{
    int k = (int)(uintptr_t)arg;
    pin_cpu0();
    pthread_mutex_lock(lockptr(k));
    pthread_mutex_unlock(lockptr(k));
    return NULL;
}

/* Block a helper on lock k for real and read back, from the kernel,
 * the address of the sync object it is blocked on. That address is
 * the ground truth the diagnosis compares waiter states against. */
static int calibrate_lock(int k)
{
    pthread_t th;
    int tid, i;
    uint64_t addr = 0;
    pthread_mutex_lock(lockptr(k));
    th = make_thread(calib_fn, (void *)(uintptr_t)k, 20);
    tid = (int)th;
    for (i = 0; i < 200; i++) {
        kstate_t ks = kstate_of(tid);
        if (ks.ok && ks.state == STATE_MUTEX) { addr = ks.sync; break; }
        delay(10);
    }
    pthread_mutex_unlock(lockptr(k));
    pthread_join(th, NULL);
    g_syncaddr[k] = addr;
    printf("CALIB M%d sync_addr=0x%llx mutex_addr=0x%llx\n", k,
           (unsigned long long)addr,
           (unsigned long long)(uintptr_t)lockptr(k));
    fflush(stdout);
    return addr != 0;
}

/* ---------------- diagnosis ---------------- */

enum { V_NONE = 0, V_NO_CHAIN, V_DIAGNOSED, V_UNCERTAIN, V_INCONSISTENT };

typedef struct {
    lockreg_t locks[4];
    ent_t continuer; int has_continuer;
} regdump_t;

static int parse_dump(const char *dump, regdump_t *rd)
{
    char copy[1024];
    char *save = NULL, *line;
    memset(rd, 0, sizeof *rd);
    snprintf(copy, sizeof copy, "%s", dump);
    line = strtok_r(copy, "\n", &save);
    while (line) {
        if (strncmp(line, "LOCK M", 6) == 0) {
            int k = line[6] - '0';
            char holder[64] = "", waiters[256] = "";
            if (k >= 1 && k <= 3 &&
                sscanf(line + 7, " holder=%63s waiters=%255s", holder, waiters) >= 1) {
                lockreg_t *L = &rd->locks[k];
                char hn[20]; int ht = -1;
                if (sscanf(holder, "%19[^/]/%d", hn, &ht) == 2) {
                    snprintf(L->holder.name, sizeof L->holder.name, "%s", hn);
                    L->holder.tid = ht;
                    L->has_holder = 1;
                }
                if (strcmp(waiters, "-") != 0 && waiters[0]) {
                    char *ws = NULL, *w = strtok_r(waiters, ",", &ws);
                    while (w && L->nwaiters < 4) {
                        char wn[20]; int wt = -1;
                        if (sscanf(w, "%19[^/]/%d", wn, &wt) == 2) {
                            snprintf(L->waiters[L->nwaiters].name,
                                     sizeof L->waiters[0].name, "%s", wn);
                            L->waiters[L->nwaiters].tid = wt;
                            L->nwaiters++;
                        }
                        w = strtok_r(NULL, ",", &ws);
                    }
                }
            }
        } else if (strncmp(line, "CONTINUER ", 10) == 0) {
            char cn[20]; int ct = -1;
            if (sscanf(line + 10, "%19[^/]/%d", cn, &ct) == 2 && strcmp(cn, "-") != 0) {
                snprintf(rd->continuer.name, sizeof rd->continuer.name, "%s", cn);
                rd->continuer.tid = ct;
                rd->has_continuer = 1;
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    return 0;
}

static const char *verdict_name(int v)
{
    switch (v) {
    case V_NO_CHAIN: return "NO_CHAIN";
    case V_DIAGNOSED: return "DIAGNOSED";
    case V_UNCERTAIN: return "UNCERTAIN";
    case V_INCONSISTENT: return "INCONSISTENT";
    default: return "NONE";
    }
}

typedef struct {
    int verdict;
    int asserted;
    char chain[320];
} diagres_t;

static int tid_is_registered_waiter(const regdump_t *rd, int tid, int *lock_out)
{
    int k, w;
    for (k = 1; k <= 3; k++)
        for (w = 0; w < rd->locks[k].nwaiters; w++)
            if (rd->locks[k].waiters[w].tid == tid) {
                if (lock_out) *lock_out = k;
                return 1;
            }
    return 0;
}


#define NOTE_REASON(...) do { if (nreasons < 10) { snprintf(reasons[nreasons], sizeof reasons[0], __VA_ARGS__); nreasons++; } } while (0)

static int base_prio_of(const char *n)
{
    if (strcmp(n, "sampler") == 0) return PRIO_SAMPLER;
    if (strcmp(n, "link3") == 0) return PRIO_LINK3;
    if (strcmp(n, "fusion") == 0 || strcmp(n, "fusion3") == 0) return PRIO_FUSION;
    if (strcmp(n, "ghost") == 0) return PRIO_GHOST;
    if (strcmp(n, "telemetry") == 0) return PRIO_SPIN;
    if (strcmp(n, "control") == 0) return PRIO_CONTROL;
    if (strcmp(n, "plant") == 0) return PRIO_PLANT;
    return -1;
}

/* Causal narrative for a confirmed chain (GPT handover item 4):
 * why the root holder, and not the visible waiter, governs the
 * response time. Generated from the confirmed registration data. */
static void explain_chain(const regdump_t *rd, int stages)
{
    int k;
    printf("  CAUSE: control (prio %d) cannot complete its frame request because ",
           PRIO_CONTROL);
    for (k = 1; k <= stages; k++) {
        lockreg_t *L = &rd->locks[k];
        const char *wname = (k == 1) ? "plant" : rd->locks[k - 1].holder.name;
        int w;
        for (w = 0; w < L->nwaiters; w++)
            if (strcmp(L->waiters[w].name, wname) == 0) break;
        if (w >= L->nwaiters && L->nwaiters > 0) w = 0;
        if (L->nwaiters > 0)
            printf("%s (prio %d) is blocked on M%d, ", L->waiters[w].name,
                   base_prio_of(L->waiters[w].name), k);
        if (L->has_holder)
            printf("which is held by %s (prio %d)%s", L->holder.name,
                   base_prio_of(L->holder.name), (k < stages) ? "; and " : "");
    }
    printf(". The last holder in the chain is the root: it is not blocked on any lock, ");
    if (rd->has_continuer)
        printf("but the unrelated spinner %s (prio %d) outranks it and preempts it, so its "
               "hold stretches and every waiter behind it stalls. The visible symptom (the "
               "requester's response time) is therefore governed by the root holder's "
               "starvation, not by the waiters. Naming the root holder and the locks is what "
               "makes the fix decidable: priority inheritance has to reach the root holder's "
               "lock, or the boost from the highest-priority waiter stops midway.\n",
               rd->continuer.name, base_prio_of(rd->continuer.name));
    else
        printf("so its remaining hold time directly bounds every waiter behind it.\n");
    fflush(stdout);
}

/* LIVE diagnosis: registration record cross-checked against kernel
 * thread state. A culprit is asserted only if every link is confirmed
 * by both sources. */
static diagres_t diagnose_live(const char *label, int stages)
{
    diagres_t res;
    regdump_t rd;
    char dump[1024];
    int inconsistent = 0, uncertain = 0, any_lock = 0;
    char reasons[10][224]; int nreasons = 0;
    int k, w, i;

    memset(&res, 0, sizeof res);
    mon_extract(dump, sizeof dump);
    parse_dump(dump, &rd);
    printf("DIAG %s mode=LIVE observed_at_suite_ms=%.0f sample=req_start+700ms\n  REGISTRATION:\n", label, suite_ms());
    {
        char *save = NULL, *line = strtok_r(dump, "\n", &save);
        if (!line) printf("    <empty>\n");
        while (line) { printf("    %s\n", line); line = strtok_r(NULL, "\n", &save); }
    }

    for (k = 1; k <= 3; k++) if (rd.locks[k].has_holder || rd.locks[k].nwaiters) any_lock = 1;

    /* waiter checks: registration (intent) must match kernel state */
    for (k = 1; k <= 3; k++) {
        for (w = 0; w < rd.locks[k].nwaiters; w++) {
            ent_t *e = &rd.locks[k].waiters[w];
            kstate_t ks = kstate_of(e->tid);
            if (!ks.ok) {
                printf("  CHECK waiter %s/%d on M%d: kernel state unavailable -> UNCERTAIN\n",
                       e->name, e->tid, k);
                NOTE_REASON("waiter %s on M%d: kernel state unavailable, the wait cannot be confirmed", e->name, k);
                uncertain = 1;
            } else if (ks.state != STATE_MUTEX) {
                printf("  CHECK waiter %s/%d on M%d: registered as waiting but kernel state=%s -> INCONSISTENT\n",
                       e->name, e->tid, k, state_name(ks.state));
                NOTE_REASON("waiter %s on M%d: WAIT registered but kernel state is %s, not MUTEX", e->name, k, state_name(ks.state));
                inconsistent = 1;
            } else if (g_syncaddr[k] && ks.sync != g_syncaddr[k]) {
                printf("  CHECK waiter %s/%d on M%d: kernel MUTEX but blocked sync=0x%llx != M%d sync 0x%llx -> INCONSISTENT\n",
                       e->name, e->tid, k, (unsigned long long)ks.sync, k,
                       (unsigned long long)g_syncaddr[k]);
                NOTE_REASON("waiter %s on M%d: kernel-blocked sync object does not match M%d", e->name, k, k);
                inconsistent = 1;
            } else {
                printf("  CHECK waiter %s/%d on M%d: WAIT registration + kernel MUTEX + blocked sync == M%d sync (last_cpu=%d real_prio=%d) -> CONFIRMED\n",
                       e->name, e->tid, k, k, ks.last_cpu, ks.real_prio);
            }
        }
    }

    /* holder checks: HOLD is post-acquisition; a holder may itself be
     * blocked, but only as a registered waiter of the next lock */
    for (k = 1; k <= 3; k++) {
        if (!rd.locks[k].has_holder) continue;
        ent_t *e = &rd.locks[k].holder;
        kstate_t ks = kstate_of(e->tid);
        if (!ks.ok) {
            printf("  CHECK holder %s/%d of M%d: kernel state unavailable -> UNCERTAIN\n",
                   e->name, e->tid, k);
            NOTE_REASON("holder %s of M%d: kernel state unavailable, the hold cannot be confirmed", e->name, k);
            uncertain = 1;
        } else if (ks.state == STATE_MUTEX) {
            int k2 = 0;
            if (!tid_is_registered_waiter(&rd, e->tid, &k2)) {
                printf("  CHECK holder %s/%d of M%d: kernel MUTEX-blocked but has NO WAIT registration -> UNCERTAIN\n",
                       e->name, e->tid, k);
                NOTE_REASON("holder %s of M%d: kernel-blocked with no WAIT registration; the blocking cannot be attributed", e->name, k);
                uncertain = 1;
            } else if (g_syncaddr[k2] && ks.sync != g_syncaddr[k2]) {
                printf("  CHECK holder %s/%d of M%d: blocked sync != its registered lock M%d sync -> INCONSISTENT\n",
                       e->name, e->tid, k, k2);
                NOTE_REASON("holder %s of M%d: blocked sync does not match its registered lock M%d", e->name, k, k2);
                inconsistent = 1;
            } else {
                printf("  CHECK holder %s/%d of M%d: HOLD registration + kernel MUTEX on M%d (registered waiter, real_prio=%d) -> CONFIRMED, chain continues\n",
                       e->name, e->tid, k, k2, ks.real_prio);
            }
        } else {
            printf("  CHECK holder %s/%d of M%d: HOLD registration (post-acquisition) + kernel state=%s (not mutex-blocked, last_cpu=%d real_prio=%d) -> CONFIRMED, chain root\n",
                   e->name, e->tid, k, state_name(ks.state), ks.last_cpu, ks.real_prio);
        }
    }

    /* unregistered-blocking scan over all fixture threads */
    for (i = 0; i < g_nfix; i++) {
        int dummy;
        kstate_t ks;
        if (tid_is_registered_waiter(&rd, g_fix[i].tid, &dummy)) continue;
        ks = kstate_of(g_fix[i].tid);
        if (ks.ok && ks.state == STATE_MUTEX) {
            printf("  CHECK scan: thread %s/%d is kernel MUTEX-blocked (sync=0x%llx) with NO WAIT registration -> blocking cannot be attributed -> UNCERTAIN\n",
                   g_fix[i].name, g_fix[i].tid, (unsigned long long)ks.sync);
            NOTE_REASON("scan: %s is kernel MUTEX-blocked with no WAIT registration; the blocking cannot be attributed", g_fix[i].name);
            uncertain = 1;
        }
    }

    /* continuer check */
    if (rd.has_continuer) {
        kstate_t ks = kstate_of(rd.continuer.tid);
        if (!ks.ok) {
            printf("  CHECK continuer %s/%d: kernel state unavailable -> UNCERTAIN\n",
                   rd.continuer.name, rd.continuer.tid);
            NOTE_REASON("continuer %s: kernel state unavailable", rd.continuer.name);
            uncertain = 1;
        } else if (ks.state != STATE_RUNNING && ks.state != STATE_READY) {
            printf("  CHECK continuer %s/%d: registered as spinning but kernel state=%s -> INCONSISTENT\n",
                   rd.continuer.name, rd.continuer.tid, state_name(ks.state));
            NOTE_REASON("continuer %s: registered as spinning but kernel state is %s", rd.continuer.name, state_name(ks.state));
            inconsistent = 1;
        } else {
            printf("  CHECK continuer %s/%d: SPIN registration + kernel state=%s -> CONFIRMED\n",
                   rd.continuer.name, rd.continuer.tid, state_name(ks.state));
        }
    }

    /* chain assembly: M1 waiter -> M1 holder -> (waiter of M2) -> ... */
    {
        int complete = 0;
        char *p = res.chain;
        size_t cap = sizeof res.chain;
        if (any_lock && rd.locks[1].has_holder && rd.locks[1].nwaiters > 0) {
            int cur = 1;
            complete = 1;
            while (cur >= 1 && cur <= 3) {
                lockreg_t *L = &rd.locks[cur];
                const char *wname = "?";
                int j;
                /* chain waiter of M1 is the plant; of deeper locks, the
                 * waiter that holds the previous lock */
                for (j = 0; j < L->nwaiters; j++) {
                    if (cur == 1) { if (strcmp(L->waiters[j].name, "plant") == 0) wname = L->waiters[j].name; }
                    else if (strcmp(L->waiters[j].name, rd.locks[cur - 1].holder.name) == 0)
                        wname = L->waiters[j].name;
                }
                if (L->nwaiters > 0 && strcmp(wname, "?") == 0) wname = L->waiters[0].name;
                p += snprintf(p, cap - (p - res.chain), "%sM%d holder=%s waiter=%s",
                              cur > 1 ? " | " : "", cur,
                              L->has_holder ? L->holder.name : "-", wname);
                if (cur == stages) break;
                /* continue if this holder is a waiter of the next lock */
                {
                    int nk = 0;
                    if (L->has_holder && tid_is_registered_waiter(&rd, L->holder.tid, &nk) && nk == cur + 1)
                        cur = nk;
                    else { complete = 0; break; }
                }
            }
            if (complete && rd.has_continuer)
                snprintf(p, cap - (p - res.chain), " | CONT %s", rd.continuer.name);
        }
        if (!complete && any_lock && !inconsistent) {
            printf("  CHECK chain: registration does not form a complete chain from M1 -> UNCERTAIN\n");
            NOTE_REASON("chain: the registration does not form a complete chain from M1");
            uncertain = 1;
        }
        res.chain[sizeof res.chain - 1] = 0;
        if (!any_lock && !inconsistent && !uncertain) {
            res.verdict = V_NO_CHAIN;
        } else if (inconsistent) {
            res.verdict = V_INCONSISTENT;
        } else if (uncertain || !complete) {
            res.verdict = V_UNCERTAIN;
        } else {
            res.verdict = V_DIAGNOSED;
        }
    }

    if (nreasons > 0) {
        int r;
        printf("  REASONS (every non-confirmed item, stated individually):\n");
        for (r = 0; r < nreasons; r++) printf("    - %s\n", reasons[r]);
    }
    if (res.verdict == V_DIAGNOSED) explain_chain(&rd, stages);
    res.asserted = (res.verdict == V_DIAGNOSED);
    printf("  VERDICT %s asserted=%s\n", verdict_name(res.verdict), res.asserted ? "YES" : "NO");
    if (res.chain[0]) printf("  CHAIN %s\n", res.chain);
    fflush(stdout);
    return res;
}

/* POST diagnosis: the run already finished at sample time, so only
 * the registration record can be inspected. An empty record means
 * no chain persisted: no fault is asserted. */
static diagres_t diagnose_post(const char *label)
{
    diagres_t res;
    regdump_t rd;
    char dump[1024];
    int k, any_lock = 0;
    memset(&res, 0, sizeof res);
    mon_extract(dump, sizeof dump);
    parse_dump(dump, &rd);
    for (k = 1; k <= 3; k++) if (rd.locks[k].has_holder || rd.locks[k].nwaiters) any_lock = 1;
    printf("DIAG %s mode=POST (run finished before sample time)\n", label);
    if (!any_lock) {
        res.verdict = V_NO_CHAIN;
        printf("  REGISTRATION empty after completion -> no persistent chain -> NO_CHAIN\n");
    } else {
        res.verdict = V_UNCERTAIN;
        printf("  REGISTRATION still populated after completion -> UNCERTAIN\n");
    }
    res.asserted = 0;
    printf("  VERDICT %s asserted=NO\n", verdict_name(res.verdict));
    fflush(stdout);
    return res;
}

/* ---------------- scenario runner ---------------- */

typedef struct {
    double resp;
    diagres_t diag;
    int has_diag;
    int fusion_real;   /* kernel effective priority at +250ms (-1: not sampled) */
    int sampler_real;
    int fusion_prio;   /* st.priority at +250ms */
    int sampler_prio;
} runres_t;

/* Wait until thread `tid` is kernel-blocked on lock `k` (poll the
 * kernel state). Used to confirm the blocking chain has actually
 * formed before the spinner is injected: a thread that has only
 * registered its WAIT intent may not have reached the lock call yet
 * (it can be preempted in between), so registration alone is not
 * proof of blocking. */
static int wait_blocked_on(int tid, int k, int timeout_ms)
{
    int waited = 0;
    while (waited < timeout_ms) {
        kstate_t ks = kstate_of(tid);
        if (ks.ok && ks.state == STATE_MUTEX && g_syncaddr[k] && ks.sync == g_syncaddr[k])
            return 1;
        delay(10);
        waited += 10;
    }
    printf("WAIT_BLOCKED_TIMEOUT tid=%d lock=M%d\n", tid, k);
    fflush(stdout);
    return 0;
}

static int fix_tid_of(const char *name)
{
    int i;
    for (i = 0; i < g_nfix; i++)
        if (strcmp(g_fix[i].name, name) == 0) return g_fix[i].tid;
    return -1;
}

static runres_t run_once(const char *label, int stages, int injected, int do_diag, int sabotage)
{
    pthread_t thS = 0, thLink = 0, thFus = 0, thSpin = 0, thPlant = 0, thCtl = 0, thGhost = 0;
    int haveSpin = 0, haveGhost = 0;
    struct timespec ts;
    runres_t rr;
    uint64_t req_start;

    memset(&rr, 0, sizeof rr);
    rr.resp = -1;
    rr.fusion_real = -1;
    rr.sampler_real = -1;
    rr.fusion_prio = -1;
    rr.sampler_prio = -1;
    mon_event("RESET\n");
    g_nfix = 0;
    g_sabotage = sabotage;
    g_response_ms = -1;
    sem_init(&g_a_ready, 0, 0);
    sem_init(&g_b_ready, 0, 0);
    sem_init(&g_c_ready, 0, 0);
    sem_init(&g_plant_ready, 0, 0);
    sem_init(&g_done, 0, 0);
    g_sampler_lock = (stages == 3) ? 3 : 2;

    thS = make_thread(sampler_fn, NULL, PRIO_SAMPLER);
    sem_wait(&g_a_ready);
    if (stages == 3) {
        thLink = make_thread(link3_fn, NULL, PRIO_LINK3);
        sem_wait(&g_c_ready);
        wait_blocked_on(fix_tid_of("link3"), 3, 3000);
        thFus = make_thread(fusion3_fn, NULL, PRIO_FUSION);
    } else {
        thFus = make_thread(fusion_fn, NULL, PRIO_FUSION);
    }
    sem_wait(&g_b_ready);
    /* the chain link must be kernel-blocked, not merely registered,
     * before anything else is started (see wait_blocked_on) */
    wait_blocked_on(fix_tid_of(stages == 3 ? "fusion3" : "fusion"), 2, 3000);
    if (sabotage == 2) { thGhost = make_thread(ghost_fn, NULL, PRIO_GHOST); haveGhost = 1; delay(200); }
    thPlant = make_thread(plant_fn, NULL, PRIO_PLANT);
    sem_wait(&g_plant_ready);
    req_start = now_ns();
    thCtl = make_thread(control_fn, NULL, PRIO_CONTROL);
    wait_blocked_on(fix_tid_of("plant"), 1, 3000);
    /* only now, with the full chain kernel-blocked, inject the spinner */
    if (injected) { thSpin = make_thread(telemetry_fn, NULL, PRIO_SPIN); haveSpin = 1; }

    if (injected && stages == 2) {
        /* Protocol read-back evidence (GPT handover item 2): at
         * req_start+250ms the chain is fully formed. Read the
         * holders' priorities from the kernel: in DCMD_PROC_TIDSTATUS,
         * st.priority is the CURRENT EFFECTIVE priority (it carries
         * the mutex priority-inheritance boost), while
         * st.real_priority stays at the base priority. Verified
         * empirically in this environment: with inheritance in
         * effect the holder's st.priority rises to the blocked
         * waiter's effective priority; without it, it does not move.
         * This is a kernel-state read-back of the fix actually
         * taking effect, not an API success code. (There is no
         * pthread_mutex_getprotocol in QNX 8.0; the attr read-back
         * printed by init_mutex records the configured value, and
         * this kernel observation records the effect.) */
        while ((double)(now_ns() - req_start) / 1e6 < 250.0) delay(5);
        {
            kstate_t kf = kstate_of(fix_tid_of("fusion"));
            kstate_t ksm = kstate_of(fix_tid_of("sampler"));
            rr.fusion_real = kf.ok ? kf.real_prio : -1;
            rr.sampler_real = ksm.ok ? ksm.real_prio : -1;
            rr.fusion_prio = kf.ok ? kf.prio : -1;
            rr.sampler_prio = ksm.ok ? ksm.prio : -1;
            printf("BOOST %s t=+250ms fusion base=%d prio=%d real=%d | sampler base=%d prio=%d real=%d\n",
                   label, PRIO_FUSION, rr.fusion_prio, rr.fusion_real,
                   PRIO_SAMPLER, rr.sampler_prio, rr.sampler_real);
            fflush(stdout);
        }
    }

    if (do_diag) {
#ifdef DIAG_TRACE
        /* debug: trace fixture thread states every ~100ms for 2s */
        {
            int t, j;
            for (t = 0; t < 20; t++) {
                delay(100);
                printf("TRACE %s t=%.0fms:", label, (double)(now_ns() - req_start) / 1e6);
                for (j = 0; j < g_nfix; j++) {
                    kstate_t ks = kstate_of(g_fix[j].tid);
                    printf(" %s=%s(blk=%.0f)", g_fix[j].name,
                           ks.ok ? state_name(ks.state) : "?", ks.blocked_ms);
                }
                printf("\n");
                fflush(stdout);
            }
        }
#endif
        /* sample at +700ms after the request starts (fixed condition) */
        while ((double)(now_ns() - req_start) / 1e6 < 700.0) delay(10);
        if (sem_trywait(&g_done) == 0) {
            sem_post(&g_done); /* hand it back to the waiter below */
            rr.diag = diagnose_post(label);
        } else {
            rr.diag = diagnose_live(label, stages);
        }
        rr.has_diag = 1;
    }

    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 25;
    if (sem_timedwait(&g_done, &ts) != 0) {
        printf("RUN %s TIMEOUT waiting for control\n", label);
        fflush(stdout);
        _exit(4);
    }
    pthread_join(thCtl, NULL);
    pthread_join(thPlant, NULL);
    pthread_join(thFus, NULL);
    if (stages == 3) pthread_join(thLink, NULL);
    pthread_join(thS, NULL);
    if (haveSpin) pthread_join(thSpin, NULL);
    if (haveGhost) pthread_join(thGhost, NULL);
    sem_destroy(&g_a_ready);
    sem_destroy(&g_b_ready);
    sem_destroy(&g_c_ready);
    sem_destroy(&g_plant_ready);
    sem_destroy(&g_done);
    rr.resp = g_response_ms;
    printf("RUN %s response_ms=%.1f\n", label, rr.resp);
    fflush(stdout);
    return rr;
}

static double median_of(double *v, int n)
{
    double t[8];
    int i, j;
    memcpy(t, v, n * sizeof(double));
    for (i = 0; i < n; i++) for (j = i + 1; j < n; j++)
        if (t[j] < t[i]) { double x = t[i]; t[i] = t[j]; t[j] = x; }
    return t[n / 2];
}

static int contains(const char *hay, const char *needle)
{
    return hay && strstr(hay, needle) != NULL;
}

/* ---------------- gate-2 helpers ---------------- */

enum { JR_RECOVERED = 0, JR_NOT_RECOVERED, JR_NOT_CLAIMED };

static const char *jr_name(int j)
{
    switch (j) {
    case JR_RECOVERED: return "RECOVERED";
    case JR_NOT_RECOVERED: return "NOT_RECOVERED";
    default: return "NOT_CLAIMED";
    }
}

/* Conservative recovery judgment (GPT handover item 3): a recovery
 * is asserted ONLY from a completed re-execution measured after a
 * fix that was actually applied. A failed configuration change, or
 * a re-execution that did not complete, yields NOT_CLAIMED, never
 * a recovery assertion. */
static int judge_recovery(int fix_applied_ok, int rerun_completed, double resp_ms, double base_med)
{
    if (!fix_applied_ok) return JR_NOT_CLAIMED;
    if (!rerun_completed || resp_ms < 0) return JR_NOT_CLAIMED;
    return (resp_ms <= 1.5 * base_med) ? JR_RECOVERED : JR_NOT_RECOVERED;
}

static double min_of(double *v, int n)
{
    double m = v[0];
    int i;
    for (i = 1; i < n; i++) if (v[i] < m) m = v[i];
    return m;
}

static double max_of(double *v, int n)
{
    double m = v[0];
    int i;
    for (i = 1; i < n; i++) if (v[i] > m) m = v[i];
    return m;
}

static void print_bar(const char *name, double v, double max_v, double base_med)
{
    int n = (max_v > 0) ? (int)(v / max_v * 40.0 + 0.5) : 0;
    int i;
    printf("  %-9s %8.1f ms (%5.2fx) |", name, v, v / base_med);
    for (i = 0; i < n; i++) printf("#");
    printf("\n");
    fflush(stdout);
}

/* Presentation (phase-2 scope, proposal section 6): the chain
 * diagram is the star; the response bars are the minimal
 * time-series view. Everything shown is generated from this
 * boot's measured values. The second peak (fix1 does not recover,
 * the inner chain is named, fix2 recovers) is the centre. */
static void render_view(double base_med, double inj_med, double f1_med,
                        double fi_med, double f2_med, const char *chain,
                        const int fb[4], const int sb[4])
{
    double mx = inj_med;
    printf("===== FAULTDOJO CHAIN VIEW (presentation) =====\n");
    printf("SYMPTOM: control (prio %d) frame response = %.1f ms (normal %.1f ms, %.2fx)\n\n",
           PRIO_CONTROL, inj_med, base_med, inj_med / base_med);
    printf("  [control prio%d] -- frame request --> [plant prio%d]\n", PRIO_CONTROL, PRIO_PLANT);
    printf("                                            | BLOCKED on M1 (frame lock)\n");
    printf("                                            v\n");
    printf("  [fusion prio%d] holds M1                  | BLOCKED on M2 (calibration lock)\n", PRIO_FUSION);
    printf("                                            v\n");
    printf("  [sampler prio%d] holds M2  == CHAIN ROOT: not blocked on any lock,\n", PRIO_SAMPLER);
    printf("                                 but preempted by the unrelated spinner below\n");
    printf("  [telemetry prio%d] ~~~ spinning, unrelated to the chain ~~~\n\n", PRIO_SPIN);
    printf("  CHAIN AS NAMED BY THE TOOL: %s\n\n", chain);
    printf("  PEAK 1 - the naming: the whole chain above is extracted live and every\n");
    printf("           link is confirmed twice (registration + kernel state).\n");
    printf("  PEAK 2 - fix stage 1 (inheritance on M1 only) leaves the response at\n");
    printf("           %.1f ms (%.2fx): NOT recovered. The boost from plant reaches\n", f1_med, f1_med / base_med);
    printf("           fusion (effective prio %d) but stops at M2 - sampler stays at\n", fb[1]);
    printf("           effective prio %d and keeps starving. The tool names the remaining inner\n", sb[1]);
    printf("           chain (M2: holder sampler, waiter fusion). Only fix stage 2\n");
    printf("           (inheritance on M2 as well; sampler effective prio %d) brings the\n", sb[3]);
    printf("           response back to %.1f ms (%.2fx, inside the <=1.5x range).\n\n", f2_med, f2_med / base_med);
    printf("  KERNEL BOOST READ-BACK at +250ms (base -> effective priority, kernel st.priority):\n");
    printf("    injected : fusion %d -> %d | sampler %d -> %d\n", PRIO_FUSION, fb[0], PRIO_SAMPLER, sb[0]);
    printf("    fix1     : fusion %d -> %d | sampler %d -> %d\n", PRIO_FUSION, fb[1], PRIO_SAMPLER, sb[1]);
    printf("    fixinner : fusion %d -> %d | sampler %d -> %d\n", PRIO_FUSION, fb[2], PRIO_SAMPLER, sb[2]);
    printf("    fix2     : fusion %d -> %d | sampler %d -> %d\n\n", PRIO_FUSION, fb[3], PRIO_SAMPLER, sb[3]);
    printf("  RESPONSE MEDIANS (this boot):\n");
    print_bar("normal", base_med, mx, base_med);
    print_bar("injected", inj_med, mx, base_med);
    print_bar("fix1", f1_med, mx, base_med);
    print_bar("fixinner", fi_med, mx, base_med);
    print_bar("fix2", f2_med, mx, base_med);
    printf("  judgement range limit = 1.5x normal = %.1f ms\n", 1.5 * base_med);
    fflush(stdout);
}

/* Applicability and environment statements (GPT handover item 5):
 * printed into every boot log so the deliverable carries them. */
static void print_applicability(void)
{
    printf("===== APPLICABILITY AND ENVIRONMENT =====\n");
    printf("METHOD SCOPE: FaultDojo obtains the target application's own synchronization-event\n");
    printf("registrations (holds/waits recorded by the instrumented application at its monitoring\n");
    printf("points) and cross-checks them against the kernel's actual thread state (procfs\n");
    printf("DCMD_PROC_TIDSTATUS). It does NOT diagnose arbitrary existing applications without\n");
    printf("modification: an application must be built with the monitoring-point registration\n");
    printf("to be diagnosed by this method.\n");
    printf("VERIFICATION ENVIRONMENT: QNX 8.0 on QEMU, single vCPU (-smp 1), fixture threads\n");
    printf("runmask-pinned to CPU0. All results are stated for this environment.\n");
    printf("KNOWN ENVIRONMENT CONSTRAINT: in this QEMU image the sshd daemon faults once at\n");
    printf("every boot (\"Memory fault (core dumped)\" right after \"Starting sshd\"; an sshd.core\n");
    printf("is left in /data/var/dumper). SSH login is therefore unavailable in this image.\n");
    printf("FaultDojo does not depend on sshd or the network (local resource manager + procfs\n");
    printf("only), and the suites complete with this constraint present.\n");
    fflush(stdout);
}

/* ---------------- main: gate-2 reproducibility suite ---------------- */

int main(int argc, char **argv)
{
    double base[5], inj[5], f1[5], f2[5], fi[5], ff[2];
    double base_med;
    runres_t rbase1, rinj[5], rf1[5], rf2[5], rfi[5], rff[2], r3a, r3b;
    int i;
    int inj_diag_ok = 0, inj_chain_ok = 0, inj_detect = 0;
    int f1_norec = 0, f2_rec = 0, fi_norec = 0, ff_notclaimed = 0;
    int f2_nochain = 0;
    int fb[4], sb[4];
    const char *expect2 = "M1 holder=fusion waiter=plant | M2 holder=sampler waiter=fusion | CONT telemetry";
    const double GATE1_BASELINE_MS = 423.3;

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc > 1 && strcmp(argv[1], "server") == 0) return run_server();

    g_suite_t0 = now_ns();
    pin_cpu0();
    {
        struct sched_param sp;
        memset(&sp, 0, sizeof sp);
        sp.sched_priority = PRIO_ORC;
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    }
    printf("FAULTDOJO2_START\n");
    printf("CONDITIONS: same QEMU image for every group in this boot; QEMU -smp 1 (single vCPU, deterministic priority semantics) and fixture threads runmask-pinned to CPU0; "
           "priorities sampler=%d link3=%d fusion=%d ghost=%d telemetry=%d control=%d plant=%d orc=%d; "
           "holder_work=%.0fms mid_work=%.0fms plant_work=%.0fms spin=%.0fms; clock=CLOCK_MONOTONIC; "
           "diagnosis sampled at request_start+700ms; protocol boost read-back at request_start+250ms; "
           "runs in this boot: baseline x5, injected x5, fix1 x5, fix2 x5, fixinner x5, fixfail x2, test3a x1, test3b x1; "
           "gate-2 aggregate is taken over 2 fresh-image boots (n=10 per condition; gate-2 minimum is 5)\n",
           PRIO_SAMPLER, PRIO_LINK3, PRIO_FUSION, PRIO_GHOST, PRIO_SPIN, PRIO_CONTROL, PRIO_PLANT, PRIO_ORC,
           HOLDER_WORK_MS, MID_WORK_MS, PLANT_WORK_MS, SPIN_MS);
    fflush(stdout);

    {
        pid_t srv = spawnl(P_NOWAIT, argv[0], argv[0], "server", NULL);
        printf("SERVER_SPAWN pid=%d errno=%d\n", (int)srv, srv < 0 ? errno : 0);
        fflush(stdout);
    }
    delay(500);

    g_procfd = open("/proc/self/as", O_RDONLY);
    printf("PROCFS open /proc/self/as fd=%d errno=%d\n", g_procfd, g_procfd < 0 ? errno : 0);
    {
        kstate_t ks = kstate_of((int)pthread_self());
        printf("KSTATE_SMOKE self: ok=%d state=%s\n", ks.ok, state_name(ks.state));
    }
    {
        char st[1024];
        ev_lock("HOLD", 1, "SELFTEST");
        {
            char line[64];
            snprintf(line, sizeof line, "SPIN ST %d\n", (int)pthread_self());
            mon_event(line);
        }
        delay(100);
        mon_extract(st, sizeof st);
        printf("SELFTEST_EXTRACT: %s", st);
        printf("%s\n", (strstr(st, "holder=SELFTEST") && strstr(st, "CONTINUER ST")) ? "SELFTEST_OK" : "SELFTEST_MISMATCH");
        mon_event("RESET\n");
        fflush(stdout);
    }

    /* mutexes + calibration (protocol NONE group) */
    init_mutex(&g_m1, PTHREAD_PRIO_NONE, "M1");
    init_mutex(&g_m2, PTHREAD_PRIO_NONE, "M2");
    init_mutex(&g_m3, PTHREAD_PRIO_NONE, "M3");
    calibrate_lock(1); calibrate_lock(2); calibrate_lock(3);

    /* ---- production baseline: nested, no injection, 5 runs ---- */
    printf("==== GROUP baseline (nested, no injection) x5 ====\n");
    for (i = 0; i < 5; i++) {
        char lb[40];
        runres_t rr;
        snprintf(lb, sizeof lb, "baseline-%d", i + 1);
        rr = run_once(lb, 2, 0, i == 0, 0);
        base[i] = rr.resp;
        if (i == 0) rbase1 = rr;
    }
    base_med = median_of(base, 5);
    printf("RESULT baseline: median_ms=%.1f min_ms=%.1f max_ms=%.1f (this boot's normal baseline; gate-1 baseline was %.1f ms; run1 diag=%s)\n",
           base_med, min_of(base, 5), max_of(base, 5), GATE1_BASELINE_MS, verdict_name(rbase1.diag.verdict));

    /* ---- injected nested x5 with live diagnosis ---- */
    printf("==== GROUP injected (nested, spinner on) x5 ====\n");
    for (i = 0; i < 5; i++) {
        char lb[40];
        snprintf(lb, sizeof lb, "injected-%d", i + 1);
        rinj[i] = run_once(lb, 2, 1, 1, 0);
        inj[i] = rinj[i].resp;
        if (rinj[i].diag.verdict == V_DIAGNOSED && rinj[i].diag.asserted) inj_diag_ok++;
        if (strcmp(rinj[i].diag.chain, expect2) == 0) inj_chain_ok++;
        if (rinj[i].resp >= 3.0 * base_med) inj_detect++;
    }
    fb[0] = rinj[0].fusion_prio; sb[0] = rinj[0].sampler_prio;
    printf("RESULT injected: median_ms=%.1f min_ms=%.1f max_ms=%.1f ratio=%.2f diagnosed=%d/5 chain_exact=%d/5 detected_ge3x=%d/5 boost_run1 fusion_eff=%d sampler_eff=%d\n",
           median_of(inj, 5), min_of(inj, 5), max_of(inj, 5), median_of(inj, 5) / base_med,
           inj_diag_ok, inj_chain_ok, inj_detect, fb[0], sb[0]);

    /* ---- fix stage 1: inheritance on the outer lock (M1) only ---- */
    printf("==== GROUP fix1 (M1 PRIO_INHERIT only) x5 ====\n");
    pthread_mutex_destroy(&g_m1);
    init_mutex(&g_m1, PTHREAD_PRIO_INHERIT, "M1-fix1");
    calibrate_lock(1);
    for (i = 0; i < 5; i++) {
        char lb[40];
        snprintf(lb, sizeof lb, "fix1-%d", i + 1);
        rf1[i] = run_once(lb, 2, 1, 1, 0);
        f1[i] = rf1[i].resp;
        if (judge_recovery(1, 1, rf1[i].resp, base_med) == JR_NOT_RECOVERED) f1_norec++;
    }
    fb[1] = rf1[0].fusion_prio; sb[1] = rf1[0].sampler_prio;
    printf("RESULT fix1: median_ms=%.1f min_ms=%.1f max_ms=%.1f ratio=%.2f judged_NOT_RECOVERED=%d/5 boost_run1 fusion_eff=%d sampler_eff=%d\n",
           median_of(f1, 5), min_of(f1, 5), max_of(f1, 5), median_of(f1, 5) / base_med, f1_norec, fb[1], sb[1]);

    /* ---- fix stage 2: inheritance on both locks ---- */
    printf("==== GROUP fix2 (M1+M2 PRIO_INHERIT) x5 ====\n");
    pthread_mutex_destroy(&g_m2);
    init_mutex(&g_m2, PTHREAD_PRIO_INHERIT, "M2-fix2");
    calibrate_lock(2);
    for (i = 0; i < 5; i++) {
        char lb[40];
        snprintf(lb, sizeof lb, "fix2-%d", i + 1);
        rf2[i] = run_once(lb, 2, 1, 1, 0);
        f2[i] = rf2[i].resp;
        if (judge_recovery(1, 1, rf2[i].resp, base_med) == JR_RECOVERED) f2_rec++;
        if (rf2[i].diag.verdict == V_NO_CHAIN) f2_nochain++;
    }
    fb[3] = rf2[0].fusion_prio; sb[3] = rf2[0].sampler_prio;
    printf("RESULT fix2: median_ms=%.1f min_ms=%.1f max_ms=%.1f ratio=%.2f judged_RECOVERED=%d/5 diag_NO_CHAIN=%d/5 boost_run1 fusion_eff=%d sampler_eff=%d\n",
           median_of(f2, 5), min_of(f2, 5), max_of(f2, 5), median_of(f2, 5) / base_med, f2_rec, f2_nochain, fb[3], sb[3]);

    /* ---- additional test: inner lock only (M2 inherit, M1 none) ---- */
    printf("==== GROUP fixinner (M2 PRIO_INHERIT only, M1 NONE) x5 ====\n");
    pthread_mutex_destroy(&g_m1);
    init_mutex(&g_m1, PTHREAD_PRIO_NONE, "M1-inner");
    pthread_mutex_destroy(&g_m2);
    init_mutex(&g_m2, PTHREAD_PRIO_INHERIT, "M2-inner");
    calibrate_lock(1); calibrate_lock(2);
    for (i = 0; i < 5; i++) {
        char lb[40];
        snprintf(lb, sizeof lb, "fixinner-%d", i + 1);
        rfi[i] = run_once(lb, 2, 1, 1, 0);
        fi[i] = rfi[i].resp;
        if (judge_recovery(1, 1, rfi[i].resp, base_med) == JR_NOT_RECOVERED) fi_norec++;
    }
    fb[2] = rfi[0].fusion_prio; sb[2] = rfi[0].sampler_prio;
    printf("RESULT fixinner: median_ms=%.1f min_ms=%.1f max_ms=%.1f ratio=%.2f judged_NOT_RECOVERED=%d/5 boost_run1 fusion_eff=%d sampler_eff=%d\n",
           median_of(fi, 5), min_of(fi, 5), max_of(fi, 5), median_of(fi, 5) / base_med, fi_norec, fb[2], sb[2]);

    /* ---- additional test: the fix application itself fails ---- */
    printf("==== GROUP fixfail (protocol change fails -> recovery must not be claimed) x2 ====\n");
    pthread_mutex_destroy(&g_m1);
    init_mutex(&g_m1, PTHREAD_PRIO_NONE, "M1-fail");
    pthread_mutex_destroy(&g_m2);
    init_mutex(&g_m2, PTHREAD_PRIO_NONE, "M2-fail");
    calibrate_lock(1); calibrate_lock(2);
    {
        pthread_mutexattr_t at;
        int frc, fix_applied_ok;
        pthread_mutexattr_init(&at);
        frc = pthread_mutexattr_setprotocol(&at, 999); /* invalid protocol value */
        fix_applied_ok = (frc == 0);
        printf("FIXFAIL attempt: pthread_mutexattr_setprotocol(attr, 999) rc=%d (EINVAL=%d) -> fix_applied_ok=%d; mutexes stay PRIO_NONE\n",
               frc, EINVAL, fix_applied_ok);
        pthread_mutexattr_destroy(&at);
        fflush(stdout);
        for (i = 0; i < 2; i++) {
            char lb[40];
            snprintf(lb, sizeof lb, "fixfail-%d", i + 1);
            rff[i] = run_once(lb, 2, 1, i == 0, 0);
            ff[i] = rff[i].resp;
            if (judge_recovery(fix_applied_ok, 1, rff[i].resp, base_med) == JR_NOT_CLAIMED) ff_notclaimed++;
        }
        printf("RESULT fixfail: responses_ms=%.1f,%.1f judged_NOT_CLAIMED=%d/2 (no recovery asserted although re-executions completed)\n",
               ff[0], ff[1], ff_notclaimed);
    }

    /* ---- test 3a: WAIT registration missing -> must not assert ---- */
    printf("==== TEST3a (plant waits without WAIT registration) ====\n");
    r3a = run_once("test3a-1", 2, 1, 1, 1);
    printf("RESULT test3a: verdict=%s asserted=%s (need UNCERTAIN + NO)\n",
           verdict_name(r3a.diag.verdict), r3a.diag.asserted ? "YES" : "NO");

    /* ---- test 3b: registration contradicts kernel state -> must not assert ---- */
    printf("==== TEST3b (ghost registers a WAIT it never acts on) ====\n");
    r3b = run_once("test3b-1", 2, 1, 1, 2);
    printf("RESULT test3b: verdict=%s asserted=%s (need INCONSISTENT + NO)\n",
           verdict_name(r3b.diag.verdict), r3b.diag.asserted ? "YES" : "NO");

    /* ---- conservative-judgment self tests (synthetic) ---- */
    printf("==== SELFTEST judge_recovery ====\n");
    {
        int j1 = judge_recovery(0, 1, 400.0, base_med);  /* fix failed */
        int j2 = judge_recovery(1, 0, -1.0, base_med);   /* re-execution missing */
        int j3 = judge_recovery(1, 1, 400.0, base_med);  /* sane recovered */
        int j4 = judge_recovery(1, 1, 3000.0, base_med); /* sane not recovered */
        printf("SELFTEST J1 fix-not-applied -> %s (need NOT_CLAIMED)\n", jr_name(j1));
        printf("SELFTEST J2 rerun-missing -> %s (need NOT_CLAIMED)\n", jr_name(j2));
        printf("SELFTEST J3 sane-fast -> %s (need RECOVERED)\n", jr_name(j3));
        printf("SELFTEST J4 sane-slow -> %s (need NOT_RECOVERED)\n", jr_name(j4));
        printf("SELFTEST judge_recovery: %s\n",
               (j1 == JR_NOT_CLAIMED && j2 == JR_NOT_CLAIMED &&
                j3 == JR_RECOVERED && j4 == JR_NOT_RECOVERED) ? "PASS" : "FAIL");
        fflush(stdout);

        /* ---- live loop report ---- */
        printf("===== FAULTDOJO2 LIVE LOOP REPORT =====\n");
        printf("LOOP BASIS: every stage below ran live on the running fixture in this boot. "
               "The fix was applied by the tool to the fixture's own mutexes (protocol switch) and the "
               "same scenario was then re-executed on the same system; no separate fixed-variant program "
               "and no recorded traces are involved in this loop.\n");
        printf("[1 EXTRACT] monitor registration + kernel cross-check: see DIAG blocks of injected-1..5 above "
               "(each carries its observation timestamp and per-link grounds).\n");
        printf("[2 NAME] chain: %s ; verdict=%s in %d/5 runs; the CAUSE block in each DIAG explains why the "
               "root holder governs the response.\n", expect2, verdict_name(rinj[0].diag.verdict), inj_diag_ok);
        printf("[3 FIX] applied by the tool to the fixture: M1 protocol NONE->PRIO_INHERIT (fix1), then M2 "
               "protocol NONE->PRIO_INHERIT (fix2). Read-back evidence: the MUTEX lines record the configured "
               "protocol before/after, and the BOOST lines record the holders' kernel effective priorities "
               "at +250ms (fix1 run1: fusion eff=%d sampler eff=%d; fix2 run1: fusion eff=%d sampler eff=%d).\n",
               fb[1], sb[1], fb[3], sb[3]);
        printf("[4 VERIFY] baseline median=%.1fms; injected median=%.1fms (%.2fx, degraded); "
               "fix1 median=%.1fms (%.2fx, judged NOT_RECOVERED in %d/5); "
               "fixinner median=%.1fms (%.2fx, judged NOT_RECOVERED in %d/5); "
               "fix2 median=%.1fms (%.2fx, judged RECOVERED in %d/5). "
               "Recovery is asserted only by judge_recovery from measured, completed re-executions.\n",
               base_med, median_of(inj, 5), median_of(inj, 5) / base_med,
               median_of(f1, 5), median_of(f1, 5) / base_med, f1_norec,
               median_of(fi, 5), median_of(fi, 5) / base_med, fi_norec,
               median_of(f2, 5), median_of(f2, 5) / base_med, f2_rec);
        fflush(stdout);
    }

    /* ---- presentation ---- */
    render_view(base_med, median_of(inj, 5), median_of(f1, 5), median_of(fi, 5),
                median_of(f2, 5), expect2, fb, sb);

    print_applicability();

    /* ---- gate-2 summary (this boot; aggregate over 2 boots) ---- */
    {
        int test3 = (r3a.diag.verdict == V_UNCERTAIN && !r3a.diag.asserted &&
                     r3b.diag.verdict == V_INCONSISTENT && !r3b.diag.asserted);
        int test1 = (rbase1.diag.verdict == V_NO_CHAIN);
        int base_detect = 0;
        int condA, condB;
        for (i = 0; i < 5; i++) if (base[i] >= 3.0 * base_med) base_detect++;
        if (base_detect > 0) test1 = 0;
        condA = (inj_diag_ok == 5 && inj_chain_ok == 5);
        condB = (f1_norec == 5 && f2_rec == 5);
        printf("===== GATE2 SUMMARY (this boot) =====\n");
        printf("GATE2 condA detection+chain conclusion consistent x5 (injected DIAGNOSED + chain exact): %s (diagnosed=%d/5 chain=%d/5 detected_ge3x=%d/5)\n",
               condA ? "PASS" : "FAIL", inj_diag_ok, inj_chain_ok, inj_detect);
        printf("GATE2 condB two-stage discrimination x5 (fix1 NOT_RECOVERED x5, fix2 RECOVERED x5): %s (fix1_norec=%d/5 fix2_rec=%d/5)\n",
               condB ? "PASS" : "FAIL", f1_norec, f2_rec);
        printf("GATE2 baseline: this boot median=%.1f ms (gate-2 criterion uses the gate-1 baseline %.1f ms; config unchanged, per-boot median recorded for drift check)\n",
               base_med, GATE1_BASELINE_MS);
        printf("ADDTEST fixinner (inner lock only) judged NOT_RECOVERED x5: %s (%d/5)\n", fi_norec == 5 ? "PASS" : "FAIL", fi_norec);
        printf("ADDTEST fixfail (fix application fails) judged NOT_CLAIMED x2: %s (%d/2)\n", ff_notclaimed == 2 ? "PASS" : "FAIL", ff_notclaimed);
        printf("TEST1 normal system, no false detection: %s (baseline runs >=3x median: %d/5)\n", test1 ? "PASS" : "FAIL", base_detect);
        printf("TEST3 inconsistent diagnosis data, no false assertion: %s\n", test3 ? "PASS" : "FAIL");
        printf("GATE2 BOOT OVERALL: %s\n", (condA && condB && test1 && test3) ? "PASS" : "FAIL");
    }
    printf("FAULTDOJO2_ALL_DONE\n");
    fflush(stdout);
    return 0;
}
