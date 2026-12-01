#include <FreeRTOS.h>
#include <task.h>
#include <stdio.h>
#include <stdlib.h>
#include "shell/console_colors.h"
#include "shell/Table.h"

#undef count_of
#define count_of(x) (sizeof(x) / sizeof(x[0]))

#if configRECORD_STACK_HIGH_ADDRESS == 1
#define STACK_TOTAL_BYTES
#endif

#if configGENERATE_RUN_TIME_STATS == 1
#define CPU_USE
#endif

// Room for tasks created after the task count is read.
#define SPARE_TASKS 5


// clang-format off
static const char *const TASK_STATE_LABEL_MAP[] = {
    [eTaskState::eRunning] = "running",
    [eTaskState::eReady] = "ready",
    [eTaskState::eBlocked] = "blocked",
    [eTaskState::eSuspended] = "suspended",
    [eTaskState::eDeleted] = "deleted",
    [eTaskState::eInvalid] = "invalid",
};

static const Table::ColumnDef table_def[] = {
    {"name", 16, "%s", Table::Align::Left},
    {"state", 10, "%s", Table::Align::Right},
    {"priority", 8, "%ld", Table::Align::Right},
    {"stack", 10, "0x%08lx", Table::Align::Right},
#ifdef STACK_TOTAL_BYTES
    {"size", 7, "%s", Table::Align::Right},
    {"max used", 8, "%7ld", Table::Align::Right},
    {"%", 4, "%3d%%", Table::Align::Right},
#else
    {"free", 7, "%7ld", Table::Align::Right},
#endif
#ifdef CPU_USE
    {"cpu%", 7, "%s", Table::Align::Right},
#endif
};
// clang-format on

static const char *get_task_state_label(unsigned int state) {
    return state < count_of(TASK_STATE_LABEL_MAP) ? TASK_STATE_LABEL_MAP[state] : "?";
}

#if configUSE_TRACE_FACILITY == 1

struct Sample {
    TaskStatus_t *tasks;
    UBaseType_t   count;
    uint32_t      total; // task time only
    uint32_t      irq;
    uint32_t      fiq;
};

static bool take_sample(Sample *sample) {
    const UBaseType_t capacity = uxTaskGetNumberOfTasks() + SPARE_TASKS;
    sample->tasks              = static_cast<TaskStatus_t *>(pvPortMalloc(sizeof(TaskStatus_t) * capacity));
    if (!sample->tasks) {
        printf(COLOR_RED("Can't allocate %u bytes") "\r\n", static_cast<unsigned>(sizeof(TaskStatus_t) * capacity));
        return false;
    }
    sample->count = uxTaskGetSystemState(sample->tasks, capacity, &sample->total);
#ifdef CPU_USE
    vGetInterruptRunTime(&sample->irq, &sample->fiq);
#endif
    if (sample->count == 0) {
        printf(COLOR_RED("uxTaskGetSystemState failed") "\r\n");
        return false;
    }
    return true;
}

// A task missing from the first sample was created during the window, so all of its time is in it.
static uint32_t time_before(const Sample &before, TaskHandle_t handle) {
    for (UBaseType_t i = 0; i < before.count; i++) {
        if (before.tasks[i].xHandle == handle) return before.tasks[i].ulRunTimeCounter;
    }
    return 0;
}

#ifdef CPU_USE
static const char *format_share(char *buf, size_t size, uint32_t part, uint32_t whole) {
    if (whole == 0) return "  n/a";
    const int permille = static_cast<int>(static_cast<uint64_t>(part) * 1000 / whole);
    snprintf(buf, size, "%3d.%d%%", permille / 10, permille % 10);
    return buf;
}
#endif

static void print_task(const Table *table, const TaskStatus_t &t, uint32_t time, uint32_t whole) {
    const char *stateLabel = get_task_state_label(t.eCurrentState);

    uint32_t freeWords = t.usStackHighWaterMark;
    uint32_t freeBytes = freeWords * sizeof(StackType_t);
#ifdef STACK_TOTAL_BYTES
    char stackTotalBuf[12];
    // pxEndOfStack is the stack's high address; pxTopOfStack is the task's
    // current stack pointer and says nothing about how big the stack is.
    uint32_t totalWords = static_cast<uint32_t>(t.pxEndOfStack - t.pxStackBase) + 1;
    uint32_t totalBytes = totalWords * sizeof(StackType_t);
    snprintf(stackTotalBuf, sizeof(stackTotalBuf), "%6lu", totalBytes);
    uint32_t usedBytes = totalBytes - freeBytes;
#endif

    auto *row = table->createRow();
    row->set("name", t.pcTaskName);
    row->set("state", stateLabel);
    row->set("priority", t.uxCurrentPriority);
    row->set("stack", t.pxStackBase);
#ifdef STACK_TOTAL_BYTES
    row->set("size", stackTotalBuf);
    row->set("max used", usedBytes);
    row->set("%", static_cast<int>(usedBytes * 100 / totalBytes));
#else
    row->set("free", freeBytes);
#endif
#ifdef CPU_USE
    char cpuBuf[16];
    row->set("cpu%", format_share(cpuBuf, sizeof(cpuBuf), time, whole));
#else
    (void)time;
    (void)whole;
#endif
    table->printRow(row);
    delete row;
}

#ifdef CPU_USE
static void print_interrupts(const Table *table, const char *name, uint32_t time, uint32_t whole) {
    char cpuBuf[16];

    auto *row = table->createRow();
    row->set("name", name);
    row->set("cpu%", format_share(cpuBuf, sizeof(cpuBuf), time, whole));
    table->printRow(row);
    delete row;
}
#endif

// With no argument, the cpu% column covers the time since the scheduler started; with [seconds], only a
// window of that length from now.
int command_tasks(int argc, const char *argv[]) {
    const int seconds = argc > 1 ? atoi(argv[1]) : 0;
    if (argc > 1 && seconds <= 0) {
        printf("usage: tasks [seconds]\r\n");
        return 1;
    }
#ifndef CPU_USE
    if (seconds > 0) {
        printf("tasks: [seconds] needs configGENERATE_RUN_TIME_STATS == 1\r\n");
        return 1;
    }
#endif

    Sample before = {};
    Sample after  = {};
    int    rc     = 1;

    if (seconds > 0) {
        if (!take_sample(&before)) goto out;
        vTaskDelay(pdMS_TO_TICKS(seconds * 1000));
    }
    if (!take_sample(&after)) goto out;

    {
        const uint32_t irq   = after.irq - before.irq;
        const uint32_t fiq   = after.fiq - before.fiq;
        const uint32_t whole = (after.total - before.total) + irq + fiq;
        if (seconds > 0 && whole == 0) {
            printf(COLOR_RED("the run time counter does not move") "\r\n");
            goto out;
        }

        if (seconds > 0) printf("CPU use over %d s:\r\n", seconds);

        auto *table = new Table(table_def, count_of(table_def));
        table->printHeader();
        for (UBaseType_t i = 0; i < after.count; i++) {
            const TaskStatus_t &t    = after.tasks[i];
            const uint32_t      time = t.ulRunTimeCounter - (seconds > 0 ? time_before(before, t.xHandle) : 0);
            print_task(table, t, time, whole);
        }
#ifdef CPU_USE
        print_interrupts(table, "[IRQ]", irq, whole);
        print_interrupts(table, "[FIQ]", fiq, whole);
#endif
        delete table;

        printf("\r\n");
        rc = 0;
    }

out:
    vPortFree(before.tasks);
    vPortFree(after.tasks);
    return rc;
}

#else

int command_tasks(__unused int argc, __unused const char *argv[]) {
    printf("required configUSE_TRACE_FACILITY == 1\r\n");
    return 1;
}

#endif
