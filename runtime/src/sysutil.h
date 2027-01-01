// System events for the window owner (renderer): they reach the game at its next cellSysutilCheckCallback.
#pragma once
#include "runtime.h"
void sysutil_event(u64 status, u64 param);
bool sysutil_request_exit();          // window closed: asks the game to quit; false when it was asked before
void sysutil_menu(bool open);         // pauses and resumes the game the way the console's system menu does
