#pragma once
#include <stdint.h>

// Runs console/UI commands one at a time on a background task, so network calls never block the UI.
//
// Besides foreground commands there is one optional background command (the power-on library
// download, PLAN.md §2.1). It runs only when no foreground command is queued and the UI does not
// hold it off. A foreground submit pre-empts it: it is asked to stop (long transfers stop at a chunk
// boundary and resume later), the foreground command runs, then the background one starts again.

namespace jobs {

void begin();
bool submit(const char *cmdline);  // false if a foreground job is already queued or running
bool busy();                       // a foreground job is queued or running
void request_cancel();             // user stop: ends the running job; a stopped background job is dropped
bool cancel_requested();           // checked by long transfers

void set_background(const char *cmdline);  // (re)arm the background job
void clear_background();
bool background_armed();
bool background_running();
bool in_background();  // true on the jobs task while it runs the background job
void hold(bool on);    // UI flow in progress (flashing): keep the background job paused
bool held();
uint32_t idle_ms();                // since the last job (foreground or background) ended; 0 while one runs
void set_idle_hook(void (*hook)());  // called on the jobs task about once a second while no job runs

}  // namespace jobs
