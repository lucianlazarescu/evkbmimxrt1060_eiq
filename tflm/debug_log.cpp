/*
 * DebugLog implementation for NXP prebuilt TFLM lib.
 */

#include <cstdarg>

#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(tflm_debug, LOG_LEVEL_INF);

extern "C" void DebugLog(const char *format, va_list args)
{
	char buf[256];
	vsnprintk(buf, sizeof(buf), format, args);
	LOG_INF("%s", buf);
}
