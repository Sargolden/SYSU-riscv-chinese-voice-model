#define MINIAUDIO_IMPLEMENTATION

#include "AudioDevice.hpp"
#include <pthread.h>
#include "CaptureRing.hpp"

const int buffersize = AudioFormat::buffer_frames;

AudioDevice::AudioDevice() : AudioDevice(AudioDeviceConfig{}) {}

AudioDevice::AudioDevice(const AudioDeviceConfig& config) : config_(config) {
    ma_result result;

    // ==================== 录音设备初始化 ====================
    capture_config = ma_device_config_init(ma_device_type_capture);
    capture_config.capture.format = AudioFormat::format;
    capture_config.capture.channels = AudioFormat::channels;
    capture_config.sampleRate = AudioFormat::sample_rate;
    capture_config.dataCallback = captureCallback;
    capture_config.pUserData = this;

    static ma_device_id capture_device_id;
    strcpy(capture_device_id.alsa, config_.capture_device_name);
    capture_config.capture.pDeviceID = &capture_device_id;

    // 预分配录音环形缓冲区内存
    size_t capture_buffer_bytes = AudioFormat::buffer_frames * 
                                  AudioFormat::channels * 
                                  sizeof(float);
    capture_rb_buffer.resize(capture_buffer_bytes);

    result = ma_pcm_rb_init(
        AudioFormat::format,
        AudioFormat::channels,
        AudioFormat::buffer_frames,
        capture_rb_buffer.data(),
        NULL,
        &capture_rb
    );
    if (result != MA_SUCCESS) {
        throw std::runtime_error("录音环形缓冲区初始化失败，错误码: " + std::to_string(result));
    }
    std::cout << "录音环形缓冲区初始化成功" << std::endl;

    result = ma_device_init(nullptr, &capture_config, &capture_device);
    if (result != MA_SUCCESS) {
        throw std::runtime_error("录音设备初始化失败，错误码: " + std::to_string(result));
    }
    std::cout << "录音设备初始化成功，采样率: " << capture_device.sampleRate 
              << "，声道: " << capture_device.capture.channels << std::endl;
    std::cout << "[CAPTURE_FORMAT] app_rate=" << capture_device.sampleRate
              << " backend_rate=" << capture_device.capture.internalSampleRate
              << " backend_channels=" << capture_device.capture.internalChannels
              << " backend_format=" << static_cast<int>(capture_device.capture.internalFormat) << std::endl;

    if (config_.capture_only) { init_keyboard(); return; }

    // ==================== 播放设备初始化 ====================
    play_config = ma_device_config_init(ma_device_type_playback);
    play_config.playback.format = AudioFormat::format;
    play_config.playback.channels = AudioFormat::play_channels;
    play_config.sampleRate = config_.play_rate;
    play_config.dataCallback = playCallback;
    play_config.pUserData = this;


    static ma_device_id playback_device_id;
    strcpy(playback_device_id.alsa, config_.playback_device_name);
    play_config.playback.pDeviceID = &playback_device_id;

    // 预分配播放环形缓冲区内存
    size_t play_buffer_bytes = AudioFormat::buffer_frames * 
                               AudioFormat::play_channels * 
                               sizeof(float);
    play_rb_buffer.resize(play_buffer_bytes);

    result = ma_pcm_rb_init(
        AudioFormat::format,
        AudioFormat::play_channels,
        AudioFormat::buffer_frames,
        play_rb_buffer.data(),
        NULL,
        &play_rb
    );
    if (result != MA_SUCCESS) {
        ma_device_uninit(&capture_device);
        throw std::runtime_error("播放环形缓冲区初始化失败，错误码: " + std::to_string(result));
    }
    std::cout << "播放环形缓冲区初始化成功" << std::endl;

    result = ma_device_init(nullptr, &play_config, &play_device);
    if (result != MA_SUCCESS) {
        ma_device_uninit(&capture_device);
        throw std::runtime_error("播放设备初始化失败，错误码: " + std::to_string(result));
    }
    std::cout << "播放设备初始化成功，采样率: " << play_device.sampleRate 
              << "，声道: " << play_device.playback.channels << std::endl;

    playback_ready_ = true;
    init_keyboard();
    std::cout << "AudioDevice 构造完成" << std::endl;
}



AudioDevice::~AudioDevice(){
    ma_device_uninit(&capture_device);
    if (playback_ready_) ma_device_uninit(&play_device);
    ma_pcm_rb_uninit(&capture_rb);
    if (playback_ready_) ma_pcm_rb_uninit(&play_rb);
    restore_keyboard(); 
}

void AudioDevice::captureCallback(ma_device* pDevice, void* pOutput, 
                                   const void* pInput, ma_uint32 frameCount) {
    AudioDevice* self = static_cast<AudioDevice*>(pDevice->pUserData);
    static thread_local bool renamed = false;
    if (!renamed) {  // miniaudio 设备线程在回调内命名（线程由 miniaudio 内部创建）
        pthread_setname_np(pthread_self(), "ma_capture");
        renamed = true;
    }
    
    static_assert(AudioFormat::channels == 1, "CaptureRing expects mono float32");
    const auto result = capture_ring::write(&self->capture_rb, static_cast<const float*>(pInput), frameCount);
    self->capture_input_.fetch_add(frameCount, std::memory_order_relaxed);
    self->capture_written_.fetch_add(result.written, std::memory_order_relaxed);
    self->capture_dropped_.fetch_add(frameCount - result.written, std::memory_order_relaxed);
    if (result.error) self->capture_errors_.fetch_add(1, std::memory_order_relaxed);
    const auto queued = ma_pcm_rb_available_read(&self->capture_rb);
    if (queued > self->capture_high_water_.load(std::memory_order_relaxed))
        self->capture_high_water_.store(queued, std::memory_order_relaxed);
}


void AudioDevice::playCallback(ma_device* pDevice, void* pOutput,
                                const void* pInput, ma_uint32 frameCount) {
    AudioDevice* self = static_cast<AudioDevice*>(pDevice->pUserData);
    static thread_local bool renamed = false;
    if (!renamed) {  // miniaudio 设备线程在回调内命名（线程由 miniaudio 内部创建）
        pthread_setname_np(pthread_self(), "ma_play");
        renamed = true;
    }
    
    void* pBuffer = nullptr;
    ma_uint32 framesToRead = frameCount;  // 保存原始请求帧数
    
    ma_result result = ma_pcm_rb_acquire_read(&self->play_rb, &framesToRead, &pBuffer);
    
    if (result == MA_SUCCESS && framesToRead > 0 && pBuffer != nullptr) {
        memcpy(pOutput, pBuffer, framesToRead * AudioFormat::play_channels * sizeof(float));
        ma_pcm_rb_commit_read(&self->play_rb, framesToRead);
    }
    
    // 如果读取的数据不足，用静音填充剩余部分
    if (framesToRead < frameCount) {
        ma_uint32 remainingFrames = frameCount - framesToRead;
        float* pRemaining = static_cast<float*>(pOutput) + framesToRead * AudioFormat::play_channels;
        memset(pRemaining, 0, remainingFrames * AudioFormat::play_channels * sizeof(float));
    }
}


bool AudioDevice::startRecording() {

    ma_result result = ma_device_start(&capture_device);
    if(result != MA_SUCCESS)
        return false;
    else
        return true;

}

bool AudioDevice::isRecording() const {
    ma_device_state current = ma_device_get_state(&capture_device);
    if(current == ma_device_state_started)
        return true;
    else
        return false;
}

bool AudioDevice::stopRecording(){
    ma_result result = ma_device_stop(&capture_device);
    if(result != MA_SUCCESS){
        return false;
    }
    else{
        ma_pcm_rb_reset(&capture_rb);
        return true;
    }
}

bool AudioDevice::startPlaying() {
    if (!playback_ready_) return false;
    ma_pcm_rb_reset(&play_rb);  
    ma_result result = ma_device_start(&play_device);

    if(result != MA_SUCCESS)
        return false;
    else
        return true;

}

bool AudioDevice::isPlaying() const {
    if (!playback_ready_) return false;
    ma_device_state current = ma_device_get_state(&play_device);
    if(current == ma_device_state_started)
        return true;
    else
        return false;
}

bool AudioDevice::stopPlaying(){
    if (!playback_ready_) return false;
    ma_result result = ma_device_stop(&play_device);
    if(result != MA_SUCCESS){
        return false;
    }
    else{
        ma_pcm_rb_reset(&play_rb);
        return true;
    }
}

ma_uint32 AudioDevice::readCaptureData(float* outputBuffer, ma_uint32 frameCount){
    bool error = false;
    const auto read = capture_ring::read(&capture_rb, outputBuffer, frameCount, error);
    capture_read_.fetch_add(read, std::memory_order_relaxed);
    if (error) capture_errors_.fetch_add(1, std::memory_order_relaxed);
    return read;
}

ma_uint32 AudioDevice::writePlayData(const float* inputBuffer, ma_uint32 frameCount){
    void* pBuffer = nullptr;

    ma_uint32 requestedFrames = frameCount;  // 保存请求值
    ma_result result = ma_pcm_rb_acquire_write(&play_rb,&frameCount,&pBuffer);

    if(result == MA_SUCCESS && frameCount > 0 && pBuffer != nullptr){
        memcpy(pBuffer,inputBuffer,frameCount * AudioFormat::play_channels * sizeof(float));
        ma_result commit_result = ma_pcm_rb_commit_write(&play_rb, frameCount);
    }
    return frameCount;
}

void AudioDevice::init_keyboard() {
    if (!isatty(STDIN_FILENO) || tcgetattr(STDIN_FILENO, &old_t) != 0) return;
    old_flags_ = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (old_flags_ < 0) return;
    struct termios new_t = old_t;
    new_t.c_lflag &= ~(ICANON | ECHO);
    if (tcsetattr(STDIN_FILENO, TCSANOW, &new_t) != 0) return;
    if (fcntl(STDIN_FILENO, F_SETFL, old_flags_ | O_NONBLOCK) < 0) {
        tcsetattr(STDIN_FILENO, TCSANOW, &old_t); return;
    }
    keyboard_ready_ = true;
}

void AudioDevice::restore_keyboard() {
    if (keyboard_ready_) {
        tcsetattr(STDIN_FILENO, TCSANOW, &old_t);
        fcntl(STDIN_FILENO, F_SETFL, old_flags_);
    }
}

int AudioDevice::processInput() {
    if (!keyboard_ready_) return 0;
    char ch = 0;
    int n = read(STDIN_FILENO, &ch, 1);
    uint32_t current_time = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();

    if (n > 0) {
        if (ch == 27) return 2;      // ESC
        if (ch == ' ') {
            last_key_time = current_time;
            return 1;                // 按住空格
        }
    }
    if (current_time - last_key_time < 600 && last_key_time != 0) return 1;
    if (last_key_time != 0 && (current_time - last_key_time >= 600)) {
        last_key_time = 0;
        return 3;                    // 松开空格
    }
    return 0;
}

void AudioDevice::queueAudio(const std::vector<float>& pcm_data) {
    if (pcm_data.empty()) return;
    
    // TTS 输出单声道，播放设备需要双声道 → 逐样本复制到 L/R
    std::vector<float> stereo_data;
    stereo_data.reserve(pcm_data.size() * AudioFormat::play_channels);
    for (float sample : pcm_data) {
        stereo_data.push_back(sample);  // L
        stereo_data.push_back(sample);  // R
    }
    
    const float* data_ptr = stereo_data.data();
    ma_uint32 total_frames = stereo_data.size() / AudioFormat::play_channels;
    ma_uint32 frames_written = 0;

    while (frames_written < total_frames) {
        ma_uint32 frames_to_write = total_frames - frames_written;
        ma_uint32 actual_written = writePlayData(
            data_ptr + frames_written * AudioFormat::play_channels, 
            frames_to_write);
        
        if (actual_written == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        frames_written += actual_written;
    }
}


std::vector<float> AudioDevice::fetchRecordedData() {
    std::vector<float> out;
    const int CHUNK_FRAMES = 256;
    float temp_buf[CHUNK_FRAMES * AudioFormat::channels];
    
    ma_uint32 remaining = ma_pcm_rb_available_read(&capture_rb);
    out.reserve(remaining);
    while (remaining > 0) {
        const auto n = readCaptureData(temp_buf, std::min<ma_uint32>(remaining, CHUNK_FRAMES));
        if (!n) break;
        out.insert(out.end(), temp_buf, temp_buf + n);
        remaining -= n;
    }

    // 已由设备转换器提供应用层 16k 单声道 float32。
    return out;
}


bool AudioDevice::isPlayBufferEmpty() const {
    if (!playback_ready_) return true;
    // 如果播放环形缓冲区里没有可读的数据了，说明播完了
    return ma_pcm_rb_available_read(const_cast<ma_pcm_rb*>(&play_rb)) == 0;
}

AudioDevice::CaptureStats AudioDevice::captureStats() const {
    return {capture_input_.load(std::memory_order_relaxed), capture_written_.load(std::memory_order_relaxed),
            capture_read_.load(std::memory_order_relaxed), capture_dropped_.load(std::memory_order_relaxed),
            capture_errors_.load(std::memory_order_relaxed), capture_high_water_.load(std::memory_order_relaxed)};
}

int AudioDevice::getPlayRate() const {
    return config_.play_rate;
}
