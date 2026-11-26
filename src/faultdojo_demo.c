/* faultdojo_demo.c — FaultDojo presentation / exercise driver.
 *
 * Runs ONE full diagnostic loop on the bundled fixture, live:
 *   normal baseline -> fault injected -> the tool names the chain ->
 *   a fix is applied to ONE lock -> re-run (judged against the range)
 *   -> the tool names the remaining chain -> the next fix -> re-run
 *   -> recovery into the judged range is verified from the measured
 *      response (<= 1.5x the normal median), never asserted loosely.
 *
 * Modes:
 *   (default)  automatic: fixes are applied outermost-first.
 *   steps      exercise mode: at each fix step the operator is asked
 *              which lock should receive priority inheritance next.
 *              This is the mode the codelab walks through, and the
 *              mode used for the unseen transfer cases.
 *
 * Build-time configuration (used for the transfer cases):
 *   DEMO_STAGES        2 (default) or 3 — chain depth of the fixture.
 *   DEMO_TITLE         banner text.
 *   CASE_EXTRA_TASKS   n>0: spawn n unrelated low-priority background
 *                      tasks (changes the task count of the fixture).
 *
 * The diagnosis, extraction, fix and judgement machinery is the
 * gate-2 implementation itself (faultdojo2.c), included with its
 * suite main renamed out of the way. Nothing in this file re-implements
 * diagnosis: every number printed below the banners comes from a live
 * run_once() execution in this same boot.
 */

#ifndef DEMO_BASE
#define DEMO_BASE "faultdojo2.c"
#endif
#ifndef DEMO_STAGES
#define DEMO_STAGES 2
#endif
#ifndef DEMO_TITLE
#define DEMO_TITLE "FAULTDOJO DEMO - cause it, name it, fix it, prove it"
#endif
#ifndef CASE_EXTRA_TASKS
#define CASE_EXTRA_TASKS 0
#endif

#define main fd2_suite_main_unused
#include DEMO_BASE
#undef main

/* ---------------- extra unrelated background tasks (case variants) -- */

static void *bg_task_fn(void *arg)
{
    (void)arg;
    pin_cpu0();
    for (;;) {
        struct timespec ts;
        busy_ms(1.0);
        ts.tv_sec = 0; ts.tv_nsec = 200 * 1000 * 1000L;
        nanosleep(&ts, NULL);
    }
    return NULL;
}

/* ---------------- presentation helpers ---------------- */

static void print_diagram(int stages, double base_med, double inj_resp)
{
    printf("----- THE NAMED CHAIN (diagram) -----\n");
    printf("  SYMPTOM: control (prio %d) frame response = %.1f ms (normal %.1f ms, %.2fx)\n",
           PRIO_CONTROL, inj_resp, base_med, inj_resp / base_med);
    printf("  [control prio%d] -- frame request --> [plant prio%d]\n", PRIO_CONTROL, PRIO_PLANT);
    printf("                                          | BLOCKED on M1 (frame lock)\n");
    printf("                                          v\n");
    if (stages == 3) {
        printf("  [fusion3 prio%d] holds M1               | BLOCKED on M2\n", PRIO_FUSION);
        printf("                                          v\n");
        printf("  [link3 prio%d] holds M2                 | BLOCKED on M3\n", PRIO_LINK3);
        printf("                                          v\n");
    } else {
        printf("  [fusion prio%d] holds M1                | BLOCKED on M2 (calibration lock)\n", PRIO_FUSION);
        printf("                                          v\n");
    }
    printf("  [sampler prio%d] holds M%d  == CHAIN ROOT: not blocked on any lock,\n",
           PRIO_SAMPLER, stages);
    printf("                                 but preempted by the unrelated spinner below\n");
    printf("  [telemetry prio%d] ~~~ spinning, unrelated to the chain ~~~\n", PRIO_SPIN);
    fflush(stdout);
}

static int ask_lock(const int *remaining, int nrem)
{
    char buf[64];
    int t;
    for (t = 0; t < 3; t++) {
        int i;
        printf("  Your call: which lock should receive priority inheritance next?\n  Remaining:");
        for (i = 0; i < nrem; i++) printf(" M%d", remaining[i]);
        printf("\n  Type a lock (e.g. M%d) and press Enter: ", remaining[0]);
        fflush(stdout);
        if (!fgets(buf, sizeof buf, stdin)) return remaining[0];
        for (i = 0; i < nrem; i++) {
            char want[8];
            snprintf(want, sizeof want, "M%d", remaining[i]);
            if (strstr(buf, want) || atoi(buf) == remaining[i]) return remaining[i];
        }
        printf("  (not a remaining lock - try again)\n");
        fflush(stdout);
    }
    return remaining[0];
}

/* ---------------- demo / exercise main ---------------- */

int main(int argc, char **argv)
{
    /* the monitor server is this same binary re-invoked with "server";
     * its entry lives in the included gate-2 implementation */
    if (argc > 1 && strcmp(argv[1], "server") == 0) return run_server();
    int steps = (argc > 1 && strcmp(argv[1], "steps") == 0);
    const int stages = DEMO_STAGES;
    double base[3], base_med, inj_resp;
    double fix_resp[3];
    int fix_lock[3], nfix = 0;
    runres_t rr;
    int i, k;
    int applied[4] = { 0, 0, 0, 0 };
    int recovered = 0;

    setvbuf(stdout, NULL, _IOLBF, 0);
    g_suite_t0 = now_ns();
    pin_cpu0();
    {
        struct sched_param sp;
        memset(&sp, 0, sizeof sp);
        sp.sched_priority = PRIO_ORC;
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    }

    printf("===== %s =====\n", DEMO_TITLE);
    printf("MODE: %s | chain stages=%d | priorities sampler=%d link3=%d fusion=%d telemetry=%d control=%d plant=%d\n",
           steps ? "steps (operator chooses each fix)" : "automatic (outermost lock first)",
           stages, PRIO_SAMPLER, PRIO_LINK3, PRIO_FUSION, PRIO_SPIN, PRIO_CONTROL, PRIO_PLANT);
    printf("The fixture is a small message-passing real-time system. Its frame\n");
    printf("response is measured live in this boot; nothing below is precomputed.\n\n");
    fflush(stdout);

    {
        pid_t srv = spawnl(P_NOWAIT, argv[0], argv[0], "server", NULL);
        printf("MONITOR server spawn pid=%d\n", (int)srv);
        fflush(stdout);
    }
    delay(500);
    g_procfd = open("/proc/self/as", O_RDONLY);
    printf("PROCFS open /proc/self/as fd=%d\n\n", g_procfd);
    fflush(stdout);

#if CASE_EXTRA_TASKS > 0
    for (i = 0; i < CASE_EXTRA_TASKS; i++)
        make_thread(bg_task_fn, NULL, 5);
    printf("EXTRA background tasks running: %d (unrelated to the chain)\n\n", CASE_EXTRA_TASKS);
    fflush(stdout);
#endif

    init_mutex(&g_m1, PTHREAD_PRIO_NONE, "M1");
    init_mutex(&g_m2, PTHREAD_PRIO_NONE, "M2");
    init_mutex(&g_m3, PTHREAD_PRIO_NONE, "M3");
    calibrate_lock(1); calibrate_lock(2); calibrate_lock(3);

    /* ---- step 0: the normal system ---- */
    printf("===== STEP 0: NORMAL SYSTEM (no fault injected) =====\n");
    for (i = 0; i < 3; i++) {
        char lb[40];
        snprintf(lb, sizeof lb, "normal-%d", i + 1);
        rr = run_once(lb, stages, 0, i == 0, 0);
        base[i] = rr.resp;
    }
    base_med = median_of(base, 3);
    printf("NORMAL: median response = %.1f ms (runs %.1f / %.1f / %.1f)\n", base_med, base[0], base[1], base[2]);
    printf("JUDGEMENT RANGE for every recovery claim below: response <= %.1f ms\n", 1.5 * base_med);
    printf("(1.5x the normal median, measured in this boot. A fix counts as\n");
    printf("recovery only when a re-run lands inside this range.)\n\n");
    fflush(stdout);

    /* ---- step 1: inject and name ---- */
    printf("===== STEP 1: FAULT INJECTED (locks without inheritance + unrelated spinner) =====\n");
    rr = run_once("injected", stages, 1, 1, 0);
    inj_resp = rr.resp;
    printf("\nFIRST NAMING (the tool's own words, from the diagnosis above):\n  %s\n\n", rr.diag.chain);
    print_diagram(stages, base_med, inj_resp);
    printf("\nEvery link was confirmed twice: the application's monitoring-point\n");
    printf("registrations AND the kernel's actual thread state (see CHECK lines).\n\n");
    fflush(stdout);

    /* ---- steps 2..: fix one lock at a time, re-run, judge ---- */
    while (!recovered) {
        int remaining[3], nrem = 0, chosen;
        char lb[40];
        int j;
        for (k = 1; k <= stages; k++) if (!applied[k]) remaining[nrem++] = k;
        if (nrem == 0) break;
        chosen = steps ? ask_lock(remaining, nrem) : remaining[0];

        printf("===== FIX STEP %d: priority inheritance -> M%d ONLY =====\n", nfix + 1, chosen);
        printf("Applied to lock M%d. Locks still WITHOUT inheritance:", chosen);
        for (i = 0; i < nrem; i++) if (remaining[i] != chosen) printf(" M%d", remaining[i]);
        if (nrem == 1) printf(" (none)");
        printf("\n");
        if (nrem > 1)
            printf("NOTE: this fix covers ONE link of a %d-link chain. The diagnosis\n"
                   "shows a separate remaining chain beyond this lock. Watch whether\n"
                   "the re-run returns inside the judgement range - or not.\n", stages);
        fflush(stdout);

        pthread_mutex_destroy(lockptr(chosen));
        {
            char nm[16];
            snprintf(nm, sizeof nm, "M%d-fix", chosen);
            init_mutex(lockptr(chosen), PTHREAD_PRIO_INHERIT, nm);
        }
        calibrate_lock(chosen);
        applied[chosen] = 1;

        snprintf(lb, sizeof lb, "fix-M%d", chosen);
        rr = run_once(lb, stages, 1, 1, 0);
        j = judge_recovery(1, 1, rr.resp, base_med);
        fix_resp[nfix] = rr.resp;
        fix_lock[nfix] = chosen;
        nfix++;
        if (j == JR_RECOVERED) {
            recovered = 1;
            printf("VERDICT after fix M%d: response %.1f ms (%.2fx normal, range limit %.1f ms)\n"
                   "  -> RECOVERED INTO THE JUDGED RANGE (<= 1.5x normal)\n\n",
                   chosen, rr.resp, rr.resp / base_med, 1.5 * base_med);
        } else {
            printf("VERDICT after fix M%d: response %.1f ms (%.2fx normal, range limit %.1f ms)\n"
                   "  -> NOT RECOVERED (still outside the judged range)\n",
                   chosen, rr.resp, rr.resp / base_med, 1.5 * base_med);
            if (nrem > 1) {
                printf("The fix itself worked - the kernel read-back in the BOOST line shows\n"
                       "the boost travelling and stopping where inheritance ends. What\n"
                       "remains is a SEPARATE chain, and the tool names it again:\n");
                printf("NAMING #%d (remaining chain): %s\n\n", nfix + 1, rr.diag.chain);
            } else {
                printf("\n");
            }
        }
        fflush(stdout);
    }

    /* ---- summary ---- */
    printf("===== SUMMARY (measured in this boot) =====\n");
    {
        double mx = inj_resp;
        print_bar("normal", base_med, mx, base_med);
        print_bar("injected", inj_resp, mx, base_med);
        for (i = 0; i < nfix; i++) {
            char nm[16];
            snprintf(nm, sizeof nm, "fix-M%d", fix_lock[i]);
            print_bar(nm, fix_resp[i], mx, base_med);
        }
        printf("  judgement range limit = 1.5x normal = %.1f ms\n", 1.5 * base_med);
        printf("FINAL: %s\n", recovered
               ? "the loop closed - the named fix brought the response back inside the judged range"
               : "NOT RECOVERED even after all fixes (recorded honestly)");
    }
    printf("\n");
    print_applicability();
    printf("FAULTDOJO DEMO END final=%s\n", recovered ? "RECOVERED_INTO_JUDGED_RANGE" : "NOT_RECOVERED");
    fflush(stdout);
    return recovered ? 0 : 5;
}
