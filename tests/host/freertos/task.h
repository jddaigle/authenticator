#ifndef AUTHENTICATOR_TEST_FREERTOS_TASK_H
#define AUTHENTICATOR_TEST_FREERTOS_TASK_H

#include "FreeRTOS.h"

typedef struct test_freertos_task *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);

BaseType_t xTaskCreate(TaskFunction_t entry, const char *name, uint32_t stack_depth,
                       void *argument, UBaseType_t priority, TaskHandle_t *task);
void vTaskDelete(TaskHandle_t task);
BaseType_t xTaskNotifyGive(TaskHandle_t task);
uint32_t ulTaskNotifyTake(BaseType_t clear_on_exit, TickType_t timeout);

#endif
