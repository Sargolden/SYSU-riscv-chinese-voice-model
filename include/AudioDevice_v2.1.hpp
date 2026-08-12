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

/**
 * @brief 全局音频格式常量
 *
 * 集中定义录音、播放、ASR 等环节的采样率、通道数与缓冲区大小。
 */
class AudioFormat{
    public:
        static constexpr int sample_rate = 16000;    ///< 录音采样率（Hz）：16k 直采，与 ASR/VAD 同频，无重采样损失
        static constexpr int play_rate = 8000;        ///< 播放采样率（Hz）
        static constexpr int channels = 1;            ///< 录音通道数
        static constexpr int play_channels = 2;       ///< 播放通道数
        static constexpr int buffer_frames = 65536;   ///< 环形缓冲区帧数（@16k ≈ 4s 余量，防解码阻塞时溢出丢音频）
        static constexpr ma_format format = ma_format_f32;  ///< 采样格式：float32
        static constexpr int asr_rate = 16000;        ///< ASR 要求的采样率（Hz）
};

/**
 * @brief AudioDevice 可配置参数
 *
 * RISC-V（开发板）：USB 声卡 CARD 名固定（重启后不变），需精确指定。
 * x86（本机）：使用 ALSA "default" 设备，自动路由到 PulseAudio/PipeWire。
 */
struct AudioDeviceConfig {
#ifdef TARGET_ARCH_RISCV
    const char* capture_device_name = "plughw:CARD=Device_1,DEV=0";
    const char* playback_device_name = "plughw:CARD=Device,DEV=0";
#else
    const char* capture_device_name = "default";
    const char* playback_device_name = "default";
#endif
    int play_rate = AudioFormat::play_rate;
};

/**
 * @brief 音频设备管理类
 *
 * 封装 miniaudio 的录音与播放设备，提供：
 * - 录音 / 播放的启停控制
 * - 基于环形缓冲区的音频数据读写
 * - 键盘交互与高层流式音频接口
 */
class AudioDevice{
    public:
        AudioDevice();
        explicit AudioDevice(const AudioDeviceConfig& config);
        ~AudioDevice();

        /** @brief miniaudio 录音回调（内部使用） */
        static void captureCallback(ma_device* pDevice, void* pOutput,const void* pInput, ma_uint32 frameCount);
        /** @brief miniaudio 播放回调（内部使用） */
        static void playCallback(ma_device* pDevice, void* pOutput,const void* pInput, ma_uint32 frameCount);

        bool startRecording();  ///< 启动录音
        bool startPlaying();    ///< 启动播放
        bool stopRecording();   ///< 停止录音
        bool stopPlaying();     ///< 停止播放
        bool isRecording() const; ///< 是否正在录音
        bool isPlaying() const;   ///< 是否正在播放

        /**
         * @brief 从录音环形缓冲区读取数据
         * @param outputBuffer 输出浮点缓冲区
         * @param frameCount   希望读取的帧数
         * @return 实际读取的帧数
         *
         * 供 ASR 模块使用。
         */
        ma_uint32 readCaptureData(float* outputBuffer, ma_uint32 frameCount);

        /**
         * @brief 向播放环形缓冲区写入数据
         * @param inputBuffer 输入浮点缓冲区
         * @param frameCount  希望写入的帧数
         * @return 实际写入的帧数
         *
         * 供 TTS 模块使用。
         */
        ma_uint32 writePlayData(const float* inputBuffer, ma_uint32 frameCount);

        /** @brief 调试：打印播放缓冲区状态 */
        void debugPlayBuffer();

        // ============ 高层封装接口 ============

        /**
         * @brief 处理键盘输入
         * @return 0 无输入；1 按住空格；2 ESC 退出；3 松开空格
         */
        int processInput();

        /**
         * @brief 流式写入音频数据（阻塞等待缓冲区可用）
         * @param pcm_data float32 PCM 数据
         *
         * 供 TTS 使用，自动处理播放缓冲区满的情况。
         */
        void queueAudio(const std::vector<float>& pcm_data);

        /**
         * @brief 取走录音缓冲区中全部数据
         * @return 录音 float32 PCM 数据
         *
         * 供 ASR 使用。
         */
        std::vector<float> fetchRecordedData();

        // ==========================================

        bool isPlayBufferEmpty() const;  ///< 播放缓冲区是否为空

        int getPlayRate() const;        ///< 当前播放采样率
    private:
        AudioDeviceConfig config_;         ///< 设备配置参数
        ma_device capture_device;          ///< miniaudio 录音设备实例
        ma_device_config capture_config;   ///< 录音设备配置

        ma_device play_device;             ///< miniaudio 播放设备实例
        ma_device_config play_config;      ///< 播放设备配置

        ma_pcm_rb capture_rb;              ///< 录音环形缓冲区
        ma_pcm_rb play_rb;                 ///< 播放环形缓冲区

        std::vector<ma_uint8> play_rb_buffer;    ///< 播放环形缓冲区底层内存
        std::vector<ma_uint8> capture_rb_buffer; ///< 录音环形缓冲区底层内存

        struct termios old_t;              ///< 终端原始配置（用于非阻塞键盘读取）
        uint32_t last_key_time;            ///< 上次按键时间戳（ms，用于消抖）

        void init_keyboard();              ///< 初始化非阻塞键盘输入
        void restore_keyboard();           ///< 恢复终端原始配置
};