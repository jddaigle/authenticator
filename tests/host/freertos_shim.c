#include "freertos_shim.h"
#include "freertos/task.h"

#include <assert.h>
#include <stdlib.h>

struct test_freertos_task {
    pthread_t thread;
    TaskFunction_t entry;
    void *argument;
    uint32_t pending;
    bool notified;
    bool deleted;
};

static pthread_mutex_t scheduler_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t notification = PTHREAD_COND_INITIALIZER;
static _Thread_local TaskHandle_t current_task;
static bool notifications_paused;
static unsigned queued_notifications;
static unsigned active_notifications;

void test_freertos_enter_critical(portMUX_TYPE *lock)
{
    if (pthread_mutex_lock(lock) != 0) {
        abort();
    }
}

void test_freertos_exit_critical(portMUX_TYPE *lock)
{
    if (pthread_mutex_unlock(lock) != 0) {
        abort();
    }
}

static void notify_waiters(void)
{
    if (pthread_cond_broadcast(&notification) != 0) {
        abort();
    }
}

void test_freertos_pause_notifications(bool paused)
{
    test_freertos_enter_critical(&scheduler_lock);
    notifications_paused = paused;
    notify_waiters();
    test_freertos_exit_critical(&scheduler_lock);
}

bool test_freertos_is_idle(void)
{
    test_freertos_enter_critical(&scheduler_lock);
    bool idle = queued_notifications == 0 && active_notifications == 0;
    test_freertos_exit_critical(&scheduler_lock);
    return idle;
}

static void *run_task(void *argument)
{
    TaskHandle_t task = argument;
    current_task = task;
    task->entry(task->argument);
    return NULL;
}

BaseType_t xTaskCreate(TaskFunction_t entry, const char *name, uint32_t stack_depth,
                       void *argument, UBaseType_t priority, TaskHandle_t *out)
{
    (void)name;
    (void)stack_depth;
    (void)priority;
    TaskHandle_t task = calloc(1, sizeof(*task));
    if (task == NULL) {
        return pdFAIL;
    }
    task->entry = entry;
    task->argument = argument;
    if (pthread_create(&task->thread, NULL, run_task, task) != 0) {
        free(task);
        return pdFAIL;
    }
    *out = task;
    return pdPASS;
}

void vTaskDelete(TaskHandle_t task)
{
    assert(task != NULL && task != current_task);
    test_freertos_enter_critical(&scheduler_lock);
    task->deleted = true;
    notify_waiters();
    test_freertos_exit_critical(&scheduler_lock);
    if (pthread_join(task->thread, NULL) != 0) {
        abort();
    }
    free(task);
}

BaseType_t xTaskNotifyGive(TaskHandle_t task)
{
    test_freertos_enter_critical(&scheduler_lock);
    task->pending++;
    queued_notifications++;
    notify_waiters();
    test_freertos_exit_critical(&scheduler_lock);
    return pdPASS;
}

uint32_t ulTaskNotifyTake(BaseType_t clear_on_exit, TickType_t timeout)
{
    assert(current_task != NULL && timeout == portMAX_DELAY);
    test_freertos_enter_critical(&scheduler_lock);
    if (current_task->notified) {
        active_notifications--;
        current_task->notified = false;
    }
    while (!current_task->deleted &&
           (current_task->pending == 0 || notifications_paused)) {
        if (pthread_cond_wait(&notification, &scheduler_lock) != 0) {
            abort();
        }
    }
    if (current_task->deleted) {
        test_freertos_exit_critical(&scheduler_lock);
        pthread_exit(NULL);
    }
    uint32_t pending = current_task->pending;
    current_task->pending = clear_on_exit ? 0 : pending - 1;
    queued_notifications -= pending - current_task->pending;
    active_notifications++;
    current_task->notified = true;
    test_freertos_exit_critical(&scheduler_lock);
    return pending;
}
