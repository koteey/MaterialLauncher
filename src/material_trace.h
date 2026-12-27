#pragma once
// Keep serial commands and file transfers intact. Drop verbose debug
// messages from the size-constrained production build.
#if defined(ML_E32R28T_BATTERY) && !defined(ML_VERBOSE)
#define ML_TRACE(...) ((void)0)
#else
#define ML_TRACE(...) launcherConsolePrintf(__VA_ARGS__)
#endif
