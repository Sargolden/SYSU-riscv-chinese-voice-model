#include <stddef.h>
#include <stdlib.h>

/**
 * @brief Stub for WebRTC's internal once() function
 *
 * Original WebRTC uses once() to ensure multi-threaded init is called only once.
 * Since we stripped WebRTC's threading base, linking fails without this stub.
 *
 * In our single-threaded/main-thread init scenario, calling init_func directly
 * is completely safe without a real mutual exclusion lock.
 */
void once(void (*init_func)(void)) {
    if (init_func != NULL) {
        init_func();
    }
}

/**
 * @brief rtc_FatalMessage stub for WebRTC RTC_DCHECK/RTC_CHECK macros
 *
 * In Debug builds (NDEBUG not defined), RTC_DCHECK/RTC_CHECK macros expand
 * to calls to rtc_FatalMessage(), which is implemented in rtc_base/checks.cc
 * (a C++ file). Our CMakeLists.txt only compiles .c files from common_audio/,
 * missing checks.cc. Release builds don't suffer from this because NDEBUG
 * disables the macro expansion.
 *
 * In our controlled VAD usage (16kHz, fixed params), these assertions should
 * never fire. If they do, abort() helps with Debug diagnostics.
 */
#ifndef RTC_NORETURN
#if defined(__GNUC__) || defined(__clang__)
#define RTC_NORETURN __attribute__((__noreturn__))
#else
#define RTC_NORETURN
#endif
#endif

RTC_NORETURN void rtc_FatalMessage(const char* file, int line, const char* msg) {
    (void)file;
    (void)line;
    (void)msg;
    abort();
}
