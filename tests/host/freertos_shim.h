#ifndef AUTHENTICATOR_TEST_FREERTOS_SHIM_H
#define AUTHENTICATOR_TEST_FREERTOS_SHIM_H

#include <stdbool.h>

// Pause delivery of task notifications so a test can cancel work before it runs.
void test_freertos_pause_notifications(bool paused);
// Workers report idle once they have returned to waiting after notifications.
bool test_freertos_is_idle(void);

#endif
