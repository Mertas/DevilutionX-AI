#ifndef FUTEX_H
#define FUTEX_H

#ifdef _WIN32
/* Windows port: WaitOnAddress/WakeByAddress are the direct equivalents of
 * FUTEX_WAIT/FUTEX_WAKE and are available since Windows 8. MinGW import
 * libraries are not guaranteed to export them, so they are resolved from
 * kernel32.dll at runtime. */
#include <windows.h>

typedef BOOL(WINAPI *WaitOnAddressFn)(volatile void *, PVOID, SIZE_T, DWORD);
typedef void(WINAPI *WakeByAddressSingleFn)(PVOID);
typedef void(WINAPI *WakeByAddressAllFn)(PVOID);

static inline void *futex_win_proc(const char *name)
{
	static HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
	return kernel != nullptr ? reinterpret_cast<void *>(GetProcAddress(kernel, name)) : nullptr;
}

static inline int futex_wait(void *addr, int expected, int timeout_ms)
{
	static WaitOnAddressFn waitOnAddress = reinterpret_cast<WaitOnAddressFn>(futex_win_proc("WaitOnAddress"));
	const DWORD timeout = timeout_ms > 0 ? static_cast<DWORD>(timeout_ms) : INFINITE;
	if (waitOnAddress == nullptr) {
		Sleep(timeout == INFINITE ? 1 : timeout);
		return -1;
	}
	return waitOnAddress(addr, &expected, sizeof(int), timeout) ? 0 : -1;
}

static inline int futex_wake(void *addr, int n)
{
	if (n == 1) {
		static WakeByAddressSingleFn wakeSingle = reinterpret_cast<WakeByAddressSingleFn>(futex_win_proc("WakeByAddressSingle"));
		if (wakeSingle != nullptr)
			wakeSingle(addr);
	} else {
		static WakeByAddressAllFn wakeAll = reinterpret_cast<WakeByAddressAllFn>(futex_win_proc("WakeByAddressAll"));
		if (wakeAll != nullptr)
			wakeAll(addr);
	}
	return 0;
}

#else // _WIN32

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <time.h>

static inline int futex_wait(void* addr, int expected, int timeout_ms)
{
	struct timespec ts, *timeout = NULL;
	if (timeout_ms > 0) {
		ts.tv_sec  = timeout_ms / 1000;
		ts.tv_nsec = timeout_ms % 1000 * 1000 * 1000;
		timeout = &ts;
	}
	return syscall(SYS_futex, addr, FUTEX_WAIT, expected, timeout, NULL, 0);
}

static inline int futex_wake(void* addr, int n)
{
	return syscall(SYS_futex, addr, FUTEX_WAKE, n, NULL, NULL, 0);
}

#endif // _WIN32

#endif //FUTEX_H
