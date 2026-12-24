#ifndef __PY_RUNNER_H
#define __PY_RUNNER_H

#include <Arduino.h>

__attribute__((noinline)) void pythonMenu();
__attribute__((noinline)) void pythonConsole();
__attribute__((noinline)) bool runPythonFile(const String &path);

#endif // __PY_RUNNER_H
