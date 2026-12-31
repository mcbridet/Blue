/*
 * Multiprocessing Services as NanoKernel 2 provides them, for ROM files with
 * parcels, which start them themselves: calls through `sc` (or kernel
 * call 8) with their number in r0, arguments from r3 and results in r3 (a
 * status) and the registers after it. There's one processor. Mac OS runs
 * as the blue task (in the blue process); calls are added as Mac OS makes
 * them.
 *
 * Scheduling follows NanoKernel 2's: the ready task of the most urgent
 * priority runs (critical, latency-protected, nominal, idle), first come
 * first served; a task that's preempted or yields goes to the back. A
 * task that's woken is latency-protected, and so runs before nominal ones
 * (the blue task's priority); the blue task is critical once an interrupt
 * is posted to it, and while its 68k interrupts are masked. Each runs for
 * a time slice, its weight's share of its priority's "time cake" (1 ms for
 * critical, 8 times longer for each priority after): then a critical or
 * latency-protected task becomes nominal, and tasks of its priority get
 * their turn. A task that waits blocks with its PC on the `sc`, and makes
 * the call again once woken: what it waited for is there then, or the call
 * returns the status it was woken with (a timeout, a deletion, a semaphore
 * handed over). The blue task never blocks: it polls, which yields, or
 * naps, while tasks run. Time is the guest timebase: timeouts, delays,
 * timers and time slices end at timebase values, checked by mp_tick().
 *
 * Setting an event group that MPSetSWIEvent marked raises a 68k software
 * interrupt in the blue task, as NanoKernel 2 does: the group goes in the
 * emulator's table (in its data page) at the interrupt's level, and the
 * highest level waiting in its context block, which the emulator takes
 * once its 68k interrupt mask is below it; nk.c posts it as it does
 * external interrupts. The 68k handler's MPWaitForEvent on the group
 * takes it out again.
 *
 * Objects have NanoKernel 2's opaque IDs (a slot number << 16 | the count
 * of the slot's uses), and its classes. After the reverse-engineered
 * NanoKernel 2 (github.com/elliotnunn/powermac-rom).
 */
#ifndef BLUE_MP_H
#define BLUE_MP_H

#include <stdbool.h>
#include <stdint.h>

#include "mem.h"
#include "ppc.h"

enum mp_class {
	MP_FREE, MP_PROCESS, MP_TASK, MP_TIMER, MP_QUEUE, MP_SEMAPHORE, MP_CRITICAL_REGION, MP_CPU,
	MP_ADDRESS_SPACE, MP_EVENT_GROUP, MP_COHERENCE_GROUP, MP_AREA, MP_NOTIFICATION, MP_CONSOLE_LOG,
};

/* Status codes */
#define MP_NO_ERR 0
#define MP_UNIMPLEMENTED (-4)                   /* (NanoKernel 2's for calls it doesn't have) */
#define MP_PARAM_ERR (-50)
#define MP_INVALID_ID_ERR (-29299)
#define MP_INSUFFICIENT_RESOURCES_ERR (-29298)
#define MP_TASK_ABORTED_ERR (-29297)
#define MP_TIMEOUT_ERR (-29296)
#define MP_DELETED_ERR (-29295)
#define MP_BLUE_BLOCKING_ERR (-29293)           /* the blue task may not wait: it spins instead */
#define MP_NO_CPU_PLUGIN_ERR (-29286)           /* MPCpuPlugin: none is registered */
#define MP_CPU_PLUGIN_SELECTOR_ERR (-29287)     /* ... it has no such routine */
#define MP_CPU_PLUGIN_FAULT_ERR (-29285)        /* ... it took an exception */

#define MP_MAX_OBJECTS 1024u
#define MP_MAX_MESSAGES 256u
#define MP_MAX_TASKS 64u
#define MP_MAX_PAGES (1u << (30 - MEM_PAGE_SHIFT))      /* (in the paged area, Mac OS's RAM: 1 GB) */

/* An area's access, its PTEConfig as NanoKernel 2 makes it from the page map's attributes */
#define MP_AREA_READ_WRITE 7u
#define MP_AREA_READ_ONLY 5u
#define MP_AREA_IO 0xA0u                /* (with one of those: cache-inhibited and guarded) */

enum mp_task_state {
	MP_TASK_NEW,            /* made, not started yet */
	MP_TASK_READY,          /* waiting for the processor */
	MP_TASK_RUNNING,
	MP_TASK_BLOCKED,        /* waiting in a call, its PC on the `sc`: it makes the call again when it runs; the blue task napping */
	MP_TASK_TERMINATED,     /* until deleted */
};

enum mp_priority { MP_CRITICAL, MP_LATENCY_PROTECTED, MP_NOMINAL, MP_IDLE };
#define MP_AS_IS 4u                     /* (for mp_next() and mp_tick(): the blue task's priority stays) */

/* A task's registers while it's off the processor */
struct mp_regs {
	uint32_t gpr[32];
	uint64_t fpr[32];
	uint32_t cr, xer, lr, ctr, pc, fpscr;
	struct vmx_saved vectors;
};

struct mp_notify {
	uint32_t queue, word[3], event, flags, sem;
};

struct mp_object {
	uint8_t class;
	uint16_t uses;
	uint32_t process;                       /* the process it belongs to: the one that made it (a task's own) */
	union {
		struct {
			uint32_t label;                 /* a word for Multiprocessing Services (call 63 sets it) */
			uint32_t exceptions;            /* a queue for its exceptions */
			uint32_t name, options, weight;
			uint32_t queue, message[3];     /* its termination message, and where it goes */
			uint32_t waiting;               /* blocked: the queue, semaphore, event group or critical region (0: none, a delay) */
			uint32_t since;                 /* ... from this (mp->queued then: the first to block is woken first) */
			uint64_t deadline;              /* ... until this timebase value: its timeout, its delay's end (UINT64_MAX: none) */
			int32_t resume;                 /* the status the call it makes again returns (BLOCKED: it makes it) */
			uint8_t state, priority;
			uint8_t regs;                   /* its entry in mp->task */
		} task;
		struct { struct mp_notify notify; uint64_t time; uint32_t since; bool armed, keep; } timer;    /* (notify: what firing does; since: mp->queued as it was armed) */
		struct { uint32_t reserve; } queue;
		struct { uint32_t value, max; } sem;
		struct { uint32_t depth, owner, key; } region;  /* (owner: the task in it; key: its process, as it entered) */
		struct { uint32_t flags, swi; } event;          /* (swi: 0, or 0x10 | the 68k software interrupt it raises) */
		struct mp_notify note;                          /* what causing it does */
		struct { uint32_t base, length, pte_config, provider, provider_misc; bool paged; } area;      /* (provider: a notification for its page faults) */
		struct { uint32_t space; bool terminated; } proc;
	};
};

struct mp_message {
	uint32_t queue, word[3];
};

struct mp {
	struct mp_object obj[MP_MAX_OBJECTS];
	unsigned slots;                 /* slots used so far */
	struct mp_message msg[MP_MAX_MESSAGES];         /* waiting on all the queues, oldest first */
	unsigned messages;
	uint32_t blue_process, blue_task, page_queue, space;
	uint32_t coherence_group, cpu;  /* the machine's, and its one processor */
	uint32_t debugger;              /* a queue for tasks' exceptions (call 59), or 0 */
	uint8_t *emulator_data;         /* the 68k emulator's data page (EmulatorData), where software interrupts go, or NULL */
	uint32_t ecb;                   /* ... and its context block's offset in it */
	bool swi;                       /* a software interrupt is to be posted to the blue task's emulator (see nk.c) */
	struct { uint32_t id; struct mp_regs regs; } task[MP_MAX_TASKS];        /* (id 0: a free entry) */
	unsigned tasks;                 /* tasks there are (NanoKernelInfo's count) */
	uint32_t ready[MP_MAX_TASKS];   /* tasks that are ready, in the order they came (the running one isn't) */
	unsigned readies;
	uint32_t current;               /* the task on the processor */
	bool yield;                     /* ... may have to give it up (see mp_next()) */
	uint64_t slice_end;             /* ... until this timebase value, its time slice */
	uint64_t next_tb;               /* mp_tick() is due at this timebase value */
	uint32_t queued;                /* tasks blocked and timers armed so far (their order, for those due at once) */
	uint32_t polled;                /* the object the blue task last polled; UINT32_MAX: it has become available since */
	uint64_t cake[4];               /* each priority's time to share, in timebase ticks */
	uint32_t tb_hz;                 /* the timebase's rate */
	uint32_t free_pages;            /* the system's free page list: pages the kernel has to spare (see nk.c) */
	uint32_t ager;                  /* the page ager's notification, for when they run short (call 82), or 0 */
	uint16_t age[MP_MAX_PAGES];     /* the paged area's pages' ages (see call 93): 0x8000 held, else time since it was last used */
	uint32_t task_return;           /* where a new task's entry point returns to: it ends there (nk.c sees to it) */
	struct { uint32_t base, size, desc, routines; } plugin;        /* the CPU plugin (call 2: see nk.c), or desc 0 */
	bool log;
};

/*
 * Makes the objects a NanoKernel 2 has at startup, in its order: the blue
 * process (ID 1), the machine's coherence group and its processor, the
 * address space (its areas follow), the page queue and the blue task (on
 * the processor). `tb_hz` is the timebase's rate.
 */
void mp_init(struct mp *mp, uint32_t tb_hz);

/*
 * Adds an area of the address space (startup's, from the page map), with
 * its access (MP_AREA_*): contiguous, or `paged` (Mac OS's RAM, the only
 * one); returns its ID, or 0 if it overlaps one.
 */
uint32_t mp_add_area(struct mp *mp, uint32_t base, uint32_t length, uint32_t access, bool paged);

uint32_t mp_make(struct mp *mp, enum mp_class class);
struct mp_object *mp_lookup(struct mp *mp, uint32_t id, enum mp_class class);

/*
 * Does call r0 for the current task; returns false if it isn't implemented
 * (nothing changed). If the task blocks, r3 is left as it was, and the
 * call is to be made again (from the `sc`) when it next runs.
 */
bool mp_call(struct mp *mp, struct ppc_cpu *cpu, struct mem *mem);

/* Ends a task other than the blue one as MPTerminateTask (call 9) does, its result in its message's third word. */
int32_t mp_terminate(struct mp *mp, uint32_t task, uint32_t result);

/*
 * The task to run next, once mp->yield is set (NanoKernel 2's SchEval):
 * the current one, if it's still running and no ready one is more urgent;
 * else the most urgent ready one; else (all the others blocked) the blue
 * task, whose nap then ends. The blue task, if current and not napping,
 * first takes the priority `boost` (MP_AS_IS: none), what its 68k
 * interrupt mask calls for (NanoKernel 2's SchFiddlePriorityShifty: see
 * nk.c).
 */
uint32_t mp_next(struct mp *mp, unsigned boost);

/*
 * Makes `task` (mp_next()'s) the current task, once its registers are on
 * the processor, and starts its time slice at `now`: a new one, unless
 * it's the current task, still running at nominal or idle priority. The
 * one before, if it was still running, goes to the back of the ready
 * queue.
 */
void mp_switch(struct mp *mp, uint32_t task, uint64_t now);

/* Whether a task other than the blue one is ready. */
bool mp_ready(const struct mp *mp);

/* A task's saved registers. */
struct mp_regs *mp_regs(struct mp *mp, uint32_t task);

/* An interrupt has been posted to the blue task: it's critical, and runs next. */
void mp_interrupt(struct mp *mp, uint64_t now);

/*
 * The blue task (running) naps until `until` (UINT64_MAX: an interrupt):
 * MP_NAP_SKIPPED, it doesn't, as what it last polled has become available
 * since; MP_NAP_IDLE, there's nothing else to run; MP_NAP_YIELDED, it's
 * blocked, and tasks that are ready run meanwhile.
 */
enum mp_nap { MP_NAP_SKIPPED, MP_NAP_IDLE, MP_NAP_YIELDED };
enum mp_nap mp_nap(struct mp *mp, uint64_t until);

/* Whether the blue task is napping (and not current, unless mp_next() has just chosen it), until its deadline. */
bool mp_napping(const struct mp *mp);

/* Whether mp_tick() has something to do by `now`. */
static inline bool mp_due(const struct mp *mp, uint64_t now)
{
	return now >= mp->next_tb;
}

/*
 * Whether by `now` the current task's time slice ends, or a timer,
 * timeout, delay or nap (NanoKernel 2's decrementer fires); else mp_tick()
 * only works out when it next has something to do.
 */
bool mp_fires(const struct mp *mp, uint64_t now);

/*
 * Ends what ends by `now`: the current task's time slice (a critical or
 * latency-protected task becomes nominal, and tasks as urgent get their
 * turn); then timers, timeouts, delays and the blue task's nap, earliest
 * first (a timer fires, notifying as set; a wait times out, its call
 * returning kMPTimeoutErr; a task that delayed, latency-protected, carries
 * on). Sets mp->yield if that may change the task to run. Not while the
 * blue task runs with its 68k interrupts masked (`boost` MP_CRITICAL):
 * NanoKernel 2's decrementer then only comes back a critical time slice
 * later.
 */
void mp_tick(struct mp *mp, uint64_t now, unsigned boost);

/* The earliest a timer, timeout, delay or nap ends (UINT64_MAX: none). */
uint64_t mp_next_due(const struct mp *mp);

#endif
