#pragma once

#include "app_session.h"
#include "app_workers.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    app_effects_t effect;
    app_work_handler_t handler;
    const void *input;
    size_t input_size;
} app_controller_work_t;

typedef void (*app_controller_cleanup_t)(app_effects_t effects, void *context);

// Initialize once. All controller calls run on the main task. Cleanup
// consumes the clear-input and clear-session effects without dispatching
// new events itself.
bool app_controller_init(uint64_t idle_timeout_ms, app_controller_cleanup_t cleanup, void *context);
const app_session_t *app_controller_session(void);

// Supply a request when an event may start work. Its inline input is copied
// before lifecycle cleanup and the temporary copy is cleared after submission.
// A missing, mismatched or busy worker fails closed through WORK_REJECTED.
void app_controller_dispatch(app_event_t event, const app_controller_work_t *work);
void app_controller_update(bool user_active);

// Results carry the original epochs. Translate them to a typed completion
// event and pass those epochs back through dispatch. Clear the result after
// consuming it.
bool app_controller_poll(app_work_kind_t lane, app_work_result_t *result);

#ifdef __cplusplus
}
#endif
