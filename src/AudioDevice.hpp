#pragma once

#include <SDL2/SDL.h>
#include <vector>
#include <iostream>
#include <mutex>
#include <termios.h> // <--- 新增：Linux 终端控制库
#include <unistd.h>  // <--- 新增：POSIX 标准库
#include <fcntl.h>   // <--- 新增：文件控制

class AudioDevice {
public:
    AudioDevice();
    ~AudioDevice();

    bool init();
    void start_recording();
    std::vector<float> stop_recording();
    void play_audio(const std::vector<float>& pcm_data);

    // --- 修改部分 ---
    // 专门用于初始化键盘为“非阻塞模式”
    void init_keyboard(); 
    // 恢复键盘为正常模式（否则退出程序后终端会乱掉）
    void restore_keyboard();
    // 新的输入检测函数
    int process_input(); 

private:
    SDL_AudioDeviceID recording_device_id = 0;
    SDL_AudioDeviceID playback_device_id = 0;
    std::vector<float> recording_buffer;
    std::mutex buffer_mutex;
    bool is_recording = false;

    // 保存旧的终端设置，以便退出时恢复
    struct termios old_t; 
    
    // 记录上一次按键时间，用来模拟“按住”效果
    uint32_t last_key_time = 0; 

    static void AudioRecordingCallback(void* userdata, Uint8* stream, int len);
};