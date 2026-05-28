#define MINIAUDIO_IMPLEMENTATION

#include "AudioDevice_v2.1.hpp"

const int buffersize = AudioFormat::buffer_frames;

AudioDevice::AudioDevice(){
    ma_result result;

    // ==================== 录音设备初始化 ====================
    capture_config = ma_device_config_init(ma_device_type_capture);
    capture_config.capture.format = AudioFormat::format;
    capture_config.capture.channels = AudioFormat::channels;
    capture_config.sampleRate = AudioFormat::sample_rate;
    capture_config.dataCallback = captureCallback;
    capture_config.pUserData = this;

    static ma_device_id capture_device_id;
    strcpy(capture_device_id.alsa, "plughw:CARD=Device_1,DEV=0");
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

    // ==================== 播放设备初始化 ====================
    play_config = ma_device_config_init(ma_device_type_playback);
    play_config.playback.format = AudioFormat::format;
    play_config.playback.channels = AudioFormat::play_channels;
    play_config.sampleRate = AudioFormat::play_rate;
    play_config.dataCallback = playCallback;
    play_config.pUserData = this;


    static ma_device_id playback_device_id;
    strcpy(playback_device_id.alsa, "plughw:CARD=Device,DEV=0");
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

    init_keyboard();
    std::cout << "AudioDevice 构造完成" << std::endl;
}



AudioDevice::~AudioDevice(){
    ma_device_uninit(&capture_device);
    ma_device_uninit(&play_device);
    ma_pcm_rb_uninit(&capture_rb);
    ma_pcm_rb_uninit(&play_rb);
    restore_keyboard(); 
}

void AudioDevice::captureCallback(ma_device* pDevice, void* pOutput, 
                                   const void* pInput, ma_uint32 frameCount) {
    AudioDevice* self = static_cast<AudioDevice*>(pDevice->pUserData);
    
    void* pBuffer = nullptr;
    ma_uint32 framesToWrite = frameCount;  // 保存原始请求帧数
    
    ma_result result = ma_pcm_rb_acquire_write(&self->capture_rb, &framesToWrite, &pBuffer);
    
    if (result == MA_SUCCESS && framesToWrite > 0 && pBuffer != nullptr) {
        memcpy(pBuffer, pInput, framesToWrite * AudioFormat::channels * sizeof(float));
        ma_pcm_rb_commit_write(&self->capture_rb, framesToWrite);
    }
}


void AudioDevice::playCallback(ma_device* pDevice, void* pOutput,
                                const void* pInput, ma_uint32 frameCount) {
    AudioDevice* self = static_cast<AudioDevice*>(pDevice->pUserData);
    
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
    ma_pcm_rb_reset(&play_rb);  
    ma_result result = ma_device_start(&play_device);

    if(result != MA_SUCCESS)
        return false;
    else
        return true;

}

bool AudioDevice::isPlaying() const {
    ma_device_state current = ma_device_get_state(&play_device);
    if(current == ma_device_state_started)
        return true;
    else
        return false;
}

bool AudioDevice::stopPlaying(){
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
    void* pBuffer = nullptr;
    ma_result result = ma_pcm_rb_acquire_read(&capture_rb,&frameCount,&pBuffer);
    if(result == MA_SUCCESS && frameCount > 0 && pBuffer != nullptr){
        memcpy(outputBuffer,pBuffer,frameCount * AudioFormat::channels * sizeof(float));
        ma_pcm_rb_commit_read(&capture_rb, frameCount);
    }
    return frameCount;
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

void AudioDevice::debugPlayBuffer() {
    std::cout << " 播放缓冲区状态 " << std::endl;
    std::cout << "缓冲区指针地址: " << &play_rb << std::endl;
    
    // 尝试获取可写入空间大小
    ma_uint32 availableWrite = ma_pcm_rb_available_write(&play_rb);
    ma_uint32 availableRead = ma_pcm_rb_available_read(&play_rb);
    
    std::cout << "可写入帧数: " << availableWrite << std::endl;
    std::cout << "可读取帧数: " << availableRead << std::endl;
}

void AudioDevice::init_keyboard() {
    tcgetattr(STDIN_FILENO, &old_t);
    struct termios new_t = old_t;
    new_t.c_lflag &= ~(ICANON | ECHO);
    tcsetattr(STDIN_FILENO, TCSANOW, &new_t);
    int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
}

void AudioDevice::restore_keyboard() {
    tcsetattr(STDIN_FILENO, TCSANOW, &old_t);
}

int AudioDevice::processInput() {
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
    
    ma_uint32 frames_read = readCaptureData(temp_buf, CHUNK_FRAMES);
    while (frames_read > 0) {
        out.insert(out.end(), temp_buf, temp_buf + frames_read * AudioFormat::channels);
        frames_read = readCaptureData(temp_buf, CHUNK_FRAMES);
    }
    
    // 44100 → 16000 重采样（简单线性插值）
    if (AudioFormat::sample_rate != AudioFormat::asr_rate && !out.empty()) {
        double ratio = static_cast<double>(AudioFormat::asr_rate) / AudioFormat::sample_rate;
        size_t new_len = static_cast<size_t>(out.size() * ratio);
        std::vector<float> resampled(new_len);
        for (size_t i = 0; i < new_len; ++i) {
            double src_idx = i / ratio;
            size_t idx0 = static_cast<size_t>(src_idx);
            size_t idx1 = std::min(idx0 + 1, out.size() - 1);
            double frac = src_idx - idx0;
            resampled[i] = static_cast<float>(out[idx0] * (1.0 - frac) + out[idx1] * frac);
        }
        return resampled;
    }
    
    return out;
}


bool AudioDevice::isPlayBufferEmpty() const {
    // 如果播放环形缓冲区里没有可读的数据了，说明播完了
    return ma_pcm_rb_available_read(const_cast<ma_pcm_rb*>(&play_rb)) == 0;
}