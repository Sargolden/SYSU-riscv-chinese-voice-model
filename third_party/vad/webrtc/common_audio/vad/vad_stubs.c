#include <stddef.h>

/**
 * @brief 补丁：模拟 WebRTC 内部的 once() 函数
 * 
 * 原版 WebRTC 使用 once() 保证多线程下初始化函数只执行一次。
 * 由于我们剥离了 WebRTC 的线程基础库，导致链接时找不到 once。
 * 
 * 在我们的单线程/主线程初始化场景下，直接调用初始化函数是完全安全的，
 * 无需真正的线程互斥锁。
 */
void once(void (*init_func)(void)) {
    if (init_func != NULL) {
        init_func();
    }
}
