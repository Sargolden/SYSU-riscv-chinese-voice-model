#pragma once

#include <miniaudio.h>
#include <iostream>
#include <vector>
#include <stdexcept>
#include <algorithm>
#include <cstring>
#include <termios.h>
#include <unistd.h>
#include <fcntl.h>
#include <chrono>
#include <thread>
#include <cstdint>

class AudioFormat{
    public:
        static constexpr int sample_rate = 44100;
        static constexpr int play_rate = 24000;
        static constexpr int channels = 1;
        static constexpr int play_channels = 2;
        static constexpr int buffer_frames = 32768;
        static constexpr ma_format format = ma_format_f32;
        static constexpr int asr_rate = 16000;
};

class AudioDevice{
    public:
        AudioDevice();
        ~AudioDevice();
        static void captureCallback(ma_device* pDevice, void* pOutput,const void* pInput, ma_uint32 frameCount);
        static void playCallback(ma_device* pDevice, void* pOutput,const void* pInput, ma_uint32 frameCount);

        bool startRecording(); 
        bool startPlaying();
        bool stopRecording();
        bool stopPlaying();
        bool isRecording() const;
        bool isPlaying() const;

        // 从录音缓冲区读取数据（供ASR使用）
        ma_uint32 readCaptureData(float* outputBuffer, ma_uint32 frameCount);
        // 向播放缓冲区写入数据（供TTS使用）
        ma_uint32 writePlayData(const float* inputBuffer, ma_uint32 frameCount);

        void debugPlayBuffer(); // 调试函数：打印播放缓冲区状态

        // ============ 高层封装接口 ============
        // 处理键盘输入 (0:无输入, 1:按住空格, 2:ESC退出, 3:松开空格)
        int processInput();
        // 流式写入音频数据（自动处理缓冲区满等待，供TTS使用）
        void queueAudio(const std::vector<float>& pcm_data);
        // 抽干录音缓冲区数据并返回（供ASR使用）
        std::vector<float> fetchRecordedData();
        // ==========================================

        bool isPlayBufferEmpty() const;
    private:
        ma_device capture_device;
        ma_device_config capture_config;

        ma_device play_device;
        ma_device_config play_config;        

        ma_pcm_rb capture_rb;
        ma_pcm_rb play_rb;

        std::vector<ma_uint8> play_rb_buffer;
        std::vector<ma_uint8> capture_rb_buffer;
        
        struct termios old_t;
        uint32_t last_key_time;

        void init_keyboard();
        void restore_keyboard();    
};