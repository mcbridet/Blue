#include <string.h>

#include "../src/mp.h"
#include "test.h"

#define TB_HZ 16600000u

static struct mp mp;
static struct ppc_cpu cpu;

/* Makes call n with r3 up from `args`; returns r3. */
static int32_t call(unsigned n, unsigned count, const uint32_t *args)
{
	cpu.gpr[0] = n;
	memcpy(&cpu.gpr[3], args, count * sizeof args[0]);
	CHECK(mp_call(&mp, &cpu, NULL));
	return (int32_t)cpu.gpr[3];
}

/* Puts mp_next()'s choice on the processor at timebase `now`; returns it. */
static uint32_t schedule(uint64_t now)
{
	uint32_t next = mp_next(&mp, MP_AS_IS);
	mp_switch(&mp, next, now);
	return next;
}

static uint8_t state(uint32_t task)
{
	return mp_lookup(&mp, task, MP_TASK)->task.state;
}

static uint8_t priority(uint32_t task)
{
	return mp_lookup(&mp, task, MP_TASK)->task.priority;
}

/* Makes and starts a task (termination queue `queue`); returns its ID. */
static uint32_t start_task(uint32_t queue)
{
	uint32_t create[] = { mp.blue_process, queue, 0, 0x64218, 0x35520, 0xFFCE03A0u, 0x35208 };
	CHECK_EQ(call(7, 7, create), MP_NO_ERR);
	uint32_t task = cpu.gpr[10];
	uint32_t start[] = { task, 0x74657374, 0x64218, 0x11, 0x22, 0x64218, 0x63E18 };
	CHECK_EQ(call(8, 7, start), MP_NO_ERR);
	return task;
}

/* Creating, starting, ending and deleting tasks */
static void test_tasks(void)
{
	mp_init(&mp, TB_HZ);
	mp.task_return = 0x68FFE000u;
	uint32_t blue = mp.blue_task;
	CHECK_EQ(mp.current, blue);
	CHECK_EQ(mp.tasks, 2);          /* (the idle task too) */
	CHECK_EQ(mp_next(&mp, MP_AS_IS), blue);

	CHECK_EQ(call(15, 0, NULL), MP_NO_ERR);         /* the termination queue */
	uint32_t queue = cpu.gpr[4];

	/* creating: (process, termination queue, options, label, r12, entry, r2) -> r10 */
	uint32_t bad[] = { mp.blue_process, queue, 1, 0, 0, 0, 0 };
	CHECK_EQ(call(7, 7, bad), MP_INSUFFICIENT_RESOURCES_ERR);
	bad[0] = queue;
	bad[2] = 0;
	CHECK_EQ(call(7, 7, bad), MP_INVALID_ID_ERR);
	uint32_t create[] = { mp.blue_process, queue, 0, 0x64218, 0x35520, 0xFFCE03A0u, 0x35208 };
	CHECK_EQ(call(7, 7, create), MP_NO_ERR);
	uint32_t task = cpu.gpr[10];
	CHECK_EQ(mp.tasks, 3);
	struct mp_regs *regs = mp_regs(&mp, task);
	CHECK(regs != NULL);
	CHECK_EQ(regs->pc, 0xFFCE03A0u);
	CHECK_EQ(regs->gpr[2], 0x35208);
	CHECK_EQ(regs->gpr[12], 0x35520);
	CHECK_EQ(regs->lr, mp.task_return);
	CHECK(!mp_ready(&mp));

	/* starting: (task, name, its r3, termination message words, its r1, its stack's end); it doesn't preempt the blue task */
	uint32_t start[] = { task, 0x64657468, 0x64218, 0x11, 0x22, 0x64218, 0x63E18 };
	CHECK_EQ(call(8, 7, start), MP_NO_ERR);
	CHECK_EQ(regs->gpr[3], 0x64218);
	CHECK_EQ(regs->gpr[1], 0x64218);
	CHECK(mp_ready(&mp));
	CHECK_EQ(priority(task), MP_NOMINAL);
	CHECK_EQ(mp_next(&mp, MP_AS_IS), blue);
	CHECK_EQ(call(8, 7, start), MP_INSUFFICIENT_RESOURCES_ERR);

	/* the blue task polls: it doesn't block, and yields */
	uint32_t wait[] = { queue, 0, 0, 0, 0x7FFFFFFF };
	CHECK_EQ(call(18, 5, wait), MP_BLUE_BLOCKING_ERR);
	CHECK(mp.yield);
	CHECK_EQ(schedule(0), task);
	CHECK(!mp.yield);
	CHECK_EQ(mp.current, task);
	CHECK(!mp_ready(&mp));
	CHECK_EQ(state(blue), MP_TASK_READY);

	uint32_t none[] = { 0 };
	CHECK_EQ(call(11, 1, none), 0);
	CHECK_EQ(call(12, 0, NULL), task);
	CHECK_EQ(cpu.gpr[4], 0x64218);

	/* the task blocks: r3 stays, and the call is made again later */
	cpu.gpr[0] = 18;
	cpu.gpr[3] = queue;
	cpu.gpr[7] = 0x7FFFFFFF;
	CHECK(mp_call(&mp, &cpu, NULL));
	CHECK_EQ(cpu.gpr[3], queue);
	CHECK(mp.yield);
	CHECK_EQ(state(task), MP_TASK_BLOCKED);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(state(task), MP_TASK_BLOCKED);

	/* terminating it sends its message, with the result, to the queue */
	uint32_t term[] = { task, 0x1234 };
	CHECK_EQ(call(10, 1, term), MP_INSUFFICIENT_RESOURCES_ERR);    /* (not terminated yet) */
	CHECK_EQ(call(9, 2, term), MP_NO_ERR);
	CHECK_EQ(call(9, 2, term), MP_INSUFFICIENT_RESOURCES_ERR);
	CHECK(!mp_ready(&mp));
	CHECK_EQ(call(18, 5, wait), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], 0x11);
	CHECK_EQ(cpu.gpr[5], 0x22);
	CHECK_EQ(cpu.gpr[6], 0x1234);
	CHECK_EQ(call(10, 1, term), MP_NO_ERR);
	CHECK_EQ(mp.tasks, 2);
	CHECK(mp_regs(&mp, task) == NULL);

	/* a task that ends itself gives up the processor */
	task = start_task(queue);
	CHECK_EQ(call(13, 1, none), 0);         /* (MPYield: the blue task to the back) */
	CHECK_EQ(schedule(0), task);
	term[0] = task;
	CHECK_EQ(call(9, 2, term), MP_NO_ERR);
	CHECK(mp.yield);
	CHECK_EQ(state(task), MP_TASK_TERMINATED);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(call(18, 5, wait), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[6], 0x1234);

	/* one that never started can end too; the blue task can't */
	CHECK_EQ(call(7, 7, create), MP_NO_ERR);
	CHECK_EQ(mp_terminate(&mp, cpu.gpr[10], 0x55), MP_NO_ERR);
	CHECK_EQ(call(18, 5, wait), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], 0);
	CHECK_EQ(cpu.gpr[6], 0x55);
	CHECK_EQ(mp_terminate(&mp, blue, 0), MP_INSUFFICIENT_RESOURCES_ERR);
	CHECK(!mp.yield);
}

/* Waits block tasks; what they wait for wakes them, latency-protected, ahead of the blue task */
static void test_waking(void)
{
	mp_init(&mp, TB_HZ);
	uint32_t blue = mp.blue_task;
	CHECK_EQ(call(15, 0, NULL), MP_NO_ERR);
	uint32_t queue = cpu.gpr[4];
	uint32_t task = start_task(queue);
	uint32_t yield[] = { 0 };
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(0), task);

	/* a queue: the message wakes the task, which takes it when it makes its call again */
	uint32_t wait[] = { queue, 0, 0, 0, 0x7FFFFFFF };
	CHECK_EQ(call(18, 5, wait), (int32_t)queue);
	CHECK_EQ(state(task), MP_TASK_BLOCKED);
	CHECK_EQ(schedule(0), blue);
	uint32_t notify[] = { queue, 1, 2, 3 };
	CHECK_EQ(call(17, 4, notify), MP_NO_ERR);
	CHECK(mp.yield);
	CHECK_EQ(state(task), MP_TASK_READY);
	CHECK_EQ(priority(task), MP_LATENCY_PROTECTED);
	CHECK_EQ(schedule(0), task);    /* (it preempts the blue task, nominal) */
	CHECK_EQ(state(blue), MP_TASK_READY);
	CHECK_EQ(call(18, 5, wait), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], 1);
	CHECK_EQ(cpu.gpr[6], 3);

	/* a semaphore: signalled, it passes straight to the waiting task */
	uint32_t sem_args[] = { 1, 0 };
	CHECK_EQ(call(20, 2, sem_args), MP_NO_ERR);
	uint32_t sem = cpu.gpr[5];
	uint32_t sem_wait[] = { sem, 0x7FFFFFFF };
	CHECK_EQ(call(23, 2, sem_wait), (int32_t)sem);
	CHECK_EQ(schedule(0), blue);
	uint32_t signal[] = { sem };
	CHECK_EQ(call(22, 1, signal), MP_NO_ERR);
	CHECK_EQ(mp_lookup(&mp, sem, MP_SEMAPHORE)->sem.value, 0);
	CHECK_EQ(schedule(0), task);
	CHECK_EQ(call(23, 2, sem_wait), MP_NO_ERR);
	CHECK_EQ(mp_lookup(&mp, sem, MP_SEMAPHORE)->sem.value, 0);
	CHECK_EQ(call(23, 2, sem_wait), (int32_t)sem);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(call(21, 1, signal), MP_NO_ERR);       /* (deleting it wakes the task: its call returns kMPDeletedErr) */
	CHECK_EQ(priority(task), MP_LATENCY_PROTECTED);
	CHECK_EQ(schedule(0), task);
	CHECK_EQ(call(23, 2, sem_wait), MP_DELETED_ERR);

	/* an event group: the task gets the flags set */
	CHECK_EQ(call(49, 0, NULL), MP_NO_ERR);
	uint32_t event = cpu.gpr[4];
	uint32_t event_wait[] = { event, 0, 0x7FFFFFFF };
	CHECK_EQ(call(52, 3, event_wait), (int32_t)event);
	CHECK_EQ(schedule(0), blue);
	uint32_t set[] = { event, 5 };
	CHECK_EQ(call(51, 2, set), MP_NO_ERR);
	CHECK_EQ(schedule(0), task);
	CHECK_EQ(call(52, 3, event_wait), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], 5);
	CHECK_EQ(mp_lookup(&mp, event, MP_EVENT_GROUP)->event.flags, 0);

	/* a critical region: the task gets in once the blue task is out; the blue task polls */
	CHECK_EQ(call(25, 0, NULL), MP_NO_ERR);
	uint32_t region = cpu.gpr[4];
	uint32_t enter[] = { region, 0x7FFFFFFF, mp.blue_process }, leave[] = { region, mp.blue_process };
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(call(27, 3, enter), MP_NO_ERR);
	CHECK_EQ(call(27, 3, enter), MP_NO_ERR);        /* (again: it's the blue task's) */
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(0), task);
	CHECK_EQ(call(28, 2, leave), MP_INSUFFICIENT_RESOURCES_ERR);   /* (not the task's) */
	enter[1] = 0;
	CHECK_EQ(call(27, 3, enter), MP_TIMEOUT_ERR);
	enter[1] = 0x7FFFFFFF;
	CHECK_EQ(call(27, 3, enter), (int32_t)region);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(call(28, 2, leave), MP_NO_ERR);
	CHECK_EQ(state(task), MP_TASK_BLOCKED);
	CHECK_EQ(call(28, 2, leave), MP_NO_ERR);
	CHECK_EQ(state(task), MP_TASK_READY);
	CHECK_EQ(schedule(0), task);
	CHECK_EQ(call(27, 3, enter), MP_NO_ERR);
	CHECK_EQ(mp_lookup(&mp, region, MP_CRITICAL_REGION)->region.owner, task);
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(call(27, 3, enter), MP_BLUE_BLOCKING_ERR);
	CHECK_EQ(mp.polled, region);

	/* the first to block is the first woken */
	uint32_t second = start_task(queue);
	CHECK_EQ(schedule(0), task);
	CHECK_EQ(call(18, 5, wait), (int32_t)queue);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(0), second);
	CHECK_EQ(call(18, 5, wait), (int32_t)queue);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(call(17, 4, notify), MP_NO_ERR);
	CHECK_EQ(state(task), MP_TASK_READY);
	CHECK_EQ(state(second), MP_TASK_BLOCKED);
	uint32_t del[] = { queue };
	CHECK_EQ(call(16, 1, del), MP_NO_ERR);
	CHECK_EQ(state(second), MP_TASK_READY);
	CHECK_EQ(schedule(0), task);
	CHECK_EQ(call(18, 5, wait), MP_INVALID_ID_ERR);         /* (the queue is gone, message and all) */
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(0), second);
	CHECK_EQ(call(18, 5, wait), MP_DELETED_ERR);
}

/* Time slices, interrupts and the 68k's interrupt mask */
static void test_slices(void)
{
	mp_init(&mp, TB_HZ);
	uint32_t blue = mp.blue_task;
	CHECK_EQ(mp.cake[MP_CRITICAL], 17193);          /* (NanoKernel 2's, about 1 ms) */
	CHECK_EQ(mp.cake[MP_NOMINAL], 17193 * 64);
	CHECK_EQ(call(15, 0, NULL), MP_NO_ERR);
	uint32_t queue = cpu.gpr[4];

	/* the blue task alone: a new time slice when one ends */
	CHECK(mp_due(&mp, 0));
	mp_tick(&mp, 0, MP_AS_IS);
	CHECK(mp.yield);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(mp.slice_end, mp.cake[MP_NOMINAL]);
	mp_tick(&mp, 0, MP_AS_IS);
	CHECK(!mp.yield);
	CHECK_EQ(mp.next_tb, mp.slice_end);

	/* tasks as urgent share the processor by weight (the blue task 200, others 100) */
	uint32_t one = start_task(queue), two = start_task(queue);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(mp.slice_end, mp.cake[MP_NOMINAL]);
	uint64_t now = mp.slice_end;
	CHECK(mp_due(&mp, now));
	mp_tick(&mp, now, MP_AS_IS);
	CHECK_EQ(schedule(now), one);
	CHECK_EQ(mp.slice_end, now + mp.cake[MP_NOMINAL] * 100 / 400);
	now = mp.slice_end;
	mp_tick(&mp, now, MP_AS_IS);
	CHECK_EQ(schedule(now), two);
	now = mp.slice_end;
	mp_tick(&mp, now, MP_AS_IS);
	CHECK_EQ(schedule(now), blue);
	CHECK_EQ(mp.slice_end, now + mp.cake[MP_NOMINAL] * 200 / 400);

	/* while the blue task runs with its 68k interrupts masked, nothing ends */
	now = mp.slice_end;
	mp_tick(&mp, now, MP_CRITICAL);
	CHECK(!mp.yield);
	CHECK_EQ(priority(blue), MP_NOMINAL);
	CHECK_EQ(mp.next_tb, now + mp.cake[MP_CRITICAL]);
	CHECK_EQ(mp_next(&mp, MP_CRITICAL), blue);      /* (but it's critical when the task to run is chosen) */
	CHECK_EQ(priority(blue), MP_CRITICAL);
	mp_switch(&mp, blue, now);
	CHECK_EQ(mp.slice_end, now + mp.cake[MP_CRITICAL]);
	now += 1000;
	mp_tick(&mp, now, MP_AS_IS);    /* (unmasked: critical for the rest of its time slice) */
	CHECK(!mp.yield);
	now = mp.slice_end;
	mp_tick(&mp, now, MP_AS_IS);
	CHECK(mp.yield);
	CHECK_EQ(priority(blue), MP_NOMINAL);
	CHECK_EQ(schedule(now), one);

	/* an interrupt for the blue task: it's critical, and runs next */
	mp_interrupt(&mp, now);
	CHECK_EQ(priority(blue), MP_CRITICAL);
	CHECK_EQ(schedule(now), blue);
	CHECK_EQ(mp.slice_end, now + mp.cake[MP_CRITICAL]);
	CHECK_EQ(mp_next(&mp, MP_LATENCY_PROTECTED), blue);     /* (its 68k mask makes it latency-protected) */
	CHECK_EQ(priority(blue), MP_LATENCY_PROTECTED);
	CHECK_EQ(mp_next(&mp, MP_AS_IS), blue);
	CHECK_EQ(priority(blue), MP_LATENCY_PROTECTED);
	now = mp.slice_end;
	mp_tick(&mp, now, MP_AS_IS);
	CHECK_EQ(priority(blue), MP_NOMINAL);
	CHECK_EQ(schedule(now), two);
}

/* The blue task's naps, and MPYieldWithHint */
static void test_naps(void)
{
	mp_init(&mp, TB_HZ);
	uint32_t blue = mp.blue_task;
	CHECK_EQ(call(15, 0, NULL), MP_NO_ERR);
	uint32_t queue = cpu.gpr[4];
	uint32_t one = start_task(queue), two = start_task(queue);

	/* tasks run while the blue task naps, until they're all blocked */
	CHECK_EQ(mp_nap(&mp, 1000000), MP_NAP_YIELDED);
	CHECK(mp_napping(&mp));
	CHECK_EQ(schedule(0), one);
	uint32_t wait[] = { queue, 0, 0, 0, 0x7FFFFFFF };
	CHECK_EQ(call(18, 5, wait), (int32_t)queue);
	CHECK_EQ(schedule(0), two);
	CHECK_EQ(call(18, 5, wait), (int32_t)queue);
	CHECK_EQ(mp_next(&mp, MP_AS_IS), blue);
	CHECK(mp_napping(&mp));
	CHECK_EQ(schedule(0), blue);
	CHECK(!mp_napping(&mp));
	CHECK_EQ(mp_nap(&mp, UINT64_MAX), MP_NAP_IDLE);         /* (nothing else to run) */

	/* a nap ends at its time (the blue task latency-protected, ahead of nominal tasks) */
	uint32_t three = start_task(queue);
	CHECK_EQ(mp_nap(&mp, 1000), MP_NAP_YIELDED);
	CHECK_EQ(schedule(0), three);
	CHECK_EQ(mp.next_tb, 0);
	mp_tick(&mp, 0, MP_AS_IS);
	CHECK_EQ(mp.next_tb, 1000);
	mp_tick(&mp, 1000, MP_AS_IS);
	CHECK_EQ(state(blue), MP_TASK_READY);
	CHECK_EQ(priority(blue), MP_LATENCY_PROTECTED);
	CHECK_EQ(schedule(1000), blue);

	/* ... at an interrupt */
	CHECK_EQ(mp_nap(&mp, UINT64_MAX), MP_NAP_YIELDED);
	CHECK_EQ(schedule(1000), three);
	mp_interrupt(&mp, 1000);
	CHECK_EQ(schedule(1000), blue);

	/* ... or when what it polled last is there */
	CHECK_EQ(call(18, 5, wait), MP_BLUE_BLOCKING_ERR);
	CHECK_EQ(schedule(1000), blue);         /* (critical) */
	CHECK_EQ(mp_nap(&mp, UINT64_MAX), MP_NAP_YIELDED);
	CHECK_EQ(schedule(1000), three);
	uint32_t notify[] = { queue, 1, 2, 3 };
	CHECK_EQ(call(17, 4, notify), MP_NO_ERR);
	CHECK_EQ(state(blue), MP_TASK_READY);
	CHECK_EQ(priority(blue), MP_LATENCY_PROTECTED);
	CHECK_EQ(state(one), MP_TASK_READY);
	CHECK_EQ(schedule(1000), blue);

	/* if it's there before the nap, there's none */
	mp_init(&mp, TB_HZ);
	blue = mp.blue_task;
	uint32_t sem_args[] = { 1, 0 };
	CHECK_EQ(call(20, 2, sem_args), MP_NO_ERR);
	uint32_t sem = cpu.gpr[5];
	uint32_t task = start_task(0);
	uint32_t sem_wait[] = { sem, 0x7FFFFFFF }, signal[] = { sem }, yield[] = { 0 };
	CHECK_EQ(call(23, 2, sem_wait), MP_BLUE_BLOCKING_ERR);
	CHECK_EQ(schedule(0), task);
	CHECK_EQ(call(22, 1, signal), MP_NO_ERR);
	CHECK_EQ(schedule(0), task);
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(mp_nap(&mp, UINT64_MAX), MP_NAP_SKIPPED);
	CHECK_EQ(mp_nap(&mp, UINT64_MAX), MP_NAP_YIELDED);

	/* MPYieldWithHint: the blue task, more urgent, becomes nominal at the front */
	CHECK_EQ(schedule(0), task);
	mp_interrupt(&mp, 0);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(mp_next(&mp, MP_LATENCY_PROTECTED), blue);
	uint32_t hint[] = { 1 };
	CHECK_EQ(call(13, 1, hint), 1);
	CHECK_EQ(priority(blue), MP_NOMINAL);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(call(13, 1, hint), 1);
	CHECK(!mp.yield);
}

/* Timeouts on waits, delays, and timers, on the timebase */
static void test_timers(void)
{
	mp_init(&mp, TB_HZ);
	uint32_t blue = mp.blue_task;
	CHECK_EQ(call(15, 0, NULL), MP_NO_ERR);
	uint32_t queue = cpu.gpr[4];
	uint32_t task = start_task(queue);
	uint32_t yield[] = { 0 };
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(0), task);
	CHECK_EQ(mp_next_due(&mp), UINT64_MAX);

	/* a wait times out (Durations: milliseconds, or negative, microseconds), its call returning kMPTimeoutErr */
	cpu.tb = 1000;
	uint32_t wait[] = { queue, 0, 0, 0, 10 };
	CHECK_EQ(call(18, 5, wait), (int32_t)queue);
	CHECK_EQ(mp_lookup(&mp, task, MP_TASK)->task.deadline, 1000 + 166000);
	CHECK_EQ(mp_next_due(&mp), 167000);
	CHECK_EQ(schedule(1000), blue);
	mp_tick(&mp, 166999, MP_AS_IS);
	CHECK_EQ(state(task), MP_TASK_BLOCKED);
	CHECK_EQ(mp.next_tb, 167000);
	mp_tick(&mp, 167000, MP_AS_IS);
	CHECK_EQ(state(task), MP_TASK_READY);
	CHECK_EQ(priority(task), MP_NOMINAL);
	CHECK_EQ(mp_next_due(&mp), UINT64_MAX);
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(167000), task);
	wait[1] = 0x44;
	CHECK_EQ(call(18, 5, wait), MP_TIMEOUT_ERR);
	CHECK_EQ(cpu.gpr[4], 0x44);

	/* ... unless what it waits for comes first */
	cpu.tb = 200000;
	uint32_t sem_args[] = { 1, 0 };
	CHECK_EQ(call(20, 2, sem_args), MP_NO_ERR);
	uint32_t sem = cpu.gpr[5];
	uint32_t sem_wait[] = { sem, (uint32_t)-500 };  /* (500 us: 66 * 500 / 4 ticks) */
	CHECK_EQ(call(23, 2, sem_wait), (int32_t)sem);
	CHECK_EQ(mp_next_due(&mp), 200000 + 8250);
	CHECK_EQ(schedule(200000), blue);
	uint32_t signal[] = { sem };
	CHECK_EQ(call(22, 1, signal), MP_NO_ERR);
	CHECK_EQ(mp_next_due(&mp), UINT64_MAX);
	mp_tick(&mp, 300000, MP_AS_IS);
	CHECK_EQ(schedule(300000), task);
	CHECK_EQ(call(23, 2, sem_wait), MP_NO_ERR);

	/* event groups and critical regions time out too */
	cpu.tb = 300000;
	CHECK_EQ(call(49, 0, NULL), MP_NO_ERR);
	uint32_t event_wait[] = { cpu.gpr[4], 0, 1 };
	CHECK_EQ(call(52, 3, event_wait), (int32_t)event_wait[0]);
	CHECK_EQ(mp_next_due(&mp), 300000 + 16600);
	CHECK_EQ(schedule(300000), blue);
	mp_tick(&mp, 400000, MP_AS_IS);
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(400000), task);
	CHECK_EQ(call(52, 3, event_wait), MP_TIMEOUT_ERR);
	CHECK_EQ(call(25, 0, NULL), MP_NO_ERR);
	uint32_t region = cpu.gpr[4];
	uint32_t enter[] = { region, 1, mp.blue_process };
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(400000), blue);
	CHECK_EQ(call(27, 3, enter), MP_NO_ERR);
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(400000), task);
	cpu.tb = 400000;
	CHECK_EQ(call(27, 3, enter), (int32_t)region);
	CHECK_EQ(schedule(400000), blue);
	mp_tick(&mp, 416600, MP_AS_IS);
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(416600), task);
	CHECK_EQ(call(27, 3, enter), MP_TIMEOUT_ERR);

	/* MPDelayUntil (and MPDelayUntilSys, for tasks): until then, then latency-protected */
	uint32_t delay[] = { 0x80000000u, 500000 };     /* (the top bit is ignored) */
	CHECK_EQ(call(33, 2, delay), (int32_t)0x80000000u);
	CHECK_EQ(state(task), MP_TASK_BLOCKED);
	CHECK_EQ(mp_next_due(&mp), 500000);
	CHECK_EQ(schedule(416600), blue);
	CHECK_EQ(call(33, 2, delay), MP_BLUE_BLOCKING_ERR);     /* (the blue task may not; it naps with call 55) */
	mp_tick(&mp, 499999, MP_AS_IS);
	CHECK_EQ(state(task), MP_TASK_BLOCKED);
	mp_tick(&mp, 500000, MP_AS_IS);
	CHECK_EQ(priority(task), MP_LATENCY_PROTECTED);
	CHECK_EQ(schedule(500000), task);
	CHECK_EQ(call(33, 2, delay), MP_NO_ERR);
	delay[1] = 600000;
	CHECK_EQ(call(55, 2, delay), (int32_t)delay[0]);
	CHECK_EQ(mp_next_due(&mp), 600000);
	CHECK_EQ(schedule(500000), blue);

	/* while the blue task runs with its 68k interrupts masked, nothing ends */
	mp_tick(&mp, 600000, MP_CRITICAL);
	CHECK_EQ(state(task), MP_TASK_BLOCKED);
	mp_tick(&mp, 600000 + mp.cake[MP_CRITICAL], MP_AS_IS);
	CHECK_EQ(state(task), MP_TASK_READY);
	CHECK_EQ(schedule(600000), task);
	CHECK_EQ(call(55, 2, delay), MP_NO_ERR);
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(600000), blue);

	/* a timer: made at a time (for deltas); armed, it notifies as set and is deleted */
	cpu.tb = 700000;
	CHECK_EQ(call(40, 0, NULL), MP_NO_ERR);
	uint32_t timer = cpu.gpr[4];
	CHECK_EQ(mp_lookup(&mp, timer, MP_TIMER)->timer.time, 700000);
	CHECK_EQ(call(15, 0, NULL), MP_NO_ERR);
	uint32_t timer_queue = cpu.gpr[4];
	CHECK_EQ(call(49, 0, NULL), MP_NO_ERR);
	uint32_t event = cpu.gpr[4];
	uint32_t to_queue[] = { timer, timer_queue, 1, 2, 3 }, to_sem[] = { timer, sem }, to_event[] = { timer, event, 8 };
	CHECK_EQ(call(30, 5, to_queue), MP_NO_ERR);
	CHECK_EQ(call(30, 2, to_sem), MP_NO_ERR);
	CHECK_EQ(call(30, 3, to_event), MP_NO_ERR);
	uint32_t arm[] = { timer, 0, 800000, 0 };
	CHECK_EQ(call(31, 4, arm), MP_NO_ERR);
	CHECK_EQ(mp_next_due(&mp), 800000);
	mp_tick(&mp, 799999, MP_AS_IS);
	CHECK(mp_lookup(&mp, timer, MP_TIMER) != NULL);
	mp_tick(&mp, 800000, MP_AS_IS);
	CHECK(mp_lookup(&mp, timer, MP_TIMER) == NULL);
	CHECK_EQ(mp_lookup(&mp, sem, MP_SEMAPHORE)->sem.value, 1);
	CHECK_EQ(mp_lookup(&mp, event, MP_EVENT_GROUP)->event.flags, 8);
	uint32_t timer_wait[] = { timer_queue, 0, 0, 0, 0 };
	CHECK_EQ(call(18, 5, timer_wait), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], 1);
	CHECK_EQ(cpu.gpr[6], 3);
	CHECK_EQ(call(31, 4, arm), MP_INVALID_ID_ERR);

	/* kept (option 1): armed again from its last time (2), or for a Duration (4) */
	CHECK_EQ(call(40, 0, NULL), MP_NO_ERR);
	timer = arm[0] = to_queue[0] = cpu.gpr[4];
	CHECK_EQ(call(30, 5, to_queue), MP_NO_ERR);
	arm[3] = 1;
	CHECK_EQ(call(31, 4, arm), MP_NO_ERR);
	mp_tick(&mp, 800000, MP_AS_IS);
	CHECK(mp_lookup(&mp, timer, MP_TIMER) != NULL);
	CHECK_EQ(mp_next_due(&mp), UINT64_MAX);
	timer_wait[4] = 0;
	CHECK_EQ(call(18, 5, timer_wait), MP_NO_ERR);
	arm[2] = 1000;
	arm[3] = 3;
	CHECK_EQ(call(31, 4, arm), MP_NO_ERR);
	CHECK_EQ(mp_next_due(&mp), 801000);
	arm[1] = 2;
	arm[3] = 7;
	CHECK_EQ(call(31, 4, arm), MP_NO_ERR);
	CHECK_EQ(mp_next_due(&mp), 801000 + 33200);
	arm[3] = 5;
	CHECK_EQ(call(31, 4, arm), MP_NO_ERR);
	CHECK_EQ(mp_next_due(&mp), 33200);

	/* cancelled, it doesn't fire, and says how long it had left */
	cpu.tb = 33000;
	uint32_t cancel[] = { timer };
	CHECK_EQ(call(32, 1, cancel), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], 0);
	CHECK_EQ(cpu.gpr[5], 200);
	CHECK_EQ(mp_next_due(&mp), UINT64_MAX);
	CHECK_EQ(call(32, 1, cancel), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[5], 0);

	/* timers due together fire in the order they were armed, and wake who waits */
	CHECK_EQ(call(40, 0, NULL), MP_NO_ERR);
	uint32_t other = cpu.gpr[4], to_queue2[] = { other, timer_queue, 4, 5, 6 };
	CHECK_EQ(call(30, 5, to_queue2), MP_NO_ERR);
	uint32_t arm2[] = { other, 0, 900000, 0 };
	CHECK_EQ(call(31, 4, arm2), MP_NO_ERR);
	arm[1] = 0;
	arm[2] = 900000;
	arm[3] = 1;
	CHECK_EQ(call(31, 4, arm), MP_NO_ERR);
	CHECK_EQ(call(13, 1, yield), 0);
	CHECK_EQ(schedule(800000), task);
	timer_wait[4] = 0x7FFFFFFF;
	CHECK_EQ(call(18, 5, timer_wait), (int32_t)timer_queue);
	CHECK_EQ(schedule(800000), blue);
	mp_tick(&mp, 900000, MP_AS_IS);
	CHECK_EQ(priority(task), MP_LATENCY_PROTECTED);
	CHECK_EQ(schedule(900000), task);
	CHECK_EQ(call(18, 5, timer_wait), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], 4);
	CHECK_EQ(call(18, 5, timer_wait), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], 1);
	uint32_t del[] = { timer };
	CHECK_EQ(call(41, 1, del), MP_NO_ERR);
	CHECK_EQ(call(41, 1, del), MP_INVALID_ID_ERR);

	/* one that sets an event group raising a software interrupt raises it */
	static uint8_t edp[4096];
	mp.emulator_data = edp;
	mp.ecb = 0x100;
	put_be32(edp + 0x100 + 0xC8, 0xAE0);
	uint32_t swi[] = { event, 1 };
	CHECK_EQ(call(54, 2, swi), MP_NO_ERR);
	CHECK_EQ(call(40, 0, NULL), MP_NO_ERR);
	to_event[0] = arm[0] = cpu.gpr[4];
	CHECK_EQ(call(30, 3, to_event), MP_NO_ERR);
	arm[2] = 950000;
	CHECK_EQ(call(31, 4, arm), MP_NO_ERR);
	CHECK(!mp.swi);
	mp_tick(&mp, 950000, MP_AS_IS);
	CHECK(mp.swi);
	CHECK_EQ(be32(edp + 0xAE0 + 4), event);
	CHECK_EQ(be32(edp + 0x100 + 0xD0), 1);
}

/* Event groups raising the 68k emulator's software interrupts (EmulatorData: the context block at 0x100, the table at 0xAE0) */
static void test_swi(void)
{
	static uint8_t edp[4096];
	memset(edp, 0, sizeof edp);
	mp_init(&mp, TB_HZ);
	mp.emulator_data = edp;
	mp.ecb = 0x100;
	put_be32(edp + 0x100 + 0xC8, 0xAE0);
	uint32_t blue = mp.blue_task;
	uint32_t group[3];
	for (unsigned k = 0; k < 3; k++) {
		CHECK_EQ(call(49, 0, NULL), MP_NO_ERR);
		group[k] = cpu.gpr[4];
	}
	uint32_t level1[] = { group[0], 1 }, level7[] = { group[1], 7 }, plain[] = { group[2], 0 };
	CHECK_EQ(call(54, 2, level1), MP_NO_ERR);
	CHECK_EQ(call(54, 2, level7), MP_NO_ERR);
	CHECK_EQ(call(54, 2, plain), MP_NO_ERR);       /* (0, or above 8: level 1) */
	CHECK_EQ(mp_lookup(&mp, group[2], MP_EVENT_GROUP)->event.swi, 0x11);

	/* set, it goes in the table at its level, which is the one to take; the blue task is to be interrupted */
	uint32_t set1[] = { group[0], 8 }, set7[] = { group[1], 0x80000000u }, set_plain[] = { group[2], 2 };
	CHECK_EQ(call(51, 2, set1), MP_NO_ERR);
	CHECK(mp.swi);
	CHECK(mp.yield);
	CHECK_EQ(be32(edp + 0xAE0 + 4), group[0]);
	CHECK_EQ(be32(edp + 0x1D0), 1);
	CHECK_EQ(priority(blue), MP_NOMINAL);           /* (running: its priority stays) */
	CHECK_EQ(schedule(0), blue);

	/* only one waits at each level */
	mp.swi = false;
	CHECK_EQ(call(51, 2, set_plain), MP_NO_ERR);
	CHECK(!mp.swi);
	CHECK_EQ(be32(edp + 0xAE0 + 4), group[0]);

	/* a higher level is taken first; a lower one set meanwhile waits in the table */
	CHECK_EQ(call(51, 2, set7), MP_NO_ERR);
	CHECK(mp.swi);
	CHECK_EQ(be32(edp + 0xAE0 + 28), group[1]);
	CHECK_EQ(be32(edp + 0x1D0), 7);

	/* the handler takes the group's flags: the level comes out of the table, and the next is to be taken */
	uint32_t take7[] = { group[1], 0, 0 }, take1[] = { group[0], 0, 0 };
	CHECK_EQ(call(52, 3, take7), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], 0x80000000u);
	CHECK_EQ(be32(edp + 0xAE0 + 28), 0);
	CHECK_EQ(be32(edp + 0x1D0), 1);
	CHECK_EQ(call(52, 3, take7), MP_TIMEOUT_ERR);   /* (no flags: nothing changes) */
	CHECK_EQ(be32(edp + 0x1D0), 1);
	CHECK_EQ(call(52, 3, take1), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], 8);
	CHECK_EQ(be32(edp + 0xAE0 + 4), 0);
	CHECK_EQ(be32(edp + 0x1D0), 0);

	/* the blue task napping: its nap ends, and it's critical, ahead of tasks woken */
	CHECK_EQ(call(15, 0, NULL), MP_NO_ERR);
	uint32_t queue = cpu.gpr[4];
	uint32_t task = start_task(queue);
	CHECK_EQ(mp_nap(&mp, UINT64_MAX), MP_NAP_YIELDED);
	CHECK_EQ(schedule(0), task);
	mp.swi = false;
	CHECK_EQ(call(51, 2, set1), MP_NO_ERR);
	CHECK(mp.swi);
	CHECK_EQ(state(blue), MP_TASK_READY);
	CHECK_EQ(priority(blue), MP_CRITICAL);
	CHECK_EQ(mp.ready[0], blue);
	CHECK_EQ(schedule(0), blue);
	CHECK_EQ(call(52, 3, take1), MP_NO_ERR);

	/* without the table, the context block holds the group to take, one at a time */
	put_be32(edp + 0x100 + 0xC8, 0);
	mp.swi = false;
	CHECK_EQ(call(51, 2, set7), MP_NO_ERR);
	CHECK(mp.swi);
	CHECK_EQ(be32(edp + 0x1D0), group[1]);
	mp.swi = false;
	CHECK_EQ(call(51, 2, set1), MP_NO_ERR);
	CHECK(!mp.swi);
	CHECK_EQ(call(52, 3, take1), MP_NO_ERR);
	CHECK_EQ(be32(edp + 0x1D0), group[1]);
	CHECK_EQ(call(52, 3, take7), MP_NO_ERR);
	CHECK_EQ(be32(edp + 0x1D0), 0);

	/* MPGetNextID: the objects of a class (0: any) in turn */
	uint32_t first[] = { MP_EVENT_GROUP, 0 };
	CHECK_EQ(call(37, 2, first), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], group[0]);
	uint32_t next[] = { MP_EVENT_GROUP, group[2] };
	CHECK_EQ(call(37, 2, next), MP_INVALID_ID_ERR);
	uint32_t any[] = { 0, 0 };
	CHECK_EQ(call(37, 2, any), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], mp.blue_process);
	any[1] = mp.blue_process;
	CHECK_EQ(call(37, 2, any), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], mp.coherence_group);
}

/* Areas: the page ager's record (78) and page ages (93, 94) */
static void test_areas(void)
{
	mp_init(&mp, TB_HZ);
	uint32_t ram = mp_add_area(&mp, 0, 0x08000000u, MP_AREA_READ_WRITE, true);
	uint32_t io = mp_add_area(&mp, 0xF0000000u, 0x0F010000u, MP_AREA_READ_WRITE | MP_AREA_IO, false);
	CHECK(ram && io);
	CHECK_EQ(mp_add_area(&mp, 0x07FFF000u, 0x2000, MP_AREA_READ_ONLY, false), 0);  /* (overlapping) */
	CHECK_EQ(mp_add_area(&mp, 0x10000000u, 0x1000, MP_AREA_READ_WRITE, true), 0);  /* (a second paged one) */
	/* ROM 3.7f2 requests a PCI window that isn't part of the fixed map. */
	uint32_t window[] = { mp.blue_process, 0x27, 0x10000000u, 0, 0xEC00, 0x90000000u };
	uint32_t map[] = { 0x39, 0x90000000u, 0x90000000u, 0 }, query[] = { 0, 0x90000000u };
	CHECK_EQ(call(72, 6, window), MP_UNIMPLEMENTED);
	CHECK_EQ(call(85, 4, map), MP_UNIMPLEMENTED);
	CHECK_EQ(call(80, 2, query), MP_PARAM_ERR);
	CHECK_EQ(cpu.gpr[5], 0);
	CHECK_EQ(call(64, 0, NULL), MP_NO_ERR);
	uint32_t provider[] = { ram, cpu.gpr[4], 0 };
	CHECK_EQ(call(77, 3, provider), MP_NO_ERR);

	/* the record, 16 bytes at a time (12 at 0x30, none at 0x3C), as the real kernel gives the RAM area's */
	const uint32_t want[15] = {
		1, mp.blue_process, mp.space, 0, provider[1], MP_AREA_READ_WRITE, 0x600C, 0,
		0x08000000u, 0, 0, 0x08000000u, 0x1000, 0, 0,
	};
	for (uint32_t offset = 0; offset <= 0x3C; offset += offset == 0x30 ? 0xC : 0x10) {
		uint32_t args[] = { ram, 1, offset, 0xAAAA, 0xAAAA, 0xAAAA, 0xAAAA, 0xAAAA };
		CHECK_EQ(call(78, 8, args), MP_NO_ERR);
		CHECK_EQ(cpu.gpr[10], offset == 0x3C ? 0 : offset == 0x30 ? 12 : 16);
		for (unsigned k = 0; k < 4; k++)
			CHECK_EQ(cpu.gpr[6 + k], offset / 4 + k < 15 && offset < 0x3C ? want[offset / 4 + k] : 0xAAAA);
	}
	uint32_t contig[] = { io, 1, 0x10 };
	CHECK_EQ(call(78, 3, contig), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[7], 0xA7);
	CHECK_EQ(cpu.gpr[8], 0xE00C);           /* (0x8000: contiguous; the ager skips it) */
	CHECK_EQ(cpu.gpr[9], 0xF0000000u);
	uint32_t bad[] = { ram, 2, 0 }, odd[] = { ram, 1, 8 }, gone[] = { mp.space, 1, 0 };
	CHECK_EQ(call(78, 3, bad), MP_PARAM_ERR);
	CHECK_EQ(call(78, 3, odd), MP_PARAM_ERR);
	CHECK_EQ(call(78, 3, gone), MP_INVALID_ID_ERR);

	/* page ages: 0x7FFF to start with; only in the paged area */
	uint32_t get[] = { ram, 0x07D33000u, 0 }, set[] = { ram, 0x07D33000u, 12 };
	CHECK_EQ(call(93, 3, get), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[5], 0x7FFF);
	CHECK_EQ(call(94, 3, set), MP_NO_ERR);
	CHECK_EQ(call(93, 3, get), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[5], 12);
	set[2] = 0x8000;
	CHECK_EQ(call(94, 3, set), MP_PARAM_ERR);
	uint32_t outside[] = { ram, 0x08000000u, 0 }, unpaged[] = { io, 0xF0000000u, 0 };
	CHECK_EQ(call(93, 3, outside), MP_PARAM_ERR);
	CHECK_EQ(call(93, 3, unpaged), MP_PARAM_ERR);
	mp.age[0x07D33] |= 0x8000;              /* (held) */
	CHECK_EQ(call(93, 3, get), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[5], 0);
	set[2] = 1;
	CHECK_EQ(call(94, 3, set), MP_INSUFFICIENT_RESOURCES_ERR);
}

/* Processes (4, 5, 6), the blue task's (99), what belongs to them (116), and the processor count (3) */
static void test_processes(void)
{
	mp_init(&mp, TB_HZ);
	uint32_t blue = mp.blue_task;
	uint32_t all[] = { 0 };
	CHECK_EQ(call(3, 1, all), 1);

	uint32_t made[] = { 0 };
	CHECK_EQ(call(4, 1, made), MP_NO_ERR);
	uint32_t process = cpu.gpr[5];
	CHECK_EQ(mp_lookup(&mp, process, MP_PROCESS)->proc.space, mp.space);
	uint32_t bad[] = { mp.blue_task };
	CHECK_EQ(call(4, 1, bad), MP_INVALID_ID_ERR);

	/* objects belong to the process of the task that made them */
	CHECK_EQ(call(15, 0, NULL), MP_NO_ERR);
	uint32_t queue = cpu.gpr[4];
	uint32_t become[] = { process, 0x00AAF520u };
	CHECK_EQ(call(99, 2, become), MP_NO_ERR);
	CHECK_EQ(mp_lookup(&mp, blue, MP_TASK)->process, process);
	CHECK_EQ(call(12, 0, NULL), (int32_t)blue);
	CHECK_EQ(cpu.gpr[4], 0x00AAF520u);
	CHECK_EQ(call(49, 0, NULL), MP_NO_ERR);
	uint32_t event = cpu.gpr[4];
	uint32_t owned[] = { process, MP_EVENT_GROUP, 0 };
	CHECK_EQ(call(116, 3, owned), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[5], event);
	owned[2] = event;
	CHECK_EQ(call(116, 3, owned), MP_INVALID_ID_ERR);
	CHECK_EQ(cpu.gpr[5], 0);
	uint32_t old[] = { mp.blue_process, MP_QUEUE, 0 };
	CHECK_EQ(call(116, 3, old), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[5], mp.page_queue);
	old[2] = mp.page_queue;
	CHECK_EQ(call(116, 3, old), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[5], queue);
	uint32_t tasks[] = { process, MP_TASK, 0 }, processes[] = { process, MP_PROCESS, 0 }, none[] = { 0, MP_QUEUE, 0 };
	CHECK_EQ(call(116, 3, tasks), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[5], blue);
	CHECK_EQ(call(116, 3, processes), MP_PARAM_ERR);
	CHECK_EQ(call(116, 3, none), MP_INVALID_ID_ERR);

	/* terminated, it takes no tasks; it's deleted once its tasks are gone */
	uint32_t that[] = { process };
	CHECK_EQ(call(6, 1, that), MP_INSUFFICIENT_RESOURCES_ERR);
	CHECK_EQ(call(5, 1, that), MP_NO_ERR);
	/* Mac OS 9.0 enumerates a terminating process's tasks with call 38. */
	uint32_t cursor[] = { process, 0 }, other[] = { mp.blue_process, 0 }, invalid[] = { queue, 0 };
	CHECK_EQ(call(38, 2, invalid), MP_INVALID_ID_ERR);
	CHECK_EQ(call(38, 2, other), MP_INVALID_ID_ERR);
	CHECK_EQ(call(38, 2, cursor), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], blue);
	cursor[1] = blue;
	CHECK_EQ(call(38, 2, cursor), MP_INVALID_ID_ERR);
	CHECK_EQ(cpu.gpr[4], 0);
	CHECK_EQ(call(5, 1, that), MP_INSUFFICIENT_RESOURCES_ERR);
	uint32_t create[] = { process, queue, 0, 0, 0, 0xFFCE03A0u, 0 };
	CHECK_EQ(call(7, 7, create), MP_INSUFFICIENT_RESOURCES_ERR);
	CHECK_EQ(call(6, 1, that), MP_INSUFFICIENT_RESOURCES_ERR);       /* (the blue task is in it) */
	become[0] = mp.blue_process;
	CHECK_EQ(call(99, 2, become), MP_NO_ERR);
	CHECK_EQ(call(6, 1, that), MP_NO_ERR);
	CHECK(!mp_lookup(&mp, process, MP_PROCESS));

	/* only the blue task changes its process */
	CHECK_EQ(call(4, 1, made), MP_NO_ERR);
	process = cpu.gpr[5];
	uint32_t task = start_task(queue);
	CHECK_EQ(mp_nap(&mp, UINT64_MAX), MP_NAP_YIELDED);
	CHECK_EQ(schedule(0), task);
	become[0] = process;
	CHECK_EQ(call(99, 2, become), MP_INSUFFICIENT_RESOURCES_ERR);
	CHECK_EQ(mp_lookup(&mp, task, MP_TASK)->process, mp.blue_process);
}

/*
 * The startup objects, in NanoKernel 2's order (its IDs for them in the
 * reference run, until its semaphores and idle task); the processors of a
 * coherence group (62), scheduling on them (44, 45); clock drift
 * correction (132); call 1, which does nothing, and call 0, which takes a page
 * of RAM for the kernel's pool (Virtual PC makes both, with 'AltR' in r5, and
 * stopped the run when they weren't there)
 */
static void test_processors(void)
{
	mp_init(&mp, TB_HZ);
	CHECK_EQ(mp.blue_process, 0x00000001u);
	CHECK_EQ(mp.coherence_group, 0x00010001u);
	CHECK_EQ(mp.cpu, 0x00020001u);
	CHECK_EQ(mp.space, 0x00030001u);
	CHECK_EQ(mp.page_queue, 0x00040001u);
	CHECK_EQ(mp.blue_task, 0x00050001u);

	uint32_t first[] = { 0, 0 }, next[] = { 0, mp.cpu };
	CHECK_EQ(call(62, 2, first), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], mp.cpu);
	CHECK_EQ(call(62, 2, next), MP_INVALID_ID_ERR);
	CHECK_EQ(cpu.gpr[4], mp.cpu);
	uint32_t group[] = { mp.coherence_group, 0 }, bad[] = { mp.cpu, 0 };
	CHECK_EQ(call(62, 2, group), MP_NO_ERR);
	CHECK_EQ(cpu.gpr[4], mp.cpu);
	CHECK_EQ(call(62, 2, bad), MP_INVALID_ID_ERR);

	/* scheduling on the processor: it is, and can't stop (the kernel started on it) */
	uint32_t processor[] = { mp.cpu }, other[] = { mp.coherence_group };
	CHECK_EQ(call(44, 1, processor), MP_NO_ERR);
	CHECK_EQ(call(45, 1, processor), MP_INSUFFICIENT_RESOURCES_ERR);
	CHECK_EQ(call(45, 1, other), MP_INVALID_ID_ERR);

	uint32_t off[] = { 0 }, ppb[] = { 1500 };
	CHECK_EQ(call(132, 1, off), MP_NO_ERR);
	CHECK_EQ(call(132, 1, ppb), MP_NO_ERR);

	/* call 1: noErr, whatever it's given, and nothing else changes */
	uint32_t altr[] = { 0x1EBAF000u, 0, 0x416C7452u, 1 };
	uint32_t tasks = mp.tasks, current = mp.current;
	CHECK_EQ(call(1, 4, altr), MP_NO_ERR);
	CHECK_EQ(call(1, 0, NULL), MP_NO_ERR);
	CHECK_EQ(mp.tasks, tasks);
	CHECK_EQ(mp.current, current);

	/* call 0: a page in RAM is taken; one that isn't aligned, isn't RAM or is the first isn't */
	CHECK(mp_add_area(&mp, 0, 0x20000000u, MP_AREA_READ_WRITE, true));     /* (512 MB) */
	uint32_t page[] = { 0x1EC06000u, 1, 0x416C7452u, 1 }, odd[] = { 0x1EC06010u }, zero[] = { 0 }, high[] = { 0x20000000u };
	CHECK_EQ(call(0, 4, page), MP_NO_ERR);
	CHECK_EQ(call(0, 1, odd), MP_INSUFFICIENT_RESOURCES_ERR);
	CHECK_EQ(call(0, 1, zero), MP_INSUFFICIENT_RESOURCES_ERR);
	CHECK_EQ(call(0, 1, high), MP_INSUFFICIENT_RESOURCES_ERR);
}

void test_mp(void)
{
	test_tasks();
	test_waking();
	test_slices();
	test_naps();
	test_timers();
	test_swi();
	test_areas();
	test_processes();
	test_processors();
}
