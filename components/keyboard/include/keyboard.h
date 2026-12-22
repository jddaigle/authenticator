#pragma once
#include <stdbool.h>
#include <stdint.h>

// Main-task-only USB keyboard API. Initialization never sends a report.
bool keyboard_start(void);
bool keyboard_connected(void);
bool keyboard_busy(void);
// Accept one explicit, fresh request. The deadline uses the monotonic clock.
bool keyboard_type_code(const char *code, uint64_t deadline_ms);
void keyboard_cancel(void);
void keyboard_update(bool allowed);
