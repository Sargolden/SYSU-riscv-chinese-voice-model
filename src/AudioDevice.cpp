#include "AudioDevice.hpp"
#include <chrono>

const int SAMPLE_RATE = 16000;
const int SAMPLES = 1024;

AudioDevice::AudioDevice() {
    // 构造函数
}

AudioDevice::~AudioDevice() {
    // 析构时一定要恢复键盘，否则你的终端会看不到光标
    restore_keyboard();

    if (recording_device_id > 0) SDL_CloseAudioDevice(recording_device_id);
    if (playback_device_id > 0) SDL_CloseAudioDevice(playback_device_id);
    SDL_Quit();
}

// ... init(), start_recording(), stop_recording() 等函数保持不变 ...
// ... 请保留之前的 SDL 音频初始化代码 ...

bool AudioDevice::init() {
    if (SDL_Init(SDL_INIT_AUDIO) < 0) {
        std::cerr << "SDL Init Failed: " << SDL_GetError() << std::endl;
        return false;
    }

    // --- 1. 配置录音 ---
    SDL_AudioSpec want_rec, have_rec;
    SDL_zero(want_rec);
    want_rec.freq = SAMPLE_RATE;
    want_rec.format = AUDIO_F32;
    want_rec.channels = 1;
    want_rec.samples = SAMPLES;
    want_rec.callback = AudioRecordingCallback; // 录音需要回调
    want_rec.userdata = this;

    recording_device_id = SDL_OpenAudioDevice(NULL, 1, &want_rec, &have_rec, 0);
    if (recording_device_id == 0) {
        std::cerr << "Failed to open recording device: " << SDL_GetError() << std::endl;
        return false;
    }

    // --- 2. 配置播放 ---
    SDL_AudioSpec want_play, have_play;
    SDL_zero(want_play);
    want_play.freq = SAMPLE_RATE;
    want_play.format = AUDIO_F32;
    want_play.channels = 1;
    want_play.samples = SAMPLES;
    want_play.callback = NULL; // <--- 关键！播放使用 QueueAudio 必须设为 NULL
    want_play.userdata = NULL;

    playback_device_id = SDL_OpenAudioDevice(NULL, 0, &want_play, &have_play, 0);
    if (playback_device_id == 0) {
        std::cerr << "Failed to open playback device: " << SDL_GetError() << std::endl;
        // 播放设备打开失败可以选择不退出，或者返回 false
        return false; 
    }

    // 3. 初始化键盘
    init_keyboard();
    
    return true;
}

// --- 新增的核心键盘逻辑 ---

void AudioDevice::init_keyboard() {
    tcgetattr(STDIN_FILENO, &old_t); // 保存当前终端设置
    struct termios new_t = old_t;
    
    // ICANON: 关闭规范模式 (不需要按回车也能读到输入)
    // ECHO: 关闭回显 (按空格时，屏幕上不要显示空格字符)
    new_t.c_lflag &= ~(ICANON | ECHO);
    tcsetattr(STDIN_FILENO, TCSANOW, &new_t);

    // 设置 STDIN 为非阻塞模式 (读不到键就立即返回，不等待)
    int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
}

void AudioDevice::restore_keyboard() {
    // 恢复之前的设置
    tcsetattr(STDIN_FILENO, TCSANOW, &old_t);
}

int AudioDevice::process_input() {
    char ch = 0;
    // 尝试读取一个字符
    int n = read(STDIN_FILENO, &ch, 1);

    uint32_t current_time = SDL_GetTicks(); // 获取当前运行时间(毫秒)

    if (n > 0) {
        // 读到了字符
        if (ch == 27) { // 27 是 ESC 键的 ASCII 码
            return 2; // 退出
        }
        if (ch == ' ') {
            last_key_time = current_time;
            return 1; // 正在按住空格
        }
    }

    // 即使没读到字符，也要判断“松开”逻辑
    
    if (current_time - last_key_time < 600 && last_key_time != 0) {
        return 1; // 认为还在按住
    }

    
    if (last_key_time != 0 && (current_time - last_key_time >= 600)) {
        last_key_time = 0; // 重置
        return 3; // 触发松开事件
    }

    return 0;
}

// ... AudioRecordingCallback 和 play_audio 保持不变 ...
void AudioDevice::AudioRecordingCallback(void* userdata, Uint8* stream, int len) {
    AudioDevice* device = (AudioDevice*)userdata;
    float* float_stream = (float*)stream;
    int float_count = len / sizeof(float);
    if (device->is_recording) {
        std::lock_guard<std::mutex> lock(device->buffer_mutex);
        device->recording_buffer.insert(device->recording_buffer.end(), float_stream, float_stream + float_count);
    }
}

void AudioDevice::play_audio(const std::vector<float>& pcm_data) {
    SDL_QueueAudio(playback_device_id, pcm_data.data(), pcm_data.size() * sizeof(float));
    SDL_PauseAudioDevice(playback_device_id, 0);
}

// ... start_recording, stop_recording 保持不变 ...
void AudioDevice::start_recording() {
    std::lock_guard<std::mutex> lock(buffer_mutex);
    recording_buffer.clear();
    is_recording = true;
    SDL_PauseAudioDevice(recording_device_id, 0); 
    // std::cout << "--- Recording ---" << std::endl; // 可以把这行注释掉，避免刷屏
}

std::vector<float> AudioDevice::stop_recording() {
    SDL_PauseAudioDevice(recording_device_id, 1);
    is_recording = false;
    std::lock_guard<std::mutex> lock(buffer_mutex);
    return recording_buffer;
}