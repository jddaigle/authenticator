#ifndef AUTHENTICATOR_TEST_FREERTOS_H
#define AUTHENTICATOR_TEST_FREERTOS_H

#include <pthread.h>
#include <stdint.h>

typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t TickType_t;
typedef pthread_mutex_t portMUX_TYPE;

#define pdPASS 1
#define pdFAIL 0
#define pdTRUE 1
#define pdFALSE 0
#define tskIDLE_PRIORITY 0
#define portMAX_DELAY UINT32_MAX
#define portMUX_INITIALIZER_UNLOCKED PTHREAD_MUTEX_INITIALIZER

void test_freertos_enter_critical(portMUX_TYPE *lock);
void test_freertos_exit_critical(portMUX_TYPE *lock);

#define portENTER_CRITICAL(lock) test_freertos_enter_critical(lock)
#define portEXIT_CRITICAL(lock) test_freertos_exit_critical(lock)

#endif
